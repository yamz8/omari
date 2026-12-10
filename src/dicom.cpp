// Reads uncompressed DICOM images and gathers the files of one series into a
// volume. It parses only what a viewer needs: the image's size and encoding,
// where the slice sits in the patient, and the pixels.

#include "volume.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QtEndian>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

struct Slice {
    QString path;
    QString series;
    QString description;
    QString modality;
    QByteArray transferSyntax;
    int rows = 0, columns = 0;
    int bits = 0, samples = 1, frames = 1, instance = 0;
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
                m_explicit = syntax != "1.2.840.10008.1.2";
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
        case 0x00200013: s->instance = text(at, length).toInt(); break;
        case 0x00280002: if (length >= 2) s->samples = u16(at); break;
        case 0x00280004: s->inverted = text(at, length) == "MONOCHROME1"; break;
        case 0x00280008: s->frames = std::max(1, text(at, length).toInt()); break;
        case 0x00280010: if (length >= 2) s->rows = u16(at); break;
        case 0x00280011: if (length >= 2) s->columns = u16(at); break;
        case 0x00280100: if (length >= 2) s->bits = u16(at); break;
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

bool plainEncoding(const Slice &slice) {
    return slice.transferSyntax.isEmpty() || slice.transferSyntax == "1.2.840.10008.1.2"
        || slice.transferSyntax == "1.2.840.10008.1.2.1";
}

// What a compressed file is compressed with, for the message that says the
// viewer can't open it.
QString encodingName(const QByteArray &syntax) {
    if (syntax == "1.2.840.10008.1.2.5")
        return "RLE";
    if (syntax == "1.2.840.10008.1.2.4.80" || syntax == "1.2.840.10008.1.2.4.81")
        return "JPEG-LS";
    if (syntax == "1.2.840.10008.1.2.4.90" || syntax == "1.2.840.10008.1.2.4.91")
        return "JPEG 2000";
    if (syntax.startsWith("1.2.840.10008.1.2.4.20"))
        return "HTJ2K";
    if (syntax.startsWith("1.2.840.10008.1.2.4."))
        return "JPEG";
    if (syntax == "1.2.840.10008.1.2.1.99")
        return "Deflate";
    if (syntax == "1.2.840.10008.1.2.2")
        return "Big Endian";
    return QString::fromLatin1(syntax);
}

// Copies one file's frames into the volume, starting at slice `z`.
bool readPixels(const Slice &slice, Volume *volume, int z) {
    QFile file(slice.path);
    if (!file.open(QIODevice::ReadOnly))
        return false;
    const uchar *data = file.map(0, file.size());
    const int width = slice.bits / 8;
    const qint64 count = qint64(slice.rows) * slice.columns * slice.frames;
    if (!data || slice.pixelOffset < 0 || slice.pixelOffset + count * width > file.size())
        return false;
    const uchar *from = data + slice.pixelOffset;
    float *to = volume->voxels.data() + qsizetype(z) * slice.rows * slice.columns;
    for (qint64 i = 0; i < count; ++i) {
        double v;
        if (width == 1)
            v = slice.isSigned ? double(qint8(from[i])) : double(from[i]);
        else if (slice.isSigned)
            v = qFromLittleEndian<qint16>(from + i * 2);
        else
            v = qFromLittleEndian<quint16>(from + i * 2);
        to[i] = float(v * slice.slope + slice.intercept);
    }
    return true;
}

}

namespace scan {

LoadResult loadDicom(const QString &path, bool isFolder) {
    QList<Slice> found;
    Slice chosen;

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
        // The series with the most images is the one worth opening first.
        QHash<QString, int> sizes;
        for (const Slice &slice : found)
            sizes[slice.series] += slice.frames;
        chosen = *std::max_element(found.begin(), found.end(), [&](const Slice &a, const Slice &b) {
            return sizes[a.series] < sizes[b.series];
        });
    } else {
        if (!readHeader(path, &chosen, false))
            return failure("unknown", QFileInfo(path).fileName());
        if (chosen.frames > 1) {
            found << chosen;
        } else {
            for (const QFileInfo &info : QDir(QFileInfo(path).absolutePath()).entryInfoList(QDir::Files | QDir::Readable)) {
                Slice slice;
                if (readHeader(info.absoluteFilePath(), &slice, true))
                    found << slice;
            }
            // A file without the preamble isn't picked up by the scan above.
            if (found.isEmpty())
                found << chosen;
        }
    }

    if (!plainEncoding(chosen))
        return failure("compressed", encodingName(chosen.transferSyntax));
    if (chosen.samples != 1)
        return failure("color");
    if (chosen.bits != 8 && chosen.bits != 16)
        return failure("unsupported", QString("DICOM %1-bit").arg(chosen.bits));
    if (chosen.pixelOffset < 0 || chosen.pixelLength == undefinedLength)
        return failure("truncated");

    // The rest of the series: the same series, cut the same way.
    QList<Slice> slices;
    for (const Slice &slice : found) {
        if (slice.series == chosen.series && slice.rows == chosen.rows && slice.columns == chosen.columns
            && slice.bits == chosen.bits && slice.samples == 1 && slice.frames == chosen.frames
            && plainEncoding(slice) && slice.pixelOffset >= 0)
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
    std::stable_sort(slices.begin(), slices.end(), [](const Slice &a, const Slice &b) { return a.along < b.along; });

    Volume volume;
    volume.nx = chosen.columns;
    volume.ny = chosen.rows;
    volume.nz = chosen.frames > 1 ? chosen.frames : int(slices.size());
    volume.sx = chosen.columnSpacing > 0 ? chosen.columnSpacing : 1;
    volume.sy = chosen.rowSpacing > 0 ? chosen.rowSpacing : 1;
    volume.sz = chosen.between > 0 ? chosen.between : chosen.thickness > 0 ? chosen.thickness : 1;
    if (placed && slices.size() > 1) {
        const double span = std::abs(slices.last().along - slices.first().along) / (slices.size() - 1);
        if (span > 1e-6)
            volume.sz = span;
    }
    volume.description = chosen.description;
    volume.modality = chosen.modality;
    volume.voxels.resize(qsizetype(volume.nx) * volume.ny * volume.nz);
    for (int i = 0; i < slices.size(); ++i) {
        if (!readPixels(slices[i], &volume, i))
            return failure("truncated", QFileInfo(slices[i].path).fileName());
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
    LoadResult result;
    result.volume = finish(std::move(volume), directions, chosen.hasOrientation && (placed || chosen.frames > 1));
    return result;
}

}
