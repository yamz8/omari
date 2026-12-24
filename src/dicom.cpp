// Reads DICOM images and gathers the files of one series into a volume. It
// parses only what a viewer needs: the image's size and encoding, where each
// slice sits in the patient, the pixels, and the few details about the
// patient and the acquisition that a viewer shows. An enhanced multi-frame
// file is taken apart into its frames, each placed, rescaled and ordered by
// what its functional groups say, and then gathered like separate files.

#include "volume.h"

#include "dicomtext.h"
#include "losslessjpeg.h"
#include "sidecar.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QDate>
#include <QFileInfo>
#include <QHash>
#include <QMap>
#include <QSet>
#include <QProcess>
#include <QStandardPaths>
#include <QTime>
#include <QThreadPool>
#include <QtConcurrent>
#include <QtEndian>

#include <algorithm>
#include <array>
#include <tuple>
#include <cmath>
#include <cstring>
#include <numeric>

namespace {

// One image: a file of its own, or one frame of a multi-frame file.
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
    qint64 fileSize = 0;
    // The ranges of values the image asks to be shown with: their centers,
    // widths, and the names they go by, as the file writes them.
    QList<double> windowCenters, windowWidths;
    QByteArray windowNames;
    // Which of the file's frames this is.
    int frame = 0;
    // The echo time, which differs between the volumes of a multi-echo scan.
    bool hasEcho = false;
    double echo = 0;
    // What an enhanced file says about the frame: the stack it belongs to,
    // its kind (magnitude, phase, a field map...), and where it falls along
    // each of the file's dimensions, which orders the frames at one place.
    QByteArray stack, type, component;
    QList<quint32> dimensions;
    // Which volume of a time series the image belongs to, when it says:
    // the temporal position of an enhanced frame or of a classic image.
    bool hasTemporal = false;
    quint32 temporal = 0;
    // The image's own id, which a copy of the same image shares.
    QByteArray sop;
    // How a series that doesn't fit one grid is cut into parts: the plane
    // of each part when the series' slices lie several ways, and which part
    // it is when parts of one plane are several. -1 and 0 when not cut so.
    int plane = -1;
    int part = 0;
    // Set when the slices of a part can't be put in evenly spaced stacks.
    bool uneven = false;
    // Where the slice sits along the series' normal, for sorting.
    double along = 0;
    // The undecoded values of the elements behind Volume::details, by tag.
    QHash<quint32, QByteArray> details;
};

// What an enhanced multi-frame file says about one frame in its per-frame
// functional groups, or about every frame in its shared ones.
struct FrameInfo {
    bool hasPosition = false, hasOrientation = false, hasSpacing = false, hasThickness = false, hasBetween = false;
    bool hasSlope = false, hasIntercept = false, hasEcho = false, hasContent = false;
    double position[3] = {0, 0, 0};
    double orientation[6] = {0, 0, 0, 0, 0, 0};
    double rowSpacing = 0, columnSpacing = 0, thickness = 0, between = 0;
    double slope = 1, intercept = 0, echo = 0;
    QList<double> windowCenters, windowWidths;
    QByteArray windowNames;
    QByteArray stack, type, component;
    QList<quint32> dimensions;
    bool hasTemporal = false;
    quint32 temporal = 0;
};

// A file's header: the file itself, and what its functional groups say.
struct Header {
    Slice file;
    FrameInfo shared;
    QList<FrameInfo> frames;
    bool hasGroups = false;
};

const quint32 sharedGroups = 0x52009229;
const quint32 perFrameGroups = 0x52009230;

// The elements the details come from. Group 0018 holds the acquisition, which
// an enhanced multi-frame file keeps inside its functional groups, so those
// are also taken from there when the top level doesn't have them.
bool isDetail(quint32 tag) {
    switch (tag) {
    case 0x00080005: // SpecificCharacterSet
    case 0x00080020: case 0x00080030: case 0x00080060: case 0x00080070: case 0x00080080:
    case 0x00081030: case 0x0008103E: case 0x00081090:
    case 0x00100010: case 0x00100020: case 0x00100030: case 0x00100040: case 0x00101010:
    case 0x00180010: case 0x00180015: case 0x00180020: case 0x00180021: case 0x00180024:
    case 0x00180050: case 0x00180080: case 0x00180081: case 0x00180082: case 0x00180083:
    case 0x00180087: case 0x00180088: case 0x00180091: case 0x00180095: case 0x00181030:
    case 0x00181250: case 0x00181314: case 0x00185100: case 0x00189082:
        return true;
    }
    return false;
}

// The sequences an enhanced file's frames are described in. Written without
// value representations and with a length, a sequence only shows itself by
// its tag.
bool isGroupSequence(quint32 tag) {
    switch (tag) {
    case sharedGroups: case perFrameGroups:
    case 0x00209111: case 0x00209113: case 0x00209116: case 0x00289110: case 0x00289145:
    case 0x00189226: case 0x00189114: case 0x00189112: case 0x00189119: case 0x00189006:
    case 0x00189042: case 0x00189125: case 0x00189115: case 0x00189117: case 0x00289132:
        return true;
    }
    return false;
}

const quint32 undefinedLength = 0xFFFFFFFF;

class Parser {
public:
    Parser(const uchar *data, qint64 size, Header *header) : d(data), n(size), h(header), s(&header->file) {}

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
            const quint32 tag = (quint32(group) << 16) | element;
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
                sequence = isGroupSequence(tag);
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
                // Which sequences this one sits in, and so which frame the
                // items of the per-frame groups describe.
                m_path << tag;
                if (depth == 0 && (tag == sharedGroups || tag == perFrameGroups))
                    h->hasGroups = true;
                qint64 at = value;
                for (int item = 0; at + 8 <= sequenceEnd; ++item) {
                    const quint16 itemElement = u16(at + 2);
                    const quint32 itemLength = u32(at + 4);
                    if (u16(at) != 0xFFFE)
                        return false;
                    at += 8;
                    if (itemElement == 0xE0DD)
                        break;
                    if (depth == 0 && tag == perFrameGroups) {
                        m_frame = item;
                        if (h->frames.size() <= item)
                            h->frames.resize(item + 1);
                    }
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
                m_path.removeLast();
                position = length == undefinedLength ? at : sequenceEnd;
                continue;
            }

            if (value + length > end)
                return false;
            record(tag, value, length, depth);
            position = value + length;
        }
        return true;
    }

    // The frame a value inside the functional groups describes: every frame
    // for the shared groups. Only an element straight inside one of the
    // groups' own sequences counts, not one in a vendor's private copy.
    FrameInfo *frameInfo() {
        if (m_path.size() != 2)
            return nullptr;
        if (m_path[0] == sharedGroups)
            return &h->shared;
        if (m_path[0] == perFrameGroups && m_frame >= 0 && m_frame < h->frames.size())
            return &h->frames[m_frame];
        return nullptr;
    }

    void recordFrame(FrameInfo *f, quint32 within, quint32 tag, qint64 at, quint32 length) {
        auto ul = [&] {
            QList<quint32> values;
            for (quint32 i = 0; i + 4 <= length; i += 4)
                values << u32(at + i);
            return values;
        };
        switch ((quint64(within) << 32) | tag) {
        case 0x0020911300200032ull: {
            const QList<double> v = numbers(at, length);
            if (v.size() >= 3) {
                std::copy_n(v.begin(), 3, f->position);
                f->hasPosition = true;
            }
            break;
        }
        case 0x0020911600200037ull: {
            const QList<double> v = numbers(at, length);
            if (v.size() >= 6) {
                std::copy_n(v.begin(), 6, f->orientation);
                f->hasOrientation = true;
            }
            break;
        }
        case 0x0028911000280030ull: {
            const QList<double> v = numbers(at, length);
            if (v.size() >= 2) {
                f->rowSpacing = v[0];
                f->columnSpacing = v[1];
                f->hasSpacing = true;
            }
            break;
        }
        case 0x0028911000180050ull: f->thickness = text(at, length).toDouble(); f->hasThickness = true; break;
        case 0x0028911000180088ull: f->between = text(at, length).toDouble(); f->hasBetween = true; break;
        case 0x0028914500281052ull: f->intercept = text(at, length).toDouble(); f->hasIntercept = true; break;
        case 0x0028914500281053ull: {
            const double slope = text(at, length).toDouble();
            if (slope != 0) {
                f->slope = slope;
                f->hasSlope = true;
            }
            break;
        }
        case 0x0018911400189082ull:
            if (length == 8) {
                f->echo = qFromLittleEndian<double>(d + at);
                f->hasEcho = std::isfinite(f->echo);
            }
            break;
        case 0x0028913200281050ull: f->windowCenters = numbers(at, length); break;
        case 0x0028913200281051ull: f->windowWidths = numbers(at, length); break;
        case 0x0028913200281055ull: f->windowNames = text(at, length); break;
        case 0x0020911100209056ull: f->stack = text(at, length); f->hasContent = true; break;
        case 0x0020911100209157ull: f->dimensions = ul(); f->hasContent = true; break;
        case 0x0020911100209128ull:
            if (length >= 4) {
                f->temporal = u32(at);
                f->hasTemporal = true;
            }
            break;
        case 0x0018922600089007ull: f->type = text(at, length); break;
        case 0x0018922600089208ull: f->component = text(at, length); break;
        }
    }

    void record(quint32 tag, qint64 at, quint32 length, int depth) {
        const quint16 group = tag >> 16;
        const bool inGroups = !m_path.isEmpty() && (m_path[0] == sharedGroups || m_path[0] == perFrameGroups);
        if (isDetail(tag) && (depth == 0 || (group == 0x0018 && inGroups && !s->details.contains(tag)))) {
            // EffectiveEchoTime is a binary double, which trimming would spoil.
            s->details.insert(tag, tag == 0x00189082 ? QByteArray(reinterpret_cast<const char *>(d + at), length)
                                                     : text(at, length));
        }
        if (depth > 0) {
            if (FrameInfo *f = frameInfo())
                recordFrame(f, m_path[1], tag, at, length);
            return;
        }
        switch (tag) {
        case 0x00020010: s->transferSyntax = text(at, length); break;
        case 0x00080060: s->modality = QString::fromLatin1(text(at, length)); break;
        case 0x00080018: s->sop = text(at, length); break;
        case 0x00180081: {
            bool ok = false;
            s->echo = text(at, length).split('\\').constFirst().toDouble(&ok);
            s->hasEcho = ok && std::isfinite(s->echo);
            break;
        }
        case 0x0020000E: s->series = QString::fromLatin1(text(at, length)); break;
        case 0x00200011: s->seriesNumber = text(at, length).toInt(); break;
        case 0x00200012: s->acquisition = text(at, length).toInt(); break;
        case 0x00200013: s->instance = text(at, length).toInt(); break;
        case 0x00200100: {
            bool ok = false;
            s->temporal = text(at, length).toUInt(&ok);
            s->hasTemporal = ok;
            break;
        }
        case 0x00280002: if (length >= 2) s->samples = u16(at); break;
        case 0x00280004: s->inverted = text(at, length) == "MONOCHROME1"; break;
        case 0x00280008: s->frames = std::max(1, text(at, length).toInt()); break;
        case 0x00280010: if (length >= 2) s->rows = u16(at); break;
        case 0x00280011: if (length >= 2) s->columns = u16(at); break;
        case 0x00280100: if (length >= 2) s->bits = u16(at); break;
        case 0x00280101: if (length >= 2) s->stored = u16(at); break;
        case 0x00280103: if (length >= 2) s->isSigned = u16(at) == 1; break;
        case 0x00281050: s->windowCenters = numbers(at, length); break;
        case 0x00281051: s->windowWidths = numbers(at, length); break;
        case 0x00281055: s->windowNames = text(at, length); break;
        case 0x00281052: s->intercept = text(at, length).toDouble(); break;
        case 0x00281053: {
            const double slope = text(at, length).toDouble();
            if (slope != 0)
                s->slope = slope;
            break;
        }
        case 0x00280030: {
            const QList<double> v = numbers(at, length);
            if (v.size() >= 2) {
                s->rowSpacing = v[0];
                s->columnSpacing = v[1];
            }
            break;
        }
        case 0x00180050: s->thickness = text(at, length).toDouble(); break;
        case 0x00180088: s->between = text(at, length).toDouble(); break;
        case 0x00200032: {
            const QList<double> v = numbers(at, length);
            if (v.size() >= 3) {
                std::copy_n(v.begin(), 3, s->position);
                s->hasPosition = true;
            }
            break;
        }
        case 0x00200037: {
            const QList<double> v = numbers(at, length);
            if (v.size() >= 6) {
                std::copy_n(v.begin(), 6, s->orientation);
                s->hasOrientation = true;
            }
            break;
        }
        }
    }

    const uchar *d;
    qint64 n;
    Header *h;
    Slice *s;
    bool m_explicit = true;
    // Whether the encoding of the data after the file's header is known yet.
    bool m_settled = false;
    bool m_stopped = false;
    QList<quint32> m_path;
    int m_frame = -1;
};

// Gives a frame what its functional groups say, over what the file says.
void apply(const FrameInfo &f, Slice *s) {
    if (f.hasPosition) {
        std::copy_n(f.position, 3, s->position);
        s->hasPosition = true;
    }
    if (f.hasOrientation) {
        std::copy_n(f.orientation, 6, s->orientation);
        s->hasOrientation = true;
    }
    if (f.hasSpacing) {
        s->rowSpacing = f.rowSpacing;
        s->columnSpacing = f.columnSpacing;
    }
    if (f.hasThickness)
        s->thickness = f.thickness;
    if (f.hasBetween)
        s->between = f.between;
    if (f.hasSlope)
        s->slope = f.slope;
    if (f.hasIntercept)
        s->intercept = f.intercept;
    if (!f.windowCenters.isEmpty() && !f.windowWidths.isEmpty()) {
        s->windowCenters = f.windowCenters;
        s->windowWidths = f.windowWidths;
        s->windowNames = f.windowNames;
    }
    if (f.hasEcho) {
        s->echo = f.echo;
        s->hasEcho = true;
    }
    if (!f.stack.isNull())
        s->stack = f.stack;
    if (!f.type.isNull())
        s->type = f.type;
    if (!f.component.isNull())
        s->component = f.component;
    if (f.hasContent && !f.dimensions.isEmpty())
        s->dimensions = f.dimensions;
    if (f.hasTemporal) {
        s->temporal = f.temporal;
        s->hasTemporal = true;
    }
}

// The image of each of the file's frames. The number of frames comes from
// the header, which may claim more than the file can hold: only as many as
// its pixel data has room for are made, and reading the pixels then finds
// the file cut short.
QList<Slice> framesOf(const Header &header, const uchar *data, qint64 fileSize) {
    const Slice &file = header.file;
    if (file.frames == 1 && !header.hasGroups)
        return {file};
    qint64 room = 1;
    if (file.pixelOffset >= 0 && file.pixelOffset < fileSize) {
        if (file.pixelLength == undefinedLength) {
            // Compressed: no more frames than the items after the table.
            qint64 items = -1;
            for (qint64 at = file.pixelOffset; at + 8 <= fileSize && items < file.frames;) {
                if (qFromLittleEndian<quint16>(data + at) != 0xFFFE || qFromLittleEndian<quint16>(data + at + 2) != 0xE000)
                    break;
                ++items;
                at += 8 + qint64(qFromLittleEndian<quint32>(data + at + 4));
            }
            room = items;
        } else {
            const qint64 perFrame = qint64(file.rows) * file.columns * std::max(1, file.samples) * std::max(1, file.bits / 8);
            room = perFrame > 0 ? (fileSize - file.pixelOffset) / perFrame : 1;
        }
    }
    const int count = int(std::clamp<qint64>(room, 1, file.frames));
    QList<Slice> out;
    out.reserve(count);
    const bool positioned = header.shared.hasPosition
        || std::any_of(header.frames.begin(), header.frames.end(), [](const FrameInfo &f) { return f.hasPosition; });
    for (int i = 0; i < count; ++i) {
        Slice slice = file;
        slice.frame = i;
        apply(header.shared, &slice);
        if (i < header.frames.size())
            apply(header.frames[i], &slice);
        if (!positioned && file.frames > 1 && slice.hasPosition) {
            // An older multi-frame file gives one position: its frames are
            // taken to run from there along the normal, a slice apart.
            const double *o = slice.orientation;
            const double normal[3] = {o[1] * o[5] - o[2] * o[4], o[2] * o[3] - o[0] * o[5], o[0] * o[4] - o[1] * o[3]};
            const double step = slice.between > 0 ? slice.between : slice.thickness > 0 ? slice.thickness : 1;
            for (int a = 0; a < 3; ++a)
                slice.position[a] += i * step * normal[a];
        }
        out << slice;
    }
    return out;
}

// The file's images, without their pixels.
bool readHeader(const QString &path, QList<Slice> *slices, bool needsPreamble) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() < 136)
        return false;
    const uchar *data = file.map(0, file.size());
    if (!data)
        return false;
    if (needsPreamble && std::memcmp(data + 128, "DICM", 4) != 0)
        return false;
    Header header;
    header.file.path = path;
    if (!Parser(data, file.size(), &header).parse())
        return false;
    header.file.fileSize = file.size();
    // Read once the whole header is, which names the character set.
    header.file.description = decodeDicomText(header.file.details.value(0x0008103E), header.file.details.value(0x00080005));
    *slices << framesOf(header, data, file.size());
    return true;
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
    } else if (table.size() >= qint64(slice.frames) * 4) {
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
    quint32 width = 0, height = 0;
    int components = 0;
    bool operator==(const StreamInfo &o) const {
        return precision == o.precision && isSigned == o.isSigned && jpeg2000 == o.jpeg2000
            && losslessJpeg == o.losslessJpeg && width == o.width && height == o.height && components == o.components;
    }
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
        info.width = qFromBigEndian<quint32>(b + siz + 8);
        info.height = qFromBigEndian<quint32>(b + siz + 12);
        info.components = qFromBigEndian<quint16>(b + siz + 40);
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
            info.height = qFromBigEndian<quint16>(b + at + 5);
            info.width = qFromBigEndian<quint16>(b + at + 7);
            info.components = b[at + 9];
            return info;
        }
        at += 2 + ((b[at + 2] << 8) | b[at + 3]);
    }
    return info;
}

// Compressed images through one run of ffmpeg, one after the other: one byte
// a sample, or two.
QByteArray runFfmpeg(const QString &ffmpeg, const QString &format, const QList<QByteArray> &images) {
    QProcess process;
    process.start(ffmpeg, {"-v", "error", "-f", format, "-i", "pipe:0", "-frames:v", QString::number(images.size()),
                           "-fps_mode", "passthrough", "-f", "rawvideo", "pipe:1"});
    if (!process.waitForStarted())
        return {};
    for (const QByteArray &image : images)
        process.write(image);
    process.closeWriteChannel();
    if (!process.waitForFinished(60000 + 2000 * int(images.size()))) {
        process.kill();
        process.waitForFinished();
        return {};
    }
    return process.readAllStandardOutput();
}

// How many images one run of ffmpeg decodes: starting it takes far longer
// than decoding an image, and yet a scan is shared between the processors.
constexpr int imagesPerRun = 32;

// Each image decoded, in order. Images that say the same of themselves go
// through ffmpeg together. When that doesn't give exactly one picture for
// each, as when one is damaged, each goes on its own, so that the damaged
// one is found and the others are never taken for it. The runs go to a pool
// of their own: files are read from one that waits for them here, and with
// all of its threads waiting, a run queued behind them would never start.
QList<QByteArray> decodeWithFfmpeg(QThreadPool *pool, const QString &ffmpeg, const QString &format,
                                   const QList<QByteArray> &images, qint64 pixels) {
    struct Run {
        qsizetype from, count;
    };
    QList<Run> runs;
    StreamInfo last;
    for (qsizetype i = 0; i < images.size(); ++i) {
        const StreamInfo info = streamInfo(images[i]);
        if (!runs.isEmpty() && runs.last().count < imagesPerRun && info == last)
            ++runs.last().count;
        else
            runs << Run{i, 1};
        last = info;
    }
    QList<QByteArray> out(images.size());
    QByteArray *const samples = out.data();
    QtConcurrent::blockingMap(pool, runs, [&](const Run &run) {
        const QByteArray together = runFfmpeg(ffmpeg, format, images.mid(run.from, run.count));
        const qint64 each = together.size() / run.count;
        if (run.count == 1 || (each * run.count == together.size() && (each == pixels || each == pixels * 2))) {
            for (qsizetype i = 0; i < run.count; ++i)
                samples[run.from + i] = together.mid(i * each, each);
            return;
        }
        for (qsizetype i = 0; i < run.count; ++i)
            samples[run.from + i] = runFfmpeg(ffmpeg, format, {images[run.from + i]});
    });
    return out;
}

// Where one frame of a file goes in the volume, and the rescale it takes.
struct Placement {
    int frame;
    qsizetype slice;
    double slope, intercept;
};

// The compressed images of one file, and for those ffmpeg reads, their
// samples once it has.
struct Compressed {
    QList<QByteArray> packed;
    QList<QByteArray> samples;
};

// Whether an image is one ffmpeg decodes: a lossless JPEG is decoded here,
// since ffmpeg gets the 16-bit ones wrong.
bool isForFfmpeg(const QByteArray &image, const QString &format) {
    return !format.isEmpty() && !(format == "jpeg_pipe" && streamInfo(image).losslessJpeg);
}

// Whether an uncompressed file is long enough for the pixels its header
// claims, worked out so that no claim overflows.
bool holdsItsPixels(const Slice &slice, qint64 fileSize) {
    const qint64 perFrame = qint64(slice.rows) * slice.columns * (slice.bits / 8);
    return slice.pixelLength != undefinedLength && slice.pixelOffset >= 0 && slice.pixelOffset <= fileSize && perFrame > 0
        && slice.frames <= (fileSize - slice.pixelOffset) / perFrame;
}

// Copies frames of one file into the volume, each to its own slice.
Problem readPixels(const Slice &slice, const QList<Placement> &placements, Volume *volume, const Compressed &compressed) {
    const Problem damaged{"truncated", QFileInfo(slice.path).fileName()};
    QFile file(slice.path);
    if (!file.open(QIODevice::ReadOnly))
        return damaged;
    const uchar *data = file.map(0, file.size());
    if (!data || slice.pixelOffset < 0)
        return damaged;
    const qint64 perFrame = qint64(slice.rows) * slice.columns;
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
        if (!holdsItsPixels(slice, file.size()))
            return damaged;
        from = data + slice.pixelOffset;
    } else {
        if (compressed.packed.isEmpty())
            return damaged;
        const QString format = ffmpegFormat(slice.transferSyntax);
        for (qsizetype f = 0; f < compressed.packed.size(); ++f) {
            const QByteArray &frame = compressed.packed[f];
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
            samples = format.isEmpty() ? unpackRle(frame, perFrame, width) : compressed.samples.value(f);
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
        if (decoded.size() != perFrame * width * compressed.packed.size() || compressed.packed.size() != slice.frames)
            return damaged;
        from = reinterpret_cast<const uchar *>(decoded.constData());
    }

    // Signed samples narrower than their container carry their sign in the
    // highest stored bit.
    const int shift = 32 - stored;
    for (const Placement &placement : placements) {
        if (placement.frame < 0 || placement.frame >= slice.frames)
            return damaged;
        const uchar *frame = from + qsizetype(placement.frame) * perFrame * width;
        float *to = volume->voxels.data() + placement.slice * perFrame;
        for (qint64 i = 0; i < perFrame; ++i) {
            const quint32 raw = (width == 1 ? frame[i] : qFromLittleEndian<quint16>(frame + i * 2)) >> stretched;
            const double v = isSigned ? double(qint32(raw << shift) >> shift) : double(raw) - offset;
            to[i] = float(v * placement.slope + placement.intercept);
        }
    }
    return {};
}

// A person's name as DICOM writes it is family^given^middle^prefix^suffix,
// perhaps followed by the same in other scripts after '='. The family name
// stays first, as written, since which name comes first differs by culture.
QString readableName(const QString &raw) {
    const QStringList parts = raw.section('=', 0, 0).split('^');
    auto part = [&](int i) { return parts.value(i).trimmed(); };
    const QString given = QStringList{part(1), part(2)}.join(' ').trimmed();
    QString name = part(0);
    if (!given.isEmpty())
        name = name.isEmpty() ? given : name + ", " + given;
    if (!part(3).isEmpty())
        name = part(3) + " " + name;
    if (!part(4).isEmpty())
        name += " " + part(4);
    return name.trimmed();
}

// DICOM writes dates as yyyyMMdd, older files as yyyy.MM.dd.
QString isoDate(const QByteArray &raw) {
    QByteArray digits = raw;
    digits.replace('.', "").replace('-', "");
    const QDate date = QDate::fromString(QString::fromLatin1(digits.left(8)), "yyyyMMdd");
    return date.isValid() ? date.toString(Qt::ISODate) : QString();
}

// DICOM writes times as HHmmss.ffffff, any part after the hour left off,
// older files with colons.
QString isoTime(const QByteArray &raw) {
    QByteArray digits = raw.split('.').constFirst();
    digits.replace(':', "");
    if (digits.size() < 2 || digits.size() > 6)
        return {};
    const QTime time = QTime::fromString(QString::fromLatin1(digits.leftJustified(6, '0')), "HHmmss");
    return time.isValid() ? time.toString("HH:mm:ss") : QString();
}

QString number(double value) {
    return QString::number(value, 'g', 10);
}

// Each of an element's numbers.
QList<double> decimals(const QByteArray &raw) {
    QList<double> values;
    for (const QByteArray &part : raw.split('\\')) {
        bool ok = false;
        const double value = part.trimmed().toDouble(&ok);
        if (ok && std::isfinite(value))
            values << value;
    }
    return values;
}

QString numbers(const QByteArray &raw) {
    QStringList written;
    for (double value : decimals(raw))
        written << number(value);
    return written.join(" / ");
}

// The details, in the order volume.h lists them.
// `echoes`, when the images give theirs, are the echo times of the volumes in
// their order, which stand for the file's own.
QList<Detail> details(const Slice &slice, const QStringList *echoes) {
    const QHash<quint32, QByteArray> &raw = slice.details;
    const QByteArray charset = raw.value(0x00080005);
    QList<Detail> out;
    auto add = [&](const char *key, const QString &value) {
        if (!value.isEmpty())
            out << Detail{key, value};
    };
    auto text = [&](quint32 tag) {
        QStringList values = decodeDicomText(raw.value(tag), charset).split('\\', Qt::SkipEmptyParts);
        for (QString &value : values)
            value = value.trimmed();
        return values.join(" / ");
    };

    add("patient-name", readableName(decodeDicomText(raw.value(0x00100010), charset)));
    add("patient-id", text(0x00100020));
    add("patient-sex", text(0x00100040));
    // An age is three digits and a unit; the leading zeros say nothing.
    QString age = text(0x00101010);
    while (age.size() > 2 && age.startsWith('0'))
        age.remove(0, 1);
    add("patient-age", age);
    add("patient-birth-date", isoDate(raw.value(0x00100030)));
    add("study-date", isoDate(raw.value(0x00080020)));
    add("study-time", isoTime(raw.value(0x00080030)));
    add("study-description", text(0x00081030));
    add("series-description", text(0x0008103E));
    add("protocol", text(0x00181030));
    add("modality", text(0x00080060));
    QString sequence = text(0x00180024);
    if (sequence.isEmpty()) {
        // Without a name, the kind of sequence (spin echo, gradient echo,
        // inversion recovery...) and its variants, as DICOM's codes.
        const QString kind = QString::fromLatin1(raw.value(0x00180020)).split('\\', Qt::SkipEmptyParts).join('/');
        QStringList variants = QString::fromLatin1(raw.value(0x00180021)).split('\\', Qt::SkipEmptyParts);
        variants.removeAll("NONE");
        sequence = (kind + " " + variants.join('/')).trimmed();
    }
    add("sequence", sequence);
    add("tr", numbers(raw.value(0x00180080)));
    QString te = echoes ? echoes->join(" / ") : numbers(raw.value(0x00180081));
    const QByteArray effective = raw.value(0x00189082);
    if (!echoes && te.isEmpty() && effective.size() == 8) {
        // A binary double, little-endian like everything this reader takes.
        const double value = qFromLittleEndian<double>(effective.constData());
        if (std::isfinite(value) && value > 0)
            te = number(value);
    }
    add("te", te);
    add("ti", numbers(raw.value(0x00180082)));
    add("flip-angle", numbers(raw.value(0x00181314)));
    add("echo-train", numbers(raw.value(0x00180091)));
    add("averages", numbers(raw.value(0x00180083)));
    add("pixel-bandwidth", numbers(raw.value(0x00180095)));
    add("slice-thickness", numbers(raw.value(0x00180050)));
    const QList<double> thickness = decimals(raw.value(0x00180050));
    const QList<double> between = decimals(raw.value(0x00180088));
    if (!thickness.isEmpty() && !between.isEmpty())
        add("slice-gap", number(between.first() - thickness.first()));
    // Some old scanners give the field in gauss rather than tesla.
    QStringList field;
    for (double tesla : decimals(raw.value(0x00180087)))
        field << number(tesla > 100 ? tesla / 10000 : tesla);
    add("field-strength", field.join(" / "));
    add("coil", text(0x00181250));
    add("contrast-agent", text(0x00180010));
    add("body-part", text(0x00180015));
    add("patient-position", text(0x00185100));
    add("manufacturer", text(0x00080070));
    add("model", text(0x00081090));
    add("institution", text(0x00080080));
    return out;
}

// The ranges of values an image asks to be shown with, each once. Names that
// only number them ("WINDOW1") say nothing, and are left out.
QList<ValueWindow> windowsOf(const Slice &slice) {
    const QStringList names = decodeDicomText(slice.windowNames, slice.details.value(0x00080005)).split('\\');
    QList<ValueWindow> out;
    for (int i = 0; i < std::min(slice.windowCenters.size(), slice.windowWidths.size()); ++i) {
        const double level = slice.windowCenters[i], width = slice.windowWidths[i];
        if (!std::isfinite(level) || !std::isfinite(width) || width <= 0)
            continue;
        if (std::any_of(out.begin(), out.end(), [&](const ValueWindow &w) { return w.level == level && w.width == width; }))
            continue;
        QString name = names.value(i).trimmed();
        const QString letters = name.toUpper().remove(' ');
        if (letters.startsWith("WINDOW") && std::all_of(letters.begin() + 6, letters.end(), [](QChar c) { return c.isDigit(); }))
            name.clear();
        out << ValueWindow{name, width, level};
    }
    return out;
}

// The volumes of a time series that was stopped before its last volume was
// whole: `runs` counts the images at each position, sorted by position and
// then time, and `most` is the most at any. Only when every position has
// `most` or one fewer, and the images missing are all of the last volume by
// what the images say (their temporal position or acquisition number), are
// the volumes before it kept in `complete`.
bool completeVolumes(const QList<Slice> &slices, const QList<int> &runs, int most, QList<Slice> *complete) {
    if (most < 2 || std::any_of(runs.begin(), runs.end(), [&](int run) { return run != most && run != most - 1; }))
        return false;
    // Which volume an image belongs to, by a number that differs between them.
    const bool byTemporal = std::all_of(slices.begin(), slices.end(), [](const Slice &s) { return s.hasTemporal; })
        && std::any_of(slices.begin(), slices.end(), [&](const Slice &s) { return s.temporal != slices.first().temporal; });
    const bool byAcquisition
        = std::any_of(slices.begin(), slices.end(), [&](const Slice &s) { return s.acquisition != slices.first().acquisition; });
    if (!byTemporal && !byAcquisition)
        return false;
    auto volumeOf = [&](const Slice &s) { return byTemporal ? qint64(s.temporal) : qint64(s.acquisition); };
    // Every position holds the same volumes before the last.
    QList<qint64> expected;
    complete->clear();
    int at = 0;
    for (int run : runs) {
        QList<qint64> found;
        for (int i = 0; i < most - 1; ++i)
            found << volumeOf(slices[at + i]);
        std::sort(found.begin(), found.end());
        if (expected.isEmpty())
            expected = found;
        if (found != expected)
            return false;
        for (int i = 0; i < most - 1; ++i)
            *complete << slices[at + i];
        at += run;
    }
    return true;
}

// The place of a slice along a normal, to a micrometre, which groups the
// images taken at one place.
qint64 placeOf(double along) {
    return qRound64(along * 1000);
}

void normalOf(const double *o, double *normal) {
    normal[0] = o[1] * o[5] - o[2] * o[4];
    normal[1] = o[2] * o[3] - o[0] * o[5];
    normal[2] = o[0] * o[4] - o[1] * o[3];
}

bool sameGap(double gap, double step) {
    return std::abs(gap - step) <= std::max(0.05 * std::abs(step), 0.01);
}

// Sorted places cut into runs that are each evenly spaced: by the most
// common gap first, and what that leaves on its own by its own gaps.
QList<QList<double>> evenRuns(const QList<double> &places) {
    if (places.size() <= 2)
        return {places};
    QList<double> gaps;
    for (int i = 0; i + 1 < places.size(); ++i)
        gaps << places[i + 1] - places[i];
    int best = 0, bestCount = 0;
    for (int i = 0; i < gaps.size(); ++i) {
        const int count = std::count_if(gaps.begin(), gaps.end(), [&](double gap) { return sameGap(gap, gaps[i]); });
        if (count > bestCount) {
            best = i;
            bestCount = count;
        }
    }
    QList<QList<double>> runs;
    if (bestCount == gaps.size() && std::all_of(gaps.begin(), gaps.end(), [&](double gap) {
            return sameGap(gap, gaps[best]);
        }))
        return {places};
    if (bestCount == 1) {
        for (double place : places)
            runs << QList<double>{place};
        return runs;
    }
    const double step = gaps[best];
    QList<double> loose;
    auto flush = [&] {
        if (!loose.isEmpty())
            runs << evenRuns(loose);
        loose.clear();
    };
    for (int i = 0; i < places.size();) {
        int j = i;
        while (j + 1 < places.size() && sameGap(places[j + 1] - places[j], step))
            ++j;
        if (j > i) {
            flush();
            runs << places.mid(i, j - i + 1);
        } else {
            loose << places[i];
        }
        i = j + 1;
    }
    flush();
    return runs;
}

// Cuts each series into parts that each fit one grid, and names them: an
// enhanced file's stacks and kinds of image (magnitude and phase, say);
// slices that lie different ways (a localizer's three planes, a spine's
// tilted slabs); and parallel slices that aren't evenly spaced (slabs apart,
// a slice missing), as evenly spaced runs. The first part, by the images'
// own numbers and ids, keeps the series' id and the others add "#2", "#3"...
// to it, so the ids are the same whichever file is opened.
void cutIntoParts(QList<Slice> &found) {
    QHash<QString, QList<int>> bySeries;
    for (int i = 0; i < found.size(); ++i)
        bySeries[found[i].series] << i;
    auto kindOf = [](const Slice &slice) { return slice.stack + '\x1f' + slice.type + '\x1f' + slice.component; };

    for (auto it = bySeries.cbegin(); it != bySeries.cend(); ++it) {
        const QList<int> &members = it.value();
        // The kinds, and the ways the slices lie.
        QList<QByteArray> kinds;
        QList<std::array<double, 6>> orientations;
        QHash<int, int> kindOf_, orientationOf;
        for (int i : members) {
            const Slice &slice = found[i];
            const QByteArray kind = kindOf(slice);
            if (!kinds.contains(kind))
                kinds << kind;
            kindOf_.insert(i, kinds.indexOf(kind));
            int orientation = -1;
            if (slice.hasOrientation) {
                for (int o = 0; o < orientations.size() && orientation < 0; ++o) {
                    bool same = true;
                    for (int c = 0; c < 6; ++c)
                        same = same && std::abs(orientations[o][c] - slice.orientation[c]) <= 1e-3;
                    if (same)
                        orientation = o;
                }
                if (orientation < 0) {
                    orientation = orientations.size();
                    std::array<double, 6> o;
                    std::copy_n(slice.orientation, 6, o.begin());
                    orientations << o;
                }
            }
            orientationOf.insert(i, orientation);
        }

        struct Part {
            int kind, orientation;
            QList<int> members;
        };
        QList<Part> parts;
        QMap<std::pair<int, int>, QList<int>> groups;
        for (int i : members)
            groups[{kindOf_.value(i), orientationOf.value(i)}] << i;
        for (auto g = groups.cbegin(); g != groups.cend(); ++g) {
            const QList<int> &group = g.value();
            const bool placed = g.key().second >= 0
                && std::all_of(group.begin(), group.end(), [&](int i) { return found[i].hasPosition; });
            if (!placed) {
                parts << Part{g.key().first, g.key().second, group};
                continue;
            }
            double normal[3];
            normalOf(orientations[g.key().second].data(), normal);
            QMap<qint64, double> places;
            for (int i : group) {
                const double *p = found[i].position;
                const double along = p[0] * normal[0] + p[1] * normal[1] + p[2] * normal[2];
                places.insert(placeOf(along), along);
            }
            const QList<QList<double>> runs = evenRuns(places.values());
            const qsizetype single = std::count_if(runs.begin(), runs.end(), [](const QList<double> &run) {
                return run.size() == 1;
            });
            if (runs.size() > 1 && single * 2 > runs.size()) {
                // No sensible stack: kept whole, and refused when opened.
                for (int i : group)
                    found[i].uneven = true;
                parts << Part{g.key().first, g.key().second, group};
                continue;
            }
            QHash<qint64, int> runOf;
            for (int r = 0; r < runs.size(); ++r) {
                for (double place : runs[r])
                    runOf.insert(placeOf(place), r);
            }
            QList<Part> cut(runs.size(), Part{g.key().first, g.key().second, {}});
            for (int i : group) {
                const double *p = found[i].position;
                cut[runOf.value(placeOf(p[0] * normal[0] + p[1] * normal[1] + p[2] * normal[2]))].members << i;
            }
            parts << cut;
        }
        if (parts.size() < 2)
            continue;

        // In the order of their first images by number, then id, then name:
        // what the files say, not the order they were read in.
        auto first = [&](const Part &part) {
            auto key = [&](int i) {
                const Slice &slice = found[i];
                return std::make_tuple(slice.instance, slice.sop, slice.frame, slice.path);
            };
            auto best = key(part.members.first());
            for (int i : part.members)
                best = std::min(best, key(i));
            return best;
        };
        std::stable_sort(parts.begin(), parts.end(), [&](const Part &x, const Part &y) { return first(x) < first(y); });

        // What tells the kinds apart: the stack, and the parts of the frame
        // type that differ, else the complex component.
        QList<QString> kindLabels(kinds.size());
        if (kinds.size() > 1) {
            QList<QList<QByteArray>> fields;
            for (const QByteArray &kind : kinds) {
                const QList<QByteArray> f = kind.split('\x1f');
                fields << (QList<QByteArray>{f[0]} + f[1].split('\\'));
            }
            for (int k = 0; k < kinds.size(); ++k) {
                QStringList label;
                for (int p = 0; p < fields[k].size(); ++p) {
                    if (std::any_of(fields.begin(), fields.end(), [&](const QList<QByteArray> &other) {
                            return other.value(p) != fields[k][p];
                        }))
                        label << QString::fromLatin1(fields[k][p]).trimmed();
                }
                label.removeAll(QString());
                if (label.isEmpty())
                    label << QString::fromLatin1(kinds[k].split('\x1f').value(2));
                kindLabels[k] = label.join(' ');
            }
        }
        // The plane each part lies nearest, when they lie several ways: 0
        // axial, 1 coronal, 2 sagittal.
        auto planeOf = [&](const Part &part) {
            if (orientations.size() < 2 || part.orientation < 0)
                return -1;
            double normal[3];
            normalOf(orientations[part.orientation].data(), normal);
            const int axis = std::abs(normal[0]) >= std::abs(normal[1]) && std::abs(normal[0]) >= std::abs(normal[2]) ? 0
                : std::abs(normal[1]) >= std::abs(normal[2])                                                       ? 1
                                                                                                                     : 2;
            return 2 - axis;
        };
        // Parts that kind and plane don't tell apart are numbered.
        QMap<std::pair<int, int>, int> sharing, numbered;
        for (const Part &part : parts)
            ++sharing[{part.kind, planeOf(part)}];
        for (int p = 0; p < parts.size(); ++p) {
            const Part &part = parts[p];
            const int plane = planeOf(part);
            const int number = sharing.value({part.kind, plane}) > 1 ? ++numbered[{part.kind, plane}] : 0;
            for (int i : part.members) {
                Slice &slice = found[i];
                if (p > 0)
                    slice.series += "#" + QString::number(p + 1);
                if (!kindLabels[part.kind].isEmpty())
                    slice.description = (slice.description + " (" + kindLabels[part.kind] + ")").trimmed();
                slice.plane = plane;
                slice.part = number;
            }
        }
    }
}

}

namespace scan {

LoadResult loadDicom(const QString &path, bool isFolder, const QString &seriesId) {
    QList<Slice> found;
    QString openedPath;

    if (isFolder) {
        // A folder exported from a scanner or a disc nests its series a few
        // levels down, so look through all of it, within reason.
        QDirIterator files(path, QDir::Files | QDir::Readable, QDirIterator::Subdirectories);
        for (int seen = 0; files.hasNext() && seen < 50000; ++seen) {
            // The measurements Omari keeps beside a series are not part of it.
            const QString file = files.next();
            if (!sidecar::isSidecar(file))
                readHeader(file, &found, true);
        }
        if (found.isEmpty())
            return failure("empty-folder", QFileInfo(path).fileName());
    } else {
        // By its full path, as the files beside it are found, or a path
        // given from the current folder reads the file twice.
        openedPath = QFileInfo(path).absoluteFilePath();
        QList<Slice> opened;
        if (!readHeader(openedPath, &opened, false))
            return failure("unknown", QFileInfo(path).fileName());
        for (const QFileInfo &info : QDir(QFileInfo(path).absolutePath()).entryInfoList(QDir::Files | QDir::Readable)) {
            if (info.absoluteFilePath() != openedPath && !sidecar::isSidecar(info.fileName()))
                readHeader(info.absoluteFilePath(), &found, true);
        }
        found = opened + found;
    }

    // In the order of their paths, so that which copy of an image is kept,
    // and everything after, doesn't hang on the order files were found in.
    // The opened file stays first, to stand for its series.
    std::stable_sort(found.begin(), found.end(), [&](const Slice &x, const Slice &y) {
        const bool xOpened = x.path == openedPath, yOpened = y.path == openedPath;
        return xOpened != yOpened ? xOpened : x.path < y.path;
    });
    // The same image twice (a copy under another name) is taken once.
    {
        QSet<QByteArray> seen;
        QList<Slice> kept;
        kept.reserve(found.size());
        for (const Slice &slice : found) {
            if (!slice.sop.isEmpty()) {
                const QByteArray id = slice.sop + '/' + QByteArray::number(slice.frame);
                if (seen.contains(id))
                    continue;
                seen.insert(id);
            }
            kept << slice;
        }
        found = kept;
    }
    cutIntoParts(found);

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
            info.plane = slice.plane;
            info.part = slice.part;
            result.series << info;
        }
        result.series[index.value(slice.series)].images += 1;
    }
    // By number, and the parts of a series in their order, whatever order
    // the files were found in.
    std::sort(result.series.begin(), result.series.end(), [](const SeriesInfo &a, const SeriesInfo &b) {
        auto key = [](const SeriesInfo &s) {
            const qsizetype hash = s.id.lastIndexOf('#');
            bool ok = false;
            const int part = hash >= 0 ? s.id.mid(hash + 1).toInt(&ok) : 0;
            return ok ? std::make_tuple(s.number, s.id.left(hash), part) : std::make_tuple(s.number, s.id, 0);
        };
        return key(a) < key(b);
    });

    // The series that was asked for; else the one the opened file belongs
    // to; else, for a folder, the one with the most images.
    QString wanted = seriesId;
    if (wanted.isNull() || !index.contains(wanted)) {
        wanted = isFolder ? std::max_element(result.series.begin(), result.series.end(),
                                             [](const SeriesInfo &a, const SeriesInfo &b) { return a.images < b.images; })
                                ->id
                          : found.constFirst().series;
    }
    result.seriesId = wanted;
    auto fail = [&](const QString &error, const QString &detail = {}) {
        result.error = error;
        result.detail = detail;
        return result;
    };

    // The opened file, first in the list, stands for its series.
    const Slice chosen = *std::find_if(found.begin(), found.end(), [&](const Slice &slice) { return slice.series == wanted; });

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
            && slice.bits == chosen.bits && slice.samples == 1 && slice.transferSyntax == chosen.transferSyntax
            && slice.pixelOffset >= 0)
            slices << slice;
    }

    QString firstPath = slices.isEmpty() ? chosen.path : slices.first().path;
    for (const Slice &slice : slices)
        firstPath = std::min(firstPath, slice.path);
    result.seriesFolder = QFileInfo(firstPath).absolutePath();

    // Slices are ordered by where they sit along the normal of the image
    // plane, which holds whatever order the files are named or numbered in.
    const double *o = chosen.orientation;
    const double normal[3] = {o[1] * o[5] - o[2] * o[4], o[2] * o[3] - o[0] * o[5], o[0] * o[4] - o[1] * o[3]};
    const bool placed = std::all_of(slices.begin(), slices.end(), [](const Slice &slice) {
        return slice.hasPosition && slice.hasOrientation;
    });
    // Slices that no evenly spaced stacks could be made of.
    if (chosen.uneven)
        return fail("unsupported", "unevenly spaced DICOM");
    for (Slice &slice : slices) {
        slice.along = placed ? slice.position[0] * normal[0] + slice.position[1] * normal[1]
                                   + slice.position[2] * normal[2]
                             : slice.instance;
    }
    // Within one position, images are in the order they were taken, and the
    // frames of a file in the order of its dimensions.
    std::stable_sort(slices.begin(), slices.end(), [](const Slice &a, const Slice &b) {
        if (a.acquisition != b.acquisition)
            return a.acquisition < b.acquisition;
        if (a.instance != b.instance)
            return a.instance < b.instance;
        if (a.dimensions != b.dimensions)
            return a.dimensions < b.dimensions;
        return a.frame < b.frame;
    });
    auto place = [](const Slice &slice) { return qRound64(slice.along * 1000); };
    std::stable_sort(slices.begin(), slices.end(), [&](const Slice &a, const Slice &b) { return place(a) < place(b); });

    // A time series or a diffusion set has several images at every position:
    // as many volumes as there are images at each. A different number at
    // some positions has no one grid, unless a run that was stopped short
    // left its last volume unfinished: then that volume is left out.
    int positions = slices.size();
    int volumes = 1;
    int leftOut = 0;
    if (placed && slices.size() > 1) {
        QList<int> runs;
        QList<double> places;
        for (int i = 0; i < slices.size(); ++i) {
            if (i > 0 && place(slices[i]) == place(slices[i - 1])) {
                ++runs.last();
            } else {
                runs << 1;
                places << slices[i].along;
            }
        }
        if (std::any_of(runs.begin(), runs.end(), [&](int run) { return run != runs.first(); })) {
            const int most = *std::max_element(runs.begin(), runs.end());
            QList<Slice> complete;
            if (!completeVolumes(slices, runs, most, &complete))
                return fail("unsupported", "uneven multi-volume DICOM");
            leftOut = slices.size() - complete.size();
            slices = complete;
            for (int &run : runs)
                run = most - 1;
        }
        volumes = runs.first();
        positions = runs.size();
        if (positions > 2) {
            const double step = (places.last() - places.first()) / (positions - 1);
            for (int i = 1; i < positions; ++i) {
                if (std::abs(places[i] - places[i - 1] - step) > std::max(0.05 * step, 0.01))
                    return fail("unsupported", "unevenly spaced DICOM");
            }
        }
    }

    Volume volume;
    volume.nx = chosen.columns;
    volume.ny = chosen.rows;
    volume.nz = positions;
    volume.nt = volumes;
    volume.sized[0] = chosen.columnSpacing > 0;
    volume.sized[1] = chosen.rowSpacing > 0;
    volume.sized[2] = chosen.between > 0 || chosen.thickness > 0;
    volume.sx = volume.sized[0] ? chosen.columnSpacing : 1;
    volume.sy = volume.sized[1] ? chosen.rowSpacing : 1;
    volume.sz = chosen.between > 0 ? chosen.between : chosen.thickness > 0 ? chosen.thickness : 1;
    if (placed && positions > 1) {
        const double span = std::abs(slices.last().along - slices.first().along) / (positions - 1);
        if (span > 1e-6) {
            volume.sz = span;
            volume.sized[2] = true;
        }
    }
    volume.description = chosen.description;
    volume.modality = chosen.modality;
    volume.inverted = chosen.inverted;
    // Each image may ask for a range of its own; the middle one speaks for
    // the scan, being the one that shows first.
    volume.windows = windowsOf(slices[positions / 2 * volumes]);
    // The echo times of the volumes, in their order, when the images say.
    // None is given as zero (a field map, say).
    const bool echoed = std::all_of(slices.begin(), slices.begin() + volumes, [](const Slice &s) { return s.hasEcho; });
    QStringList echoes;
    for (int t = 0; echoed && t < volumes; ++t) {
        const QString echo = number(slices[t].echo);
        if (slices[t].echo > 0 && !echoes.contains(echo))
            echoes << echo;
    }
    volume.details = details(chosen, echoed ? &echoes : nullptr);
    if (leftOut > 0)
        volume.details << Detail{"left-out", QString::number(leftOut)};
    // The first slice along the normal is where voxel (0, 0, 0) lies.
    const Slice &first = slices.first();
    volume.located = first.hasPosition && placed;
    if (volume.located)
        std::copy_n(first.position, 3, volume.origin);
    // Damaged headers can claim any size, so the files are asked whether
    // they hold it before anything is made for it.
    if (plainEncoding(chosen.transferSyntax)) {
        for (const Slice &slice : slices)
            if (!holdsItsPixels(slice, slice.fileSize))
                return fail("truncated", QFileInfo(slice.path).fileName());
    }
    if (!fitsInMemory(qint64(volume.nx) * volume.ny * slices.size()))
        return fail("too-large", QFileInfo(chosen.path).fileName());
    volume.voxels.resize(qsizetype(volume.nx) * volume.ny * volume.nz * volume.nt);

    // Each file fills its own slices, so they are read side by side.
    QList<int> files;
    QHash<QString, int> fileIndex;
    QList<QList<Placement>> placements;
    for (int i = 0; i < slices.size(); ++i) {
        // Sorted by position and then time; stored a volume at a time.
        const qsizetype z = volumes > 1 ? qsizetype(i % volumes) * positions + i / volumes : i;
        const Slice &slice = slices[i];
        if (!fileIndex.contains(slice.path)) {
            fileIndex.insert(slice.path, files.size());
            files << i;
            placements << QList<Placement>();
        }
        placements[fileIndex.value(slice.path)] << Placement{slice.frame, z, slice.slope, slice.intercept};
    }
    // Compressed files are read a group at a time, so that one run of ffmpeg
    // decodes the images of several. Only as many groups as there are
    // processors are held at once.
    const bool plain = plainEncoding(chosen.transferSyntax);
    const QString format = ffmpegFormat(chosen.transferSyntax);
    QList<std::pair<int, int>> groups;
    for (int f = 0; f < files.size(); ++f) {
        const int images = slices[files[f]].frames;
        if (!groups.isEmpty() && !plain && images == 1 && slices[files[f - 1]].frames == 1
            && groups.last().second - groups.last().first < imagesPerRun)
            ++groups.last().second;
        else
            groups << std::pair(f, f + 1);
    }
    QList<Problem> problems(files.size());
    Problem *const problem = problems.data();
    QThreadPool decoders;
    QtConcurrent::blockingMap(groups, [&](const std::pair<int, int> &group) {
        QList<Compressed> read(group.second - group.first);
        QList<QByteArray> images;
        QList<std::pair<int, int>> from;
        for (int f = group.first; f < group.second && !plain; ++f) {
            const Slice &slice = slices[files[f]];
            Compressed &one = read[f - group.first];
            QFile file(slice.path);
            const uchar *data = file.open(QIODevice::ReadOnly) ? file.map(0, file.size()) : nullptr;
            if (!data || slice.pixelLength != undefinedLength || slice.pixelOffset < 0
                || !frames(data, file.size(), slice, &one.packed)) {
                one.packed.clear();
                continue;
            }
            one.samples.resize(one.packed.size());
            for (int i = 0; i < one.packed.size(); ++i) {
                if (!isForFfmpeg(one.packed[i], format))
                    continue;
                images << one.packed[i];
                from << std::pair(f - group.first, i);
            }
        }
        const QList<QByteArray> samples = decodeWithFfmpeg(&decoders, ffmpeg, format, images, qint64(chosen.rows) * chosen.columns);
        for (int i = 0; i < samples.size(); ++i)
            read[from[i].first].samples[from[i].second] = samples[i];
        for (int f = group.first; f < group.second; ++f)
            problem[f] = readPixels(slices[files[f]], placements[f], &volume, read[f - group.first]);
    });
    for (const Problem &problem : problems) {
        if (!problem.error.isEmpty())
            return fail(problem.error, problem.detail);
    }
    // DICOM's patient axes already point left, posterior, superior.
    const double directions[3][3] = {
        {o[0], o[3], normal[0]}, {o[1], o[4], normal[1]}, {o[2], o[5], normal[2]}};
    result.volume = finish(std::move(volume), directions, chosen.hasOrientation && placed);
    return result;
}

}
