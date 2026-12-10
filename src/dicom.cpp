// Reads uncompressed DICOM images and gathers the files of one series into a
// volume. It parses only what a viewer needs: the image's size and encoding,
// where the slice sits in the patient, and the pixels.

#include "volume.h"

#include "losslessjpeg.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QProcess>
#include <QStandardPaths>
#include <QtConcurrent>
#include <QtEndian>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numeric>

namespace {

struct Slice {
    QString path;
    QString series;
    QString description;
    QString modality;
    QByteArray transferSyntax;
    int rows = 0, columns = 0;
    int bits = 0, stored = 0, samples = 1, frames = 1, instance = 0, seriesNumber = 0, acquisition = 0;
    bool isSigned = false;
    bool inverted = false;
    double slope = 1, intercept = 0;
    double rowSpacing = 0, columnSpacing = 0, thickness = 0, between = 0;
    bool hasPosition = false, hasOrientation = false;
    double position[3] = {0, 0, 0};
    double orientation[6] = {1, 0, 0, 0, 1, 0};
    qint64 pixelOffset = -1;
    quint32 pixelLength = 0;
    // Where the slice sits along the series' normal, for sorting.
    double along = 0;
};

const quint32 undefinedLength = 0xFFFFFFFF;

class Parser {
public:
    Parser(const uchar *data, qint64 size, Slice *slice) : d(data), n(size), s(slice) {}

    // False when the bytes are not a DICOM image this reader can follow.
    bool parse() {
        qint64 start = 0;
        if (n >= 132 && std::memcmp(d + 128, "DICM", 4) == 0) {
            start = 132;
        } else {
            // Old files skip the preamble and start at the first element,
            // which belongs to group 0008.
            if (n < 16 || qFromLittleEndian<quint16>(d) != 0x0008)
                return false;
            m_explicit = isUpper(d[4]) && isUpper(d[5]);
            m_settled = true;
        }
        qint64 position = start;
        return elements(position, n, 0) && (m_stopped || (s->rows > 0 && s->columns > 0));
    }

private:
    static bool isUpper(uchar c) { return c >= 'A' && c <= 'Z'; }
    quint16 u16(qint64 at) const { return qFromLittleEndian<quint16>(d + at); }
    quint32 u32(qint64 at) const { return qFromLittleEndian<quint32>(d + at); }

    QByteArray text(qint64 at, quint32 length) const {
        QByteArray value(reinterpret_cast<const char *>(d + at), length);
        while (!value.isEmpty() && (value.back() == ' ' || value.back() == '\0'))
            value.chop(1);
        return value.trimmed();
    }

    QList<double> numbers(qint64 at, quint32 length) const {
        QList<double> values;
        for (const QByteArray &part : text(at, length).split('\\'))
            values << part.trimmed().toDouble();
        return values;
    }

    // Walks the elements from `position` to `end`, or to the delimiter that
    // closes an item of undefined length. Leaves `position` after what it read.
    bool elements(qint64 &position, qint64 end, int depth) {
        if (depth > 16)
            return false;
        while (position + 8 <= end) {
            const quint16 group = u16(position);
            const quint16 element = u16(position + 2);
            if (group == 0xFFFE) {
                position += 8;
                if (element == 0xE00D || element == 0xE0DD)
                    return true;
                continue;
            }
            // The file's own header (group 0002) is always explicit; it names
            // the encoding of everything after it.
            if (group != 0x0002 && !m_settled) {
                m_settled = true;
                const QByteArray &syntax = s->transferSyntax;
                // A file that doesn't name its encoding shows it: explicit
                // elements carry two capital letters after the tag.
                m_explicit = syntax.isEmpty() ? isUpper(d[position + 4]) && isUpper(d[position + 5])
                                              : syntax != "1.2.840.10008.1.2";
                // Compressed pixels still sit behind a header that reads like
                // any other. A deflated or big-endian file doesn't, so it
                // stops here and the caller reports its encoding by name.
                if (syntax == "1.2.840.10008.1.2.1.99" || syntax == "1.2.840.10008.1.2.2") {
                    m_stopped = true;
                    return true;
                }
            }
            const bool isExplicit = m_explicit || group == 0x0002;
            quint32 length;
            qint64 value;
            bool sequence = false;
            if (isExplicit) {
                const char vr[2] = {char(d[position + 4]), char(d[position + 5])};
                auto is = [&](const char *name) { return vr[0] == name[0] && vr[1] == name[1]; };
                if (is("OB") || is("OW") || is("OF") || is("SQ") || is("UT") || is("UN") || is("OD") || is("OL")
                    || is("UC") || is("UR") || is("OV") || is("SV") || is("UV")) {
                    if (position + 12 > end)
                        return false;
                    length = u32(position + 8);
                    value = position + 12;
                } else {
                    length = u16(position + 6);
                    value = position + 8;
                }
                sequence = is("SQ");
            } else {
                length = u32(position + 4);
                value = position + 8;
            }

            if (group == 0x7FE0 && element == 0x0010 && depth == 0) {
                s->pixelOffset = value;
                s->pixelLength = length;
                return true;
            }

            if (sequence || length == undefinedLength) {
                const qint64 sequenceEnd = length == undefinedLength ? end : value + length;
                if (sequenceEnd > end)
                    return false;
                qint64 at = value;
                while (at + 8 <= sequenceEnd) {
                    const quint16 itemElement = u16(at + 2);
                    const quint32 itemLength = u32(at + 4);
                    if (u16(at) != 0xFFFE)
                        return false;
                    at += 8;
                    if (itemElement == 0xE0DD)
                        break;
                    if (itemLength == undefinedLength) {
                        if (!elements(at, sequenceEnd, depth + 1))
                            return false;
                    } else {
                        if (at + itemLength > sequenceEnd)
                            return false;
                        qint64 inside = at;
                        if (!elements(inside, at + itemLength, depth + 1))
                            return false;
                        at += itemLength;
                    }
                }
                position = length == undefinedLength ? at : sequenceEnd;
                continue;
            }

            if (value + length > end)
                return false;
            record(group, element, value, length, depth);
            position = value + length;
        }
        return true;
    }

    void record(quint16 group, quint16 element, qint64 at, quint32 length, int depth) {
        const quint32 tag = (quint32(group) << 16) | element;
        // An enhanced multi-frame file keeps its geometry inside sequences;
        // the first one found there stands for the file.
        if (depth > 0) {
            switch (tag) {
            case 0x00280030: case 0x00180050: case 0x00180088: case 0x00200032: case 0x00200037: break;
            default: return;
            }
        }
        switch (tag) {
        case 0x00020010: s->transferSyntax = text(at, length); break;
        case 0x00080060: s->modality = QString::fromLatin1(text(at, length)); break;
        case 0x0008103E: s->description = QString::fromUtf8(text(at, length)); break;
        case 0x0020000E: s->series = QString::fromLatin1(text(at, length)); break;
        case 0x00200011: s->seriesNumber = text(at, length).toInt(); break;
        case 0x00200012: s->acquisition = text(at, length).toInt(); break;
        case 0x00200013: s->instance = text(at, length).toInt(); break;
        case 0x00280002: if (length >= 2) s->samples = u16(at); break;
        case 0x00280004: s->inverted = text(at, length) == "MONOCHROME1"; break;
        case 0x00280008: s->frames = std::max(1, text(at, length).toInt()); break;
        case 0x00280010: if (length >= 2) s->rows = u16(at); break;
        case 0x00280011: if (length >= 2) s->columns = u16(at); break;
        case 0x00280100: if (length >= 2) s->bits = u16(at); break;
        case 0x00280101: if (length >= 2) s->stored = u16(at); break;
        case 0x00280103: if (length >= 2) s->isSigned = u16(at) == 1; break;
        case 0x00281052: s->intercept = text(at, length).toDouble(); break;
        case 0x00281053: {
            const double slope = text(at, length).toDouble();
            if (slope != 0)
                s->slope = slope;
            break;
        }
        case 0x00280030: {
            const QList<double> v = numbers(at, length);
            if (v.size() >= 2 && s->rowSpacing == 0) {
                s->rowSpacing = v[0];
                s->columnSpacing = v[1];
            }
            break;
        }
        case 0x00180050: if (s->thickness == 0) s->thickness = text(at, length).toDouble(); break;
        case 0x00180088: if (s->between == 0) s->between = text(at, length).toDouble(); break;
        case 0x00200032: {
            const QList<double> v = numbers(at, length);
            if (v.size() >= 3 && !s->hasPosition) {
                std::copy_n(v.begin(), 3, s->position);
                s->hasPosition = true;
            }
            break;
        }
        case 0x00200037: {
            const QList<double> v = numbers(at, length);
            if (v.size() >= 6 && !s->hasOrientation) {
                std::copy_n(v.begin(), 6, s->orientation);
                s->hasOrientation = true;
            }
            break;
        }
        }
    }

    const uchar *d;
    qint64 n;
    Slice *s;
    bool m_explicit = true;
    // Whether the encoding of the data after the file's header is known yet.
    bool m_settled = false;
    bool m_stopped = false;
};

// The file's header, without its pixels.
bool readHeader(const QString &path, Slice *slice, bool needsPreamble) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() < 136)
        return false;
    const uchar *data = file.map(0, file.size());
    if (!data)
        return false;
    if (needsPreamble && std::memcmp(data + 128, "DICM", 4) != 0)
        return false;
    slice->path = path;
    return Parser(data, file.size(), slice).parse();
}

bool plainEncoding(const QByteArray &syntax) {
    return syntax.isEmpty() || syntax == "1.2.840.10008.1.2" || syntax == "1.2.840.10008.1.2.1";
}

// What a compressed file is compressed with, for the messages that name it.
QString encodingName(const QByteArray &syntax) {
    if (syntax == "1.2.840.10008.1.2.5")
        return "RLE";
    if (syntax == "1.2.840.10008.1.2.4.80" || syntax == "1.2.840.10008.1.2.4.81")
        return "JPEG-LS";
    if (syntax == "1.2.840.10008.1.2.4.90" || syntax == "1.2.840.10008.1.2.4.91")
        return "JPEG 2000";
    if (syntax.startsWith("1.2.840.10008.1.2.4.20"))
        return "HTJ2K";
    if (syntax.startsWith("1.2.840.10008.1.2.4.10"))
        return "MPEG";
    if (syntax.startsWith("1.2.840.10008.1.2.4."))
        return "JPEG";
    if (syntax == "1.2.840.10008.1.2.1.99" || syntax.startsWith("1.2.840.10008.1.2.8."))
        return "Deflate";
    if (syntax == "1.2.840.10008.1.2.2")
        return "big-endian";
    return QString::fromLatin1(syntax);
}

// The ffmpeg demuxer that reads one image of this encoding from a pipe, or
// nothing when ffmpeg isn't the way to read it.
QString ffmpegFormat(const QByteArray &syntax) {
    const QString name = encodingName(syntax);
    return name == "JPEG" ? "jpeg_pipe" : name == "JPEG-LS" ? "jpegls_pipe" : name == "JPEG 2000" ? "j2k_pipe" : QString();
}

bool readable(const QByteArray &syntax) {
    return plainEncoding(syntax) || syntax == "1.2.840.10008.1.2.5" || !ffmpegFormat(syntax).isEmpty();
}

// Why a slice's pixels couldn't be read: an error code and its detail.
struct Problem {
    QString error;
    QString detail;
};

// The compressed bytes of each frame. Compressed pixel data is a run of
// items: a table of offsets, which may be empty, then the fragments.
bool frames(const uchar *data, qint64 size, const Slice &slice, QList<QByteArray> *out) {
    QList<QByteArray> fragments;
    QByteArray table;
    qint64 at = slice.pixelOffset;
    for (bool first = true; at + 8 <= size; first = false) {
        const quint16 element = qFromLittleEndian<quint16>(data + at + 2);
        const quint32 length = qFromLittleEndian<quint32>(data + at + 4);
        if (qFromLittleEndian<quint16>(data + at) != 0xFFFE)
            return false;
        at += 8;
        if (element == 0xE0DD)
            break;
        if (at + length > size)
            return false;
        const QByteArray bytes(reinterpret_cast<const char *>(data + at), length);
        if (first)
            table = bytes;
        else
            fragments << bytes;
        at += length;
    }
    if (fragments.isEmpty())
        return false;
    if (slice.frames == 1) {
        out->append(fragments.join());
    } else if (fragments.size() == slice.frames) {
        *out = fragments;
    } else if (table.size() >= slice.frames * 4) {
        // Frames split over several fragments: the table says where each
        // starts, counted from the first fragment's item header.
        QByteArray all;
        QList<qint64> starts;
        for (const QByteArray &fragment : fragments) {
            starts << all.size();
            all += fragment;
        }
        for (int frame = 0; frame < slice.frames; ++frame) {
            auto begin = [&](int index) -> qint64 {
                if (index >= slice.frames)
                    return all.size();
                const qint64 offset = qFromLittleEndian<quint32>(table.constData() + index * 4);
                // Offsets count the 8-byte item headers that `all` leaves out.
                qint64 skipped = 0;
                qint64 raw = 0;
                for (int i = 0; i < fragments.size() && raw < offset; ++i) {
                    raw += 8 + fragments[i].size();
                    skipped += 8;
                }
                return offset - skipped;
            };
            const qint64 from = begin(frame), to = begin(frame + 1);
            if (from < 0 || to > all.size() || from >= to)
                return false;
            out->append(all.mid(from, to - from));
        }
    } else {
        return false;
    }
    return true;
}

// DICOM's run-length encoding: up to 15 byte planes, each packed on its own,
// the most significant byte of a sample first. Returns little-endian samples.
QByteArray unpackRle(const QByteArray &frame, qint64 pixels, int width) {
    if (frame.size() < 64)
        return {};
    const auto *header = reinterpret_cast<const uchar *>(frame.constData());
    const quint32 segments = qFromLittleEndian<quint32>(header);
    if (segments != quint32(width))
        return {};
    QByteArray out(pixels * width, '\0');
    for (quint32 segment = 0; segment < segments; ++segment) {
        qint64 at = qFromLittleEndian<quint32>(header + 4 + segment * 4);
        const qint64 end = segment + 1 < segments ? qFromLittleEndian<quint32>(header + 8 + segment * 4) : frame.size();
        if (at < 64 || end > frame.size() || at > end)
            return {};
        char *to = out.data() + (width - 1 - segment);
        qint64 written = 0;
        while (written < pixels && at < end) {
            const int control = qint8(frame[at++]);
            if (control >= 0) {
                for (int i = 0; i <= control && written < pixels && at < end; ++i, ++written)
                    to[written * width] = frame[at++];
            } else if (control != -128 && at < end) {
                const char value = frame[at++];
                for (int i = 0; i <= -control && written < pixels; ++i, ++written)
                    to[written * width] = value;
            }
        }
        if (written < pixels)
            return {};
    }
    return out;
}

// What a compressed image says about its own samples, which is what counts
// once it is decoded: the DICOM header beside it is sometimes wrong.
struct StreamInfo {
    int precision = 0;
    bool isSigned = false;
    bool jpeg2000 = false;
    bool losslessJpeg = false;
};

StreamInfo streamInfo(const QByteArray &frame) {
    StreamInfo info;
    const auto *b = reinterpret_cast<const uchar *>(frame.constData());
    const qsizetype n = frame.size();
    // JPEG 2000: the size marker follows the start marker, and gives the
    // depth of the first component with its sign in the top bit.
    const qsizetype siz = frame.indexOf(QByteArray::fromHex("ff4fff51"));
    if (siz >= 0 && siz + 43 <= n) {
        info.jpeg2000 = true;
        info.precision = (b[siz + 42] & 0x7f) + 1;
        info.isSigned = b[siz + 42] & 0x80;
        return info;
    }
    // JPEG and JPEG-LS: walk the markers to the start of frame.
    for (qsizetype at = 2; at + 9 < n && b[at] == 0xff;) {
        const int marker = b[at + 1];
        const bool frameStart = (marker >= 0xc0 && marker <= 0xcf && marker != 0xc4 && marker != 0xc8 && marker != 0xcc)
            || marker == 0xf7;
        if (frameStart) {
            info.precision = b[at + 4];
            info.losslessJpeg = marker == 0xc3;
            return info;
        }
        at += 2 + ((b[at + 2] << 8) | b[at + 3]);
    }
    return info;
}

// One compressed image through ffmpeg: one byte a sample, or two.
QByteArray decodeWithFfmpeg(const QString &ffmpeg, const QString &format, const QByteArray &frame) {
    QProcess process;
    process.start(ffmpeg, {"-v", "error", "-f", format, "-i", "pipe:0", "-frames:v", "1", "-f", "rawvideo", "pipe:1"});
    if (!process.waitForStarted())
        return {};
    process.write(frame);
    process.closeWriteChannel();
    if (!process.waitForFinished(60000)) {
        process.kill();
        process.waitForFinished();
        return {};
    }
    return process.readAllStandardOutput();
}

// Copies one file's frames into the volume, starting at slice `z`.
Problem readPixels(const Slice &slice, Volume *volume, int z, const QString &ffmpeg) {
    const Problem damaged{"truncated", QFileInfo(slice.path).fileName()};
    QFile file(slice.path);
    if (!file.open(QIODevice::ReadOnly))
        return damaged;
    const uchar *data = file.map(0, file.size());
    if (!data || slice.pixelOffset < 0)
        return damaged;
    const qint64 perFrame = qint64(slice.rows) * slice.columns;
    const qint64 count = perFrame * slice.frames;
    int width = slice.bits / 8;

    // The samples of every frame, little endian, `width` bytes each; then
    // how far ffmpeg stretched them, how many bits carry the value, and
    // what to take off for a signed JPEG 2000 image.
    QByteArray decoded;
    const uchar *from = nullptr;
    int stretched = 0;
    int stored = slice.stored > 0 && slice.stored <= slice.bits ? slice.stored : slice.bits;
    bool isSigned = slice.isSigned;
    int offset = 0;
    if (plainEncoding(slice.transferSyntax)) {
        if (slice.pixelLength == undefinedLength || slice.pixelOffset + count * width > file.size())
            return damaged;
        from = data + slice.pixelOffset;
    } else {
        QList<QByteArray> packed;
        if (slice.pixelLength != undefinedLength || !frames(data, file.size(), slice, &packed))
            return damaged;
        const QString format = ffmpegFormat(slice.transferSyntax);
        for (const QByteArray &frame : packed) {
            // Lossless JPEG is decoded here: ffmpeg gets its 16-bit images
            // wrong. Everything else JPEG goes through ffmpeg.
            int lossless = 0;
            QByteArray samples = format == "jpeg_pipe" ? decodeLosslessJpeg(frame, perFrame, &lossless) : QByteArray();
            if (lossless > 0) {
                width = lossless <= 8 ? 1 : 2;
                stored = lossless;
                decoded += samples;
                continue;
            }
            // A lossless JPEG that can't be decoded here is damaged: handing
            // it to ffmpeg would show a wrong picture rather than none.
            if (format == "jpeg_pipe" && streamInfo(frame).losslessJpeg)
                return damaged;
            samples = format.isEmpty() ? unpackRle(frame, perFrame, width) : decodeWithFfmpeg(ffmpeg, format, frame);
            if (!format.isEmpty()) {
                // ffmpeg decides the sample size from the image itself.
                if (samples.size() == perFrame * 3 || samples.size() == perFrame * 3 / 2)
                    return {"color", {}};
                if (samples.size() != perFrame && samples.size() != perFrame * 2)
                    return damaged;
                width = samples.size() / perFrame;
                // ffmpeg hands gray samples over in 8 or 16 bits, moved up
                // to fill them. A signed JPEG 2000 image comes shifted to
                // start at zero instead.
                const StreamInfo info = streamInfo(frame);
                if (info.precision > 0 && info.precision <= width * 8) {
                    stored = info.precision;
                    stretched = width * 8 - info.precision;
                    if (info.jpeg2000) {
                        offset = info.isSigned ? 1 << (info.precision - 1) : 0;
                        isSigned = false;
                    }
                }
            } else if (samples.isEmpty()) {
                return damaged;
            }
            decoded += samples;
        }
        if (decoded.size() != count * width)
            return damaged;
        from = reinterpret_cast<const uchar *>(decoded.constData());
    }

    // Signed samples narrower than their container carry their sign in the
    // highest stored bit.
    const int shift = 32 - stored;
    float *to = volume->voxels.data() + qsizetype(z) * slice.rows * slice.columns;
    for (qint64 i = 0; i < count; ++i) {
        const quint32 raw = (width == 1 ? from[i] : qFromLittleEndian<quint16>(from + i * 2)) >> stretched;
        const double v = isSigned ? double(qint32(raw << shift) >> shift) : double(raw) - offset;
        to[i] = float(v * slice.slope + slice.intercept);
    }
    return {};
}

}

namespace scan {

LoadResult loadDicom(const QString &path, bool isFolder, const QString &seriesId) {
    QList<Slice> found;
    Slice opened;

    if (isFolder) {
        // A folder exported from a scanner or a disc nests its series a few
        // levels down, so look through all of it, within reason.
        QDirIterator files(path, QDir::Files | QDir::Readable, QDirIterator::Subdirectories);
        for (int seen = 0; files.hasNext() && seen < 50000; ++seen) {
            Slice slice;
            if (readHeader(files.next(), &slice, true))
                found << slice;
        }
        if (found.isEmpty())
            return failure("empty-folder", QFileInfo(path).fileName());
    } else {
        if (!readHeader(path, &opened, false))
            return failure("unknown", QFileInfo(path).fileName());
        for (const QFileInfo &info : QDir(QFileInfo(path).absolutePath()).entryInfoList(QDir::Files | QDir::Readable)) {
            Slice slice;
            if (readHeader(info.absoluteFilePath(), &slice, true))
                found << slice;
        }
        // A file without the preamble isn't picked up by the scan above.
        if (std::none_of(found.begin(), found.end(), [&](const Slice &slice) { return slice.path == opened.path; }))
            found << opened;
    }

    // Every series that is here, for choosing between them.
    LoadResult result;
    QHash<QString, int> index;
    for (const Slice &slice : found) {
        if (!index.contains(slice.series)) {
            index.insert(slice.series, result.series.size());
            SeriesInfo info;
            info.id = slice.series;
            info.description = slice.description;
            info.modality = slice.modality;
            info.number = slice.seriesNumber;
            info.columns = slice.columns;
            info.rows = slice.rows;
            result.series << info;
        }
        result.series[index.value(slice.series)].images += slice.frames;
    }
    std::stable_sort(result.series.begin(), result.series.end(), [](const SeriesInfo &a, const SeriesInfo &b) {
        return a.number < b.number;
    });

    // The series that was asked for; else the one the opened file belongs
    // to; else, for a folder, the one with the most images.
    QString wanted = seriesId;
    if (wanted.isNull() || !index.contains(wanted)) {
        wanted = isFolder ? std::max_element(result.series.begin(), result.series.end(),
                                             [](const SeriesInfo &a, const SeriesInfo &b) { return a.images < b.images; })
                                ->id
                          : opened.series;
    }
    result.seriesId = wanted;
    auto fail = [&](const QString &error, const QString &detail = {}) {
        result.error = error;
        result.detail = detail;
        return result;
    };

    Slice chosen = *std::find_if(found.begin(), found.end(), [&](const Slice &slice) { return slice.series == wanted; });
    if (!isFolder && opened.series == wanted)
        chosen = opened;

    if (!readable(chosen.transferSyntax)) {
        const QString name = encodingName(chosen.transferSyntax);
        // Big-endian files aren't compressed, only written the other way round.
        return name == "big-endian" ? fail("unsupported", "big-endian DICOM") : fail("compressed", name);
    }
    if (chosen.samples != 1)
        return fail("color");
    if (chosen.bits != 8 && chosen.bits != 16)
        return fail("unsupported", QString("DICOM %1-bit").arg(chosen.bits));
    if (chosen.pixelOffset < 0)
        return fail("truncated", QFileInfo(chosen.path).fileName());
    QString ffmpeg;
    if (!ffmpegFormat(chosen.transferSyntax).isEmpty()) {
        ffmpeg = QStandardPaths::findExecutable("ffmpeg");
        if (ffmpeg.isEmpty())
            return fail("ffmpeg", encodingName(chosen.transferSyntax));
    }

    // The rest of the series: the same series, cut and stored the same way.
    QList<Slice> slices;
    for (const Slice &slice : found) {
        if (slice.series == chosen.series && slice.rows == chosen.rows && slice.columns == chosen.columns
            && slice.bits == chosen.bits && slice.samples == 1 && slice.frames == chosen.frames
            && slice.transferSyntax == chosen.transferSyntax && slice.pixelOffset >= 0)
            slices << slice;
    }
    if (chosen.frames > 1)
        slices = {chosen};

    // Slices are ordered by where they sit along the normal of the image
    // plane, which holds whatever order the files are named or numbered in.
    const double *o = chosen.orientation;
    const double normal[3] = {o[1] * o[5] - o[2] * o[4], o[2] * o[3] - o[0] * o[5], o[0] * o[4] - o[1] * o[3]};
    const bool placed = std::all_of(slices.begin(), slices.end(), [](const Slice &slice) {
        return slice.hasPosition && slice.hasOrientation;
    });
    for (Slice &slice : slices) {
        slice.along = placed ? slice.position[0] * normal[0] + slice.position[1] * normal[1]
                                   + slice.position[2] * normal[2]
                             : slice.instance;
    }
    // Within one position, images are in the order they were taken.
    std::stable_sort(slices.begin(), slices.end(), [](const Slice &a, const Slice &b) {
        return a.acquisition != b.acquisition ? a.acquisition < b.acquisition : a.instance < b.instance;
    });
    auto place = [](const Slice &slice) { return qRound64(slice.along * 1000); };
    std::stable_sort(slices.begin(), slices.end(), [&](const Slice &a, const Slice &b) { return place(a) < place(b); });

    // A time series or a diffusion set has several images at every position:
    // as many volumes as there are images at each, when that number is the
    // same throughout.
    int positions = slices.size();
    int volumes = 1;
    if (placed && chosen.frames == 1 && slices.size() > 1) {
        QList<int> runs;
        for (int i = 0; i < slices.size(); ++i) {
            if (i > 0 && place(slices[i]) == place(slices[i - 1]))
                ++runs.last();
            else
                runs << 1;
        }
        if (runs.first() > 1 && std::all_of(runs.begin(), runs.end(), [&](int run) { return run == runs.first(); })) {
            volumes = runs.first();
            positions = runs.size();
        }
    }

    Volume volume;
    volume.nx = chosen.columns;
    volume.ny = chosen.rows;
    volume.nz = chosen.frames > 1 ? chosen.frames : positions;
    volume.nt = volumes;
    volume.sx = chosen.columnSpacing > 0 ? chosen.columnSpacing : 1;
    volume.sy = chosen.rowSpacing > 0 ? chosen.rowSpacing : 1;
    volume.sz = chosen.between > 0 ? chosen.between : chosen.thickness > 0 ? chosen.thickness : 1;
    if (placed && positions > 1) {
        const double span = std::abs(slices.last().along - slices.first().along) / (positions - 1);
        if (span > 1e-6)
            volume.sz = span;
    }
    volume.description = chosen.description;
    volume.modality = chosen.modality;
    volume.voxels.resize(qsizetype(volume.nx) * volume.ny * volume.nz * volume.nt);

    // Each file fills its own slice, so they are read side by side: a
    // compressed series is one ffmpeg run per image.
    QList<int> order(slices.size());
    std::iota(order.begin(), order.end(), 0);
    QList<Problem> problems(slices.size());
    QtConcurrent::blockingMap(order, [&](int i) {
        // Sorted by position and then time; stored a volume at a time.
        const int z = volumes > 1 ? (i % volumes) * positions + i / volumes : i;
        problems[i] = readPixels(slices[i], &volume, z, ffmpeg);
    });
    for (const Problem &problem : problems) {
        if (!problem.error.isEmpty())
            return fail(problem.error, problem.detail);
    }
    if (chosen.inverted) {
        // MONOCHROME1 stores white as the lowest value.
        const auto [low, high] = std::minmax_element(volume.voxels.begin(), volume.voxels.end());
        const float sum = *low + *high;
        for (float &v : volume.voxels)
            v = sum - v;
    }

    // DICOM's patient axes already point left, posterior, superior.
    const double directions[3][3] = {
        {o[0], o[3], normal[0]}, {o[1], o[4], normal[1]}, {o[2], o[5], normal[2]}};
    result.volume = finish(std::move(volume), directions, chosen.hasOrientation && (placed || chosen.frames > 1));
    return result;
}

}
