#include <utility>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QXmlStreamReader>
#include <QPainter>
#include <QtTest>

#include "backend.h"
#include "dicomtext.h"
#include "grow.h"
#include "picture.h"
#include "sidecar.h"
#include "filepicker.h"
#include "sliceitem.h"
#include "soliditem.h"
#include "render3d.h"
#include "volume.h"
#include "register.h"
#include <random>
#include <QtConcurrent>
#include <QElapsedTimer>
#include <numeric>
#include <QJsonArray>
#include <QProcess>
#include <QSignalSpy>
#include <QClipboard>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QtEndian>
#include <zlib.h>
#include "theme.h"
#include "translator.h"

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

QByteArray readFile(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

int lines(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
}

// The window's item with this objectName. What a Repeater, ListView or Loader
// makes isn't a QObject child of the window, so findChild never finds it; walk
// the items instead. Popups aren't items: find those with findChild.
QQuickItem *item(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = item(child, name))
            return found;
    }
    return nullptr;
}

// Waits until the panes have glided to where a change of layout, or of the
// large plane, puts them: where they rest is what most tests are about.
bool rested(QQuickWindow *window) {
    return QTest::qWaitFor([window] { return !window->property("gliding").toBool(); });
}

// Opens the list of shortcuts.
void openHelp(QQuickWindow *window) {
    QTest::keyClick(window, Qt::Key_F1);
}

// A hyprctl that answers with response.json beside it and counts its calls.
QString fakeHyprctl(const QString &directory) {
    const QString command = directory + "/hyprctl";
    write(command, "#!/bin/bash\necho >> '" + directory.toUtf8() + "/calls'\ncat '" + directory.toUtf8()
                       + "/response.json'\n");
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

// What a line of the window says, without what only keeps its items whole
// and apart: no-break spaces, and the marks of a right-to-left line.
QString plain(QString text) {
    return text.replace(QChar(0xa0), ' ').remove(QChar(0x200f)).remove(QChar(0x2068)).remove(QChar(0x2069));
}
QStringList plain(QStringList lines) {
    for (QString &text : lines)
        text = plain(text);
    return lines;
}

template <typename T> void put(QByteArray &bytes, qsizetype at, T value) {
    qToLittleEndian(value, bytes.data() + at);
}

void putFloat(QByteArray &bytes, qsizetype at, float value) {
    std::memcpy(bytes.data() + at, &value, 4);
}

// A 4 by 3 by 2 NIfTI-1 volume of 16-bit voxels, each holding its own index,
// with voxels of 1 by 2 by 3 mm. With `oriented`, its axes are NIfTI's own:
// right, anterior, superior.
QByteArray nifti(bool oriented) {
    QByteArray bytes(352 + 24 * 2, '\0');
    put<qint32>(bytes, 0, 348);
    const qint16 dim[4] = {3, 4, 3, 2};
    for (int i = 0; i < 4; ++i)
        put<qint16>(bytes, 40 + i * 2, dim[i]);
    put<qint16>(bytes, 70, 4);
    put<qint16>(bytes, 72, 16);
    const float pixdim[4] = {1, 1, 2, 3};
    for (int i = 0; i < 4; ++i)
        putFloat(bytes, 76 + i * 4, pixdim[i]);
    putFloat(bytes, 108, 352);
    std::memcpy(bytes.data() + 148, "T1 phantom", 10);
    if (oriented) {
        put<qint16>(bytes, 254, 1);
        putFloat(bytes, 280, 1);
        putFloat(bytes, 296 + 4, 2);
        putFloat(bytes, 312 + 8, 3);
    }
    std::memcpy(bytes.data() + 344, "n+1", 4);
    for (qint16 i = 0; i < 24; ++i)
        put<qint16>(bytes, 352 + i * 2, i);
    return bytes;
}

QByteArray gzip(const QByteArray &bytes) {
    z_stream stream;
    std::memset(&stream, 0, sizeof(stream));
    deflateInit2(&stream, Z_DEFAULT_COMPRESSION, Z_DEFLATED, 16 + MAX_WBITS, 8, Z_DEFAULT_STRATEGY);
    QByteArray out(deflateBound(&stream, bytes.size()), '\0');
    stream.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(bytes.constData()));
    stream.avail_in = bytes.size();
    stream.next_out = reinterpret_cast<Bytef *>(out.data());
    stream.avail_out = out.size();
    deflate(&stream, Z_FINISH);
    out.truncate(stream.total_out);
    deflateEnd(&stream);
    return out;
}

// One DICOM data element, explicit or implicit.
QByteArray element(quint16 group, quint16 number, const char *vr, QByteArray value, bool isExplicit = true) {
    if (value.size() % 2)
        value.append(qstrcmp(vr, "UI") == 0 ? '\0' : ' ');
    QByteArray bytes(8, '\0');
    put<quint16>(bytes, 0, group);
    put<quint16>(bytes, 2, number);
    if (!isExplicit) {
        put<quint32>(bytes, 4, value.size());
    } else if (qstrcmp(vr, "OW") == 0 || qstrcmp(vr, "OB") == 0 || qstrcmp(vr, "SQ") == 0) {
        bytes[4] = vr[0];
        bytes[5] = vr[1];
        bytes.append(4, '\0');
        put<quint32>(bytes, 8, value.size());
    } else {
        bytes[4] = vr[0];
        bytes[5] = vr[1];
        put<quint16>(bytes, 6, value.size());
    }
    return bytes + value;
}

QByteArray word(quint16 value) {
    QByteArray bytes(2, '\0');
    put<quint16>(bytes, 0, value);
    return bytes;
}

struct DicomOptions {
    QByteArray series = "1.2.3";
    QByteArray syntax = "1.2.840.10008.1.2.1";
    QByteArray position = "0\\0\\0";
    QByteArray orientation = "1\\0\\0\\0\\1\\0";
    int columns = 4;
    int rows = 3;
    // Every pixel of the slice stores this.
    quint16 value = 0;
    QByteArray description = "T2 phantom";
    // Left out of the file when empty.
    QByteArray spacing = "0.5\\0.75";
    QByteArray thickness = "4";
    QByteArray charset;
    QByteArray photometric = "MONOCHROME2";
    int seriesNumber = 1;
    int instance = 1;
    // The pixels as one compressed frame, in place of the flat slice.
    QByteArray packed;
    // More elements, as tag, value representation and value, written after
    // the image's own and before its pixels.
    struct Extra {
        quint16 group, number;
        const char *vr;
        QByteArray value;
    };
    QList<Extra> extra;
};

// A 16 by 16 slice whose pixels climb from `first`, as 16-bit samples.
QByteArray ramp(int first = 1000) {
    QByteArray bytes(16 * 16 * 2, '\0');
    for (int i = 0; i < 256; ++i)
        put<quint16>(bytes, i * 2, first + i * 7);
    return bytes;
}

// The ramp as ffmpeg encodes it with these arguments.
QByteArray encoded(const QStringList &codec, int first = 1000) {
    QProcess ffmpeg;
    ffmpeg.start("ffmpeg", QStringList{"-v", "error", "-f", "rawvideo", "-pix_fmt", "gray16le", "-s", "16x16", "-i", "pipe:0"}
                               + codec + QStringList{"-f", "image2pipe", "pipe:1"});
    if (!ffmpeg.waitForStarted())
        return {};
    ffmpeg.write(ramp(first));
    ffmpeg.closeWriteChannel();
    ffmpeg.waitForFinished();
    return ffmpeg.readAllStandardOutput();
}

// The ramp in DICOM's run-length encoding: the high bytes, which repeat, as
// runs, and the low bytes as they are.
QByteArray rle() {
    const QByteArray samples = ramp();
    QByteArray high, low;
    for (int i = 0; i < 256;) {
        int run = 1;
        while (i + run < 256 && run < 128 && samples[(i + run) * 2 + 1] == samples[i * 2 + 1])
            ++run;
        high += char(-(run - 1));
        high += samples[i * 2 + 1];
        i += run;
    }
    for (int i = 0; i < 256; i += 128) {
        low += char(127);
        for (int j = i; j < i + 128; ++j)
            low += samples[j * 2];
    }
    QByteArray bytes(64, '\0');
    put<quint32>(bytes, 0, 2);
    put<quint32>(bytes, 4, 64);
    put<quint32>(bytes, 8, 64 + high.size());
    return bytes + high + low;
}

// A DICOM image of one flat slice, 16 bits, with a rescale of 2x + 10.
QByteArray dicom(const DicomOptions &o) {
    const bool e = o.syntax != "1.2.840.10008.1.2";
    QByteArray bytes(128, '\0');
    bytes += "DICM";
    bytes += element(0x0002, 0x0010, "UI", o.syntax);
    if (!o.charset.isEmpty())
        bytes += element(0x0008, 0x0005, "CS", o.charset, e);
    bytes += element(0x0008, 0x0060, "CS", "MR", e);
    bytes += element(0x0008, 0x103E, "LO", o.description, e);
    // A sequence of undefined length, holding an item of undefined length:
    // the reader has to walk through it to reach what follows.
    QByteArray sequence(8, '\0');
    put<quint16>(sequence, 0, 0x0008);
    put<quint16>(sequence, 2, 0x1140);
    if (e) {
        sequence[4] = 'S';
        sequence[5] = 'Q';
        sequence.append(4, '\0');
    }
    put<quint32>(sequence, sequence.size() - 4, 0xFFFFFFFF);
    sequence += QByteArray::fromHex("feff00e0ffffffff");
    sequence += element(0x0008, 0x1150, "UI", "1.2.840.10008.5.1.4.1.1.4", e);
    sequence += QByteArray::fromHex("feff0de000000000");
    sequence += QByteArray::fromHex("feffdde000000000");
    bytes += sequence;
    if (!o.thickness.isEmpty())
        bytes += element(0x0018, 0x0050, "DS", o.thickness, e);
    bytes += element(0x0020, 0x000E, "UI", o.series, e);
    bytes += element(0x0020, 0x0011, "IS", QByteArray::number(o.seriesNumber), e);
    bytes += element(0x0020, 0x0013, "IS", QByteArray::number(o.instance), e);
    bytes += element(0x0020, 0x0032, "DS", o.position, e);
    bytes += element(0x0020, 0x0037, "DS", o.orientation, e);
    bytes += element(0x0028, 0x0002, "US", word(1), e);
    bytes += element(0x0028, 0x0004, "CS", o.photometric, e);
    bytes += element(0x0028, 0x0010, "US", word(o.rows), e);
    bytes += element(0x0028, 0x0011, "US", word(o.columns), e);
    if (!o.spacing.isEmpty())
        bytes += element(0x0028, 0x0030, "DS", o.spacing, e);
    bytes += element(0x0028, 0x0100, "US", word(16), e);
    bytes += element(0x0028, 0x0103, "US", word(0), e);
    bytes += element(0x0028, 0x1052, "DS", "10", e);
    bytes += element(0x0028, 0x1053, "DS", "2", e);
    for (const DicomOptions::Extra &extra : o.extra)
        bytes += element(extra.group, extra.number, extra.vr, extra.value, e);
    QByteArray pixels;
    for (int i = 0; i < o.rows * o.columns; ++i)
        pixels += word(o.value);
    if (o.packed.isEmpty())
        return bytes + element(0x7FE0, 0x0010, "OW", pixels, e);
    // Compressed pixels: an empty offset table, the frame, and the end.
    QByteArray frame = o.packed;
    if (frame.size() % 2)
        frame.append('\0');
    QByteArray item = QByteArray::fromHex("feff00e000000000");
    put<quint32>(item, 4, frame.size());
    return bytes + QByteArray::fromHex("e07f10004f420000ffffffff") + QByteArray::fromHex("feff00e000000000") + item
        + frame + QByteArray::fromHex("feffdde000000000");
}

// One item of a sequence, of defined length.
QByteArray item(const QByteArray &content) {
    QByteArray bytes = QByteArray::fromHex("feff00e000000000");
    put<quint32>(bytes, 4, content.size());
    return bytes + content;
}

QByteArray doubleValue(double value) {
    QByteArray bytes(8, '\0');
    qToLittleEndian(value, bytes.data());
    return bytes;
}

QByteArray longs(const QList<quint32> &values) {
    QByteArray bytes(values.size() * 4, '\0');
    for (int i = 0; i < values.size(); ++i)
        put<quint32>(bytes, i * 4, values[i]);
    return bytes;
}

// An enhanced multi-frame DICOM file: what each frame is, in its per-frame
// functional groups, and what they share in the shared ones.
struct EnhancedFrame {
    QByteArray position;
    // Empty to take the shared orientation.
    QByteArray orientation;
    double slope = 1, intercept = 0;
    QList<quint32> dimensions;
    QByteArray stack = "1";
    QByteArray type = "ORIGINAL\\PRIMARY\\M\\NONE";
    // Negative for none.
    double echo = -1;
    // Pixel i of the frame stores value + i.
    quint16 value = 0;
};

struct EnhancedOptions {
    QByteArray syntax = "1.2.840.10008.1.2.1";
    QByteArray series = "1.2.3";
    QByteArray description = "T2 phantom";
    int instance = 1;
    QByteArray orientation = "1\\0\\0\\0\\1\\0";
    int columns = 4, rows = 3;
    QList<EnhancedFrame> frames;
    // A vendor's private copy of the frame's position inside its per-frame
    // groups, which a reader must not take for the real one.
    bool decoy = true;
};

QByteArray enhanced(const EnhancedOptions &o) {
    const bool e = o.syntax != "1.2.840.10008.1.2";
    auto el = [&](quint16 group, quint16 number, const char *vr, const QByteArray &value) {
        return element(group, number, vr, value, e);
    };
    QByteArray bytes(128, '\0');
    bytes += "DICM";
    bytes += element(0x0002, 0x0010, "UI", o.syntax);
    bytes += el(0x0008, 0x0016, "UI", "1.2.840.10008.5.1.4.1.1.4.1");
    bytes += el(0x0008, 0x0060, "CS", "MR");
    bytes += el(0x0008, 0x103E, "LO", o.description);
    bytes += el(0x0020, 0x000E, "UI", o.series);
    bytes += el(0x0020, 0x0011, "IS", "1");
    bytes += el(0x0020, 0x0013, "IS", QByteArray::number(o.instance));
    bytes += el(0x0028, 0x0002, "US", word(1));
    bytes += el(0x0028, 0x0004, "CS", "MONOCHROME2");
    bytes += el(0x0028, 0x0008, "IS", QByteArray::number(o.frames.size()));
    bytes += el(0x0028, 0x0010, "US", word(o.rows));
    bytes += el(0x0028, 0x0011, "US", word(o.columns));
    bytes += el(0x0028, 0x0100, "US", word(16));
    bytes += el(0x0028, 0x0103, "US", word(0));
    const QByteArray shared = el(0x0018, 0x9112, "SQ", item(el(0x0018, 0x0080, "DS", "600") + el(0x0018, 0x1314, "DS", "90")))
        + el(0x0020, 0x9116, "SQ", item(el(0x0020, 0x0037, "DS", o.orientation)))
        + el(0x0028, 0x9110, "SQ", item(el(0x0018, 0x0050, "DS", "4") + el(0x0028, 0x0030, "DS", "0.5\\0.75")));
    bytes += el(0x5200, 0x9229, "SQ", item(shared));
    QByteArray perFrame;
    for (const EnhancedFrame &f : o.frames) {
        QByteArray groups;
        if (f.echo >= 0)
            groups += el(0x0018, 0x9114, "SQ", item(el(0x0018, 0x9082, "FD", doubleValue(f.echo))));
        groups += el(0x0018, 0x9226, "SQ", item(el(0x0008, 0x9007, "CS", f.type)));
        groups += el(0x0020, 0x9111, "SQ", item(el(0x0020, 0x9056, "SH", f.stack) + el(0x0020, 0x9157, "UL", longs(f.dimensions))));
        groups += el(0x0020, 0x9113, "SQ", item(el(0x0020, 0x0032, "DS", f.position)));
        if (!f.orientation.isEmpty())
            groups += el(0x0020, 0x9116, "SQ", item(el(0x0020, 0x0037, "DS", f.orientation)));
        groups += el(0x0028, 0x9145, "SQ", item(el(0x0028, 0x1052, "DS", QByteArray::number(f.intercept))
                                                + el(0x0028, 0x1053, "DS", QByteArray::number(f.slope))));
        if (o.decoy)
            groups += el(0x2005, 0x140F, "SQ", item(el(0x0020, 0x0032, "DS", "99\\99\\99") + el(0x0028, 0x1053, "DS", "7")));
        perFrame += item(groups);
    }
    bytes += el(0x5200, 0x9230, "SQ", perFrame);
    QByteArray pixels;
    for (const EnhancedFrame &f : o.frames) {
        for (int i = 0; i < o.rows * o.columns; ++i)
            pixels += word(quint16(f.value + i));
    }
    return bytes + el(0x7FE0, 0x0010, "OW", pixels);
}

// The ramp as a lossless JPEG (process 14, predicting from the left), 16 bits
// a sample: every difference is written with a 5-bit code for its size.
QByteArray losslessJpeg() {
    const QByteArray samples = ramp();
    QByteArray bytes = QByteArray::fromHex("ffd8"
                                           "ffc3000b100010001001001100"
                                           "ffc4002400" "0000000011" "0000000000000000000000"
                                           "000102030405060708090a0b0c0d0e0f10"
                                           "ffda0008010000010000");
    quint32 pending = 0;
    int held = 0;
    auto emitBits = [&](quint32 value, int count) {
        for (int i = count - 1; i >= 0; --i) {
            pending = (pending << 1) | ((value >> i) & 1);
            if (++held == 8) {
                bytes += char(pending);
                if (pending == 0xff)
                    bytes += '\0';
                pending = 0;
                held = 0;
            }
        }
    };
    for (int row = 0; row < 16; ++row) {
        for (int column = 0; column < 16; ++column) {
            const int i = row * 16 + column;
            auto at = [&](int index) { return int(qFromLittleEndian<quint16>(samples.constData() + index * 2)); };
            // The first sample starts from the middle of the range, the first
            // of a later row from the one above, the rest from the left.
            const int predicted = i == 0 ? 32768 : column == 0 ? at(i - 16) : at(i - 1);
            const int difference = qint16(at(i) - predicted);
            int size = 0;
            while ((1 << size) <= std::abs(difference))
                ++size;
            emitBits(size, 5);
            if (size > 0)
                emitBits(difference < 0 ? difference + (1 << size) - 1 : difference, size);
        }
    }
    if (held > 0)
        emitBits(0, 8 - held);
    return bytes + QByteArray::fromHex("ffd9");
}

// Gives the NIfTI header an sform: rows[r] is (x, y, z, offset) of NIfTI's
// right, anterior, superior axis r.
void putSform(QByteArray &bytes, const float rows[3][4]) {
    put<qint16>(bytes, 254, 1);
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 4; ++c)
            putFloat(bytes, 280 + r * 16 + c * 4, rows[r][c]);
}

// Gives the NIfTI header a qform that doesn't turn, with this offset in
// millimeters (right, anterior, superior) and qfac, the sign of the third axis.
void putQform(QByteArray &bytes, float x, float y, float z, float qfac = 1) {
    put<qint16>(bytes, 252, 1);
    putFloat(bytes, 76, qfac);
    putFloat(bytes, 268, x);
    putFloat(bytes, 272, y);
    putFloat(bytes, 276, z);
}

// A volume already on the patient's axes, nx by ny by nz voxels of sx by sy
// by sz mm, where each voxel holds x + 10y + 100z, and 1000 more in each
// later volume.
Volume grid(int nx, int ny, int nz, double sx, double sy, double sz, int nt = 1) {
    Volume v;
    v.nx = nx, v.ny = ny, v.nz = nz, v.nt = nt;
    v.sx = sx, v.sy = sy, v.sz = sz;
    v.oriented = true;
    for (int t = 0; t < nt; ++t)
        for (int z = 0; z < nz; ++z)
            for (int y = 0; y < ny; ++y)
                for (int x = 0; x < nx; ++x)
                    v.voxels << float(x + 10 * y + 100 * z + 1000 * t);
    scan::measureRange(v);
    return v;
}

// A time series of 4 by 3 by 2 voxels in `nt` volumes: each voxel holds its
// own index, and 30 more in each later volume, but for the first voxel,
// which holds 7 in all of them.
Volume timeSeries(int nt) {
    Volume v = grid(4, 3, 2, 1, 1, 1, nt);
    for (int t = 0; t < nt; ++t)
        for (int i = 0; i < 24; ++i)
            v.voxels[t * 24 + i] = i == 0 ? 7 : i + 30 * t;
    scan::measureRange(v);
    return v;
}

// Air, with a block of something in it: each axis' first and last voxel of
// the block.
Volume airAround(int nx, int ny, int nz, std::array<int, 2> x, std::array<int, 2> y, std::array<int, 2> z) {
    Volume v;
    v.nx = nx, v.ny = ny, v.nz = nz, v.nt = 1;
    v.sx = v.sy = v.sz = 1;
    v.oriented = true;
    v.voxels.fill(0, qsizetype(nx) * ny * nz);
    for (int k = z[0]; k <= z[1]; ++k)
        for (int j = y[0]; j <= y[1]; ++j)
            for (int i = x[0]; i <= x[1]; ++i)
                v.voxels[(qsizetype(k) * ny + j) * nx + i] = 100;
    scan::measureRange(v);
    return v;
}

// The volume as a NIfTI-1 file of 32-bit floats that says nothing of how it
// lies, so that it opens with its axes and values as they are.
QByteArray niftiOf(const Volume &v) {
    QByteArray bytes(352, '\0');
    put<qint32>(bytes, 0, 348);
    const qint16 dim[5] = {qint16(v.nt > 1 ? 4 : 3), qint16(v.nx), qint16(v.ny), qint16(v.nz), qint16(v.nt)};
    for (int i = 0; i < 5; ++i)
        put<qint16>(bytes, 40 + i * 2, dim[i]);
    put<qint16>(bytes, 70, 16);
    put<qint16>(bytes, 72, 32);
    const float pixdim[4] = {1, float(v.sx), float(v.sy), float(v.sz)};
    for (int i = 0; i < 4; ++i)
        putFloat(bytes, 76 + i * 4, pixdim[i]);
    putFloat(bytes, 108, 352);
    std::memcpy(bytes.data() + 344, "n+1", 4);
    for (float value : v.voxels) {
        bytes.append(4, '\0');
        putFloat(bytes, bytes.size() - 4, value);
    }
    return bytes;
}

QMap<QString, QString> detailMap(const Volume &v) {
    QMap<QString, QString> map;
    for (const Detail &detail : v.details)
        map.insert(detail.key, detail.value);
    return map;
}

QStringList detailKeys(const Volume &v) {
    QStringList keys;
    for (const Detail &detail : v.details)
        keys << detail.key;
    return keys;
}

// Runs the built omari without a display, as an agent's shell would, and
// returns its exit code.
int runOmari(const QStringList &arguments, QByteArray *out, QByteArray *errors = nullptr, const QString &home = {}) {
    QProcessEnvironment bare = QProcessEnvironment::systemEnvironment();
    if (!home.isEmpty())
        bare.insert("HOME", home);
    for (const char *name : {"DISPLAY", "WAYLAND_DISPLAY", "QT_QPA_PLATFORM"})
        bare.remove(name);
    QProcess process;
    process.setProcessEnvironment(bare);
    process.start(QCoreApplication::applicationDirPath() + "/omari", arguments);
    if (!process.waitForFinished(30000))
        return -1;
    *out = process.readAllStandardOutput();
    if (errors)
        *errors = process.readAllStandardError();
    return process.exitStatus() == QProcess::NormalExit ? process.exitCode() : -1;
}

// A head to fit scans by, at a point in millimeters (left, posterior,
// superior) from its centre: scalp, skull, gray and white matter,
// ventricles, and two lesions placed off the middle, so that no turn or
// shift of it looks like another. Its edges are soft over about a
// millimeter, as a scan's partial volumes make them. `contrast` 0 is
// T1-like; 1 is T2-like, with fluid bright and white matter dark, so that
// no one mapping of values takes one to the other.
double head(double x, double y, double z, int contrast) {
    // Inside an ellipsoid, from 0 outside to 1 inside, over `edge` mm.
    auto inside = [](double x, double y, double z, double cx, double cy, double cz, double rx, double ry, double rz) {
        const double dx = (x - cx) / rx, dy = (y - cy) / ry, dz = (z - cz) / rz;
        const double d = (std::sqrt(dx * dx + dy * dy + dz * dz) - 1) * std::min({rx, ry, rz});
        return std::clamp(0.5 - d, 0.0, 1.0);
    };
    //                        scalp skull csf  gray white lesion cyst
    const double t1[7] = {0.8, 0.1, 0.2, 0.5, 0.75, 0.95, 0.35};
    const double t2[7] = {0.5, 0.05, 1.0, 0.6, 0.35, 0.3, 0.85};
    const double *tissue = contrast == 1 ? t2 : t1;
    double v = 0;
    auto paint = [&](double weight, int t) { v += (tissue[t] - v) * weight; };
    paint(inside(x, y, z, 0, 0, 0, 66, 82, 70), 0);
    paint(inside(x, y, z, 0, 0, 0, 61, 77, 65), 1);
    paint(inside(x, y, z, 0, 0, 2, 56, 72, 60), 2);
    paint(inside(x, y, z, 0, 0, 2, 53, 69, 57), 3);
    paint(inside(x, y, z, 2, 4, 6, 40, 54, 42), 4);
    paint(inside(x, y, z, -9, -6, 10, 6, 20, 9), 2);
    paint(inside(x, y, z, 8, -2, 8, 5, 24, 8), 2);
    paint(inside(x, y, z, 24, -22, 18, 11, 11, 11), 5);
    paint(inside(x, y, z, -30, 32, -24, 8, 6, 9), 6);
    paint(inside(x, y, z, 0, -70, -30, 14, 10, 12), 6);
    return v;
}

// Turns of `degrees` about x, then y, then z.
void turnBy(const double degrees[3], double out[3][3]) {
    double r[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    for (int axis = 0; axis < 3; ++axis) {
        const double a = degrees[axis] * M_PI / 180, c = std::cos(a), s = std::sin(a);
        double turn[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
        const int i = (axis + 1) % 3, j = (axis + 2) % 3;
        turn[i][i] = c, turn[i][j] = -s, turn[j][i] = s, turn[j][j] = c;
        double next[3][3] = {};
        for (int row = 0; row < 3; ++row)
            for (int col = 0; col < 3; ++col)
                for (int k = 0; k < 3; ++k)
                    next[row][col] += turn[row][k] * r[k][col];
        std::copy_n(&next[0][0], 9, &r[0][0]);
    }
    std::copy_n(&r[0][0], 9, &out[0][0]);
}

// Where a rigid movement takes a point.
std::array<double, 3> movedBy(const Rigid &m, const std::array<double, 3> &p) {
    std::array<double, 3> q;
    for (int b = 0; b < 3; ++b) {
        q[b] = m.centre[b] + m.shift[b];
        for (int c = 0; c < 3; ++c)
            q[b] += m.rotation[b][c] * (p[c] - m.centre[c]);
    }
    return q;
}

// A scan of head(), nx by ny by nz voxels of sx by sy by sz mm, its axes
// running along `axes` (the patient's own when null), its centre at `centre`
// in the patient, with the head moved by `moved` (a point of the head at p
// lies at movedBy(moved, p)), and Gaussian noise of `noise` added, the same
// every run for a `seed`.
Volume headScan(int nx, int ny, int nz, double sx, double sy, double sz, const double (*axes)[3],
                std::array<double, 3> centre, const Rigid &moved, int contrast = 0, double noise = 0,
                quint32 seed = 1) {
    Volume v;
    v.nx = nx, v.ny = ny, v.nz = nz;
    v.sx = sx, v.sy = sy, v.sz = sz;
    v.oriented = v.located = true;
    if (axes)
        std::copy_n(&axes[0][0], 9, &v.axes[0][0]);
    const double spacing[3] = {sx, sy, sz};
    const int size[3] = {nx, ny, nz};
    for (int b = 0; b < 3; ++b) {
        v.origin[b] = centre[b];
        for (int a = 0; a < 3; ++a)
            v.origin[b] -= v.axes[a][b] * spacing[a] * (size[a] - 1) / 2.0;
    }
    // Back from where the movement puts a point to where it was in the head.
    double back[3][3];
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            back[r][c] = moved.rotation[c][r];
    // Each slice on its own, side by side; the noise of a voxel comes from
    // its place and the seed, so it is the same however they ran.
    v.voxels.resize(qsizetype(nx) * ny * nz);
    QList<int> slices(nz);
    std::iota(slices.begin(), slices.end(), 0);
    QtConcurrent::blockingMap(slices, [&](int z) {
        float *to = v.voxels.data() + qsizetype(z) * ny * nx;
        std::mt19937 random(seed * 7919u + quint32(z));
        std::normal_distribution<double> gauss(0, noise > 0 ? noise : 1);
        for (int y = 0; y < ny; ++y)
            for (int x = 0; x < nx; ++x) {
                const auto q = scan::toPatient(v, x, y, z);
                double p[3];
                for (int r = 0; r < 3; ++r) {
                    p[r] = moved.centre[r];
                    for (int c = 0; c < 3; ++c)
                        p[r] += back[r][c] * (q[c] - moved.centre[c] - moved.shift[c]);
                }
                *to++ = float(head(p[0], p[1], p[2], contrast) + (noise > 0 ? gauss(random) : 0));
            }
    });
    scan::measureRange(v);
    return v;
}

// The farthest, in millimeters, that two movements put any of a set of
// points inside the head apart: how wrong a fit is where it matters.
double worstError(const Rigid &found, const Rigid &truth) {
    double worst = 0;
    for (double x = -48; x <= 48; x += 12)
        for (double y = -60; y <= 60; y += 12)
            for (double z = -48; z <= 54; z += 12) {
                if ((x / 52) * (x / 52) + (y / 66) * (y / 66) + ((z - 2) / 56) * ((z - 2) / 56) > 1)
                    continue;
                const auto a = movedBy(found, {x, y, z}), b = movedBy(truth, {x, y, z});
                worst = std::max(worst, std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]));
            }
    return worst;
}

// A movement of `degrees` about the centre of a scan centred at the origin,
// and a shift of `mm`.
Rigid movement(std::array<double, 3> degrees, std::array<double, 3> mm) {
    Rigid m;
    turnBy(degrees.data(), m.rotation);
    std::copy_n(mm.data(), 3, m.shift);
    return m;
}

// The volume as a NIfTI-1 file of 32-bit floats whose sform places it where
// it lies in the patient, its axes as they truly run.
QByteArray placedNiftiOf(const Volume &v) {
    QByteArray bytes = niftiOf(v);
    const double spacing[3] = {v.sx, v.sy, v.sz};
    // NIfTI's axes point right and anterior where the volume's point left
    // and posterior.
    const double sign[3] = {-1, -1, 1};
    float rows[3][4];
    for (int r = 0; r < 3; ++r) {
        for (int a = 0; a < 3; ++a)
            rows[r][a] = float(sign[r] * v.axes[a][r] * spacing[a]);
        rows[r][3] = float(sign[r] * v.origin[r]);
    }
    putSform(bytes, rows);
    return bytes;
}

// Stands in for the portal: counts how often the dialog was asked for.
class FakePicker : public FilePicker {
public:
    void openScan() override { ++asked; }
    void openSecondScan() override { ++askedSecond; }
    void saveImage(const QUrl &url) override { offered = url; }
    int asked = 0;
    int askedSecond = 0;
    // The name and folder the last save dialog would have opened on.
    QUrl offered;
};

QJsonObject readCatalog(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

// The placeholders in a text, sorted: %1 to %99, and the count (%n, %Ln).
QStringList placeholders(const QString &text) {
    static const QRegularExpression placeholder("%L?(?:[1-9][0-9]?|n)");
    QStringList found;
    for (auto it = placeholder.globalMatch(text); it.hasNext();)
        found << it.next().captured();
    found.sort();
    return found;
}

// Every text the sources hand to qsTr() or tr(), and whether a call passes it
// a count. It walks the code a token at a time, so a string never hides a
// comment or the other way round, C++'s adjacent literals join, and QML's
// single quotes count. A text that isn't a literal can't be in a catalog.
QMap<QString, bool> translatables(const QString &folder, QStringList *problems) {
    QMap<QString, bool> found;
    for (const QFileInfo &info : QDir(folder).entryInfoList({"*.qml", "*.js", "*.cpp", "*.h"}, QDir::Files)) {
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QString code = QString::fromUtf8(file.readAll());
        qsizetype i = 0;
        auto literal = [&](QString *text) {
            const QChar quote = code[i++];
            for (; i < code.size() && code[i] != quote; ++i) {
                if (code[i] == '\\' && i + 1 < code.size()) {
                    const QChar escaped = code[++i];
                    const int digits = escaped == 'u' ? 4 : escaped == 'x' ? 2 : 0;
                    bool hex = false;
                    const ushort unit = code.mid(i + 1, digits).toUShort(&hex, 16);
                    if (digits && hex) {
                        *text += QChar(unit);
                        i += digits;
                    } else {
                        *text += escaped == 'n' ? QChar('\n') : escaped == 't' ? QChar('\t') : escaped;
                    }
                } else {
                    *text += code[i];
                }
            }
            ++i;
        };
        auto skipSpace = [&] {
            while (i < code.size() && code[i].isSpace())
                ++i;
        };
        while (i < code.size()) {
            const QChar c = code[i];
            if (code.mid(i, 2) == "//") {
                i = code.indexOf('\n', i);
                if (i < 0)
                    break;
            } else if (code.mid(i, 2) == "/*") {
                i = code.indexOf("*/", i + 2);
                if (i < 0)
                    break;
                i += 2;
            } else if (c == '"' || c == '\'') {
                QString skipped;
                literal(&skipped);
            } else if (c.isLetter() || c == '_') {
                const qsizetype start = i;
                while (i < code.size() && (code[i].isLetterOrNumber() || code[i] == '_'))
                    ++i;
                const QString word = code.mid(start, i - start);
                skipSpace();
                if ((word != "qsTr" && word != "tr") || i >= code.size() || code[i] != '(')
                    continue;
                ++i;
                skipSpace();
                if (i >= code.size() || (code[i] != '"' && code[i] != '\'')) {
                    *problems << info.fileName() + ": not a literal: " + code.mid(start, 40);
                    continue;
                }
                QString text;
                do {
                    literal(&text);
                    skipSpace();
                } while (i < code.size() && code[i] == '"');
                // The arguments after the text, to the call's closing parenthesis.
                int depth = 0, commas = 0;
                while (i < code.size()) {
                    const QChar d = code[i];
                    if (d == '"' || d == '\'') {
                        QString skipped;
                        literal(&skipped);
                        continue;
                    }
                    if (d == '(' || d == '[' || d == '{')
                        ++depth;
                    else if ((d == ')' || d == ']' || d == '}') && depth-- == 0)
                        break;
                    else if (d == ',' && depth == 0)
                        ++commas;
                    ++i;
                }
                found[text] = found.value(text) || commas >= 2;
            } else {
                ++i;
            }
        }
    }
    return found;
}

// The 4 by 3 by 2 phantom of nifti(), each voxel holding its own index, its
// axes running left, posterior and superior, with voxels of sx by sy by sz
// mm and voxel (0, 0, 0) at `at` (left, posterior, superior), named `name`.
QByteArray placedNifti(float sx, float sy, float sz, std::array<float, 3> at, const QByteArray &name) {
    QByteArray bytes = nifti(false);
    for (int i = 0; i < 3; ++i)
        putFloat(bytes, 80 + i * 4, std::array<float, 3>{sx, sy, sz}[i]);
    std::memset(bytes.data() + 148, 0, 80);
    std::memcpy(bytes.data() + 148, name.constData(), std::min<qsizetype>(name.size(), 79));
    // NIfTI's sform points right and anterior, so those two change sign.
    const float rows[3][4] = {{-sx, 0, 0, -at[0]}, {0, -sy, 0, -at[1]}, {0, 0, sz, at[2]}};
    putSform(bytes, rows);
    return bytes;
}

// A made-up head: an n by n by depth grid of 1 mm voxels, bright inside an
// ellipsoid with a darker core, its axes running left, posterior and
// superior from `at`, named `name`.
QByteArray headNifti(int n, int depth, std::array<float, 3> at, const QByteArray &name) {
    Volume v;
    v.nx = n, v.ny = n, v.nz = depth, v.nt = 1;
    v.sx = v.sy = v.sz = 1;
    for (int z = 0; z < depth; ++z)
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x) {
                const double dx = (x - n / 2.0) / (n * 0.4), dy = (y - n / 2.0) / (n * 0.45), dz = (z - depth / 2.0) / (depth * 0.45);
                const double r = std::sqrt(dx * dx + dy * dy + dz * dz);
                v.voxels << float(r > 1 ? 0 : r > 0.85 ? 300 : r > 0.5 ? 180 + (x * 7 + y * 3) % 40 : 90);
            }
    QByteArray bytes = niftiOf(v);
    std::memcpy(bytes.data() + 148, name.constData(), std::min<qsizetype>(name.size(), 79));
    const float rows[3][4] = {{-1, 0, 0, -at[0]}, {0, -1, 0, -at[1]}, {0, 0, 1, at[2]}};
    putSform(bytes, rows);
    return bytes;
}

// The colour the overlay gives a value `t` of the way up its window.
// Something round in a scan: where it is and how far it reaches, in
// millimeters, and the value it holds.
struct Ball {
    double x, y, z, radius, value;
};

// Round things in tissue as a scan has them: each ball's edge soft over a
// voxel, a later one over an earlier, and every voxel a little off its value
// as noise puts it, the same way each time.
Volume ballsIn(int nx, int ny, int nz, std::array<double, 3> spacing, double around, const QList<Ball> &balls, int nt = 1) {
    Volume v;
    v.nx = nx, v.ny = ny, v.nz = nz, v.nt = nt;
    v.sx = spacing[0], v.sy = spacing[1], v.sz = spacing[2];
    v.oriented = true;
    const double soft = std::min({spacing[0], spacing[1], spacing[2]});
    quint32 state = 12345;
    for (int t = 0; t < nt; ++t)
        for (int z = 0; z < nz; ++z)
            for (int y = 0; y < ny; ++y)
                for (int x = 0; x < nx; ++x) {
                    double value = around;
                    for (const Ball &ball : balls) {
                        const double far = std::hypot(x * spacing[0] - ball.x, y * spacing[1] - ball.y, z * spacing[2] - ball.z);
                        const double share = std::clamp((ball.radius - far) / soft + 0.5, 0.0, 1.0);
                        value += (ball.value - value) * share;
                    }
                    state = state * 1664525u + 1013904223u;
                    // A later volume of a time series is the first, brighter.
                    v.voxels << float(value + ((state >> 16) % 5) - 2.0 + 1000 * t);
                }
    scan::measureRange(v);
    return v;
}

// One ball in tissue with noise of a normal spread, the same each time: its
// edge soft over a voxel, as a scan has a thing that ends within one.
Volume noisyBall(int n, double radius, double inside, double around, double noise, quint32 seed = 7) {
    Volume v;
    v.nx = v.ny = v.nz = n, v.nt = 1;
    v.oriented = true;
    std::mt19937 random(seed);
    std::normal_distribution<double> spread(0.0, 1.0);
    const double middle = n / 2 + 0.3;
    for (int z = 0; z < n; ++z)
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x) {
                const double far = std::hypot(x - middle, y - middle - 0.2, z - middle + 0.4);
                const double share = std::clamp(radius - far + 0.5, 0.0, 1.0);
                v.voxels << float(around + (inside - around) * share + noise * spread(random));
            }
    scan::measureRange(v);
    return v;
}

QRgb hotColor(double t) {
    auto channel = [&](double from) { return qRound(std::clamp(3 * t - from, 0.0, 1.0) * 255); };
    return qRgb(channel(0), channel(1), channel(2));
}

// Air with balls of something in it, each a centre and a radius in voxels,
// on a grid of n by n by depth voxels that says how it lies.
std::shared_ptr<Volume> balls(int n, int depth, const QList<std::array<double, 4>> &list, double sz = 1) {
    auto v = std::make_shared<Volume>();
    v->nx = n, v->ny = n, v->nz = depth, v->nt = 1;
    v->sx = v->sy = 1, v->sz = sz;
    v->oriented = true;
    v->voxels.fill(0, qsizetype(n) * n * depth);
    for (const auto &ball : list)
        for (int z = 0; z < depth; ++z)
            for (int y = 0; y < n; ++y)
                for (int x = 0; x < n; ++x)
                    if (std::hypot(x - ball[0], y - ball[1], (z - ball[2]) * sz) <= ball[3])
                        v->voxels[(qsizetype(z) * n + y) * n + x] = 100;
    scan::measureRange(*v);
    return v;
}

// The same balls as a mask on that grid.
// Every voxel inside any volume that is measured, a byte for each voxel of
// the scan, x fastest; null when there is none.
std::shared_ptr<const QVector<quint8>> grownMask(const Measurements &m) {
    const auto regions = m.grownRegions();
    if (regions.isEmpty())
        return nullptr;
    const scan::Grown &any = *regions.first();
    auto mask = std::make_shared<QVector<quint8>>(qsizetype(any.nx) * any.ny * any.nz, quint8(0));
    for (const auto &g : regions)
        for (int z = 0; z < g->size[2]; ++z)
            for (int y = 0; y < g->size[1]; ++y)
                for (int x = 0; x < g->size[0]; ++x)
                    if (g->mask[(qsizetype(z) * g->size[1] + y) * g->size[0] + x])
                        (*mask)[(qsizetype(z + g->from[2]) * g->ny + y + g->from[1]) * g->nx + x + g->from[0]] = 1;
    return mask;
}

// A box of voxels to mark in 3D, all of it marked.
QList<scan::MarkBox> markedBox(int from, int size) {
    scan::MarkBox box;
    for (int a = 0; a < 3; ++a) {
        box.from[a] = from;
        box.size[a] = size;
    }
    box.mask.fill(1, qsizetype(size) * size * size);
    return {box};
}

std::shared_ptr<const QVector<quint8>> maskOf(const Volume &v) {
    auto mask = std::make_shared<QVector<quint8>>(v.voxels.size(), 0);
    for (qsizetype i = 0; i < v.voxels.size(); ++i)
        (*mask)[i] = v.voxels[i] > 0;
    return mask;
}

// The pixel of a 3D picture that a voxel of the scan falls on.
QRgb pixelAt(const scan::Solid &solid, const scan::View3D &view, const QImage &image, double x, double y, double z) {
    const QPointF at = solid.project(view, x, y, z);
    return image.pixel(std::clamp(int(at.x()), 0, image.width() - 1), std::clamp(int(at.y()), 0, image.height() - 1));
}

// The box around everything in a picture that isn't its background.
QRect drawnBox(const QImage &image, QRgb background) {
    QRect box;
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x)
            if (image.pixel(x, y) != background)
                box = box.isNull() ? QRect(x, y, 1, 1) : box.united(QRect(x, y, 1, 1));
    return box;
}

// The picture a 3D pane should end on: the fine one of its view of the
// backend's scan.
QImage finePicture(SolidItem *view, Backend &backend) {
    scan::View3D asked;
    asked.size = view->image().size();
    asked.azimuth = view->azimuth();
    asked.elevation = view->elevation();
    asked.zoom = view->zoom();
    asked.cut = view->cut();
    asked.glass = view->glass();
    asked.point[0] = backend.pointX();
    asked.point[1] = backend.pointY();
    asked.point[2] = backend.pointZ();
    asked.level = backend.windowLevel();
    asked.width = backend.windowWidth();
    asked.background = view->background();
    asked.highlight = view->highlight();
    return scan::Solid::prepare(backend.scan(), backend.volume())->render(asked);
}

} // namespace

// The real window with a scan open, on a language and a theme of its own.
struct Shown {
    explicit Shown(const QByteArray &scan, const QString &name = "scan.nii")
        : translator(dir.path() + "/language"), theme(dir.path()), backend(&picker) {
        QCoreApplication::installTranslator(&translator);
        write(dir.path() + "/" + name, scan);
        QObject::connect(&engine, &QQmlEngine::warnings, &engine, [this](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        window = engine.rootObjects().isEmpty() ? nullptr : qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        backend.openPath(dir.path() + "/" + name);
    }
    bool ready() {
        if (!window || !QTest::qWaitForWindowExposed(window))
            return false;
        window->requestActivate();
        return QTest::qWaitForWindowActive(window) && QTest::qWaitFor([this] { return backend.loaded(); });
    }
    QQuickItem *find(const QString &name) { return item(window->contentItem(), name); }
    QString text(const QString &name) {
        QQuickItem *found = find(name);
        return found && found->isVisible() ? plain(found->property("text").toString()) : QString();
    }
    // Turns the wheel over the middle of the window.
    void turn(QPoint delta, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
        const QPointF at(window->width() / 2.0, window->height() / 2.0);
        QWheelEvent event(at, window->mapToGlobal(at), QPoint(), delta, Qt::NoButton, modifiers, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(window, &event);
    }

    QTemporaryDir dir;
    Translator translator;
    Theme theme;
    FakePicker picker;
    Backend backend;
    QQmlApplicationEngine engine;
    QStringList warnings;
    QQuickWindow *window = nullptr;
};

class OmariTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        // How much fits a window depends on the font, so the tests lay text
        // out in the ones Omarchy uses, whatever this computer's are.
        const QStringList families{"Liberation Sans", "Noto Naskh Arabic"};
        for (const QString &family : families)
            QVERIFY2(QFontDatabase::hasFamily(family), qPrintable("the tests need the font " + family));
        QFont font = QGuiApplication::font();
        font.setFamilies(families);
        QGuiApplication::setFont(font);
        QQuickStyle::setStyle("Material");
        qmlRegisterType<SliceItem>("Omari", 1, 0, "SliceView");
    }

    void init() {
        // A layout that never settles still looks right, but keeps the
        // processor busy and the window slow.
        QTest::failOnWarning(QRegularExpression("polish\\(\\) loop"));
    }

    void niftiTurnsToThePatient() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/scan.nii", nifti(true)));
        const LoadResult result = loadScan(dir.path() + "/scan.nii");
        QVERIFY2(result.volume, qPrintable(result.error));
        const Volume &v = *result.volume;
        QCOMPARE(QList<int>({v.nx, v.ny, v.nz}), QList<int>({4, 3, 2}));
        QCOMPARE(QList<double>({v.sx, v.sy, v.sz}), QList<double>({1, 2, 3}));
        QVERIFY(v.oriented);
        QCOMPARE(v.description, QString("T1 phantom"));
        // The file's x runs to the right and its y to the front; the viewer's
        // run to the left and the back, so both are flipped.
        QCOMPARE(v.at(0, 0, 0), 11.0f);
        QCOMPARE(v.at(3, 2, 0), 0.0f);
        QCOMPARE(v.at(3, 2, 1), 12.0f);
    }

    void niftiWithoutOrientationKeepsItsAxes() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/scan.nii", nifti(false)));
        const LoadResult result = loadScan(dir.path() + "/scan.nii");
        QVERIFY(result.volume);
        QVERIFY(!result.volume->oriented);
        QCOMPARE(result.volume->at(1, 0, 0), 1.0f);
        QCOMPARE(result.volume->at(0, 1, 1), 16.0f);
    }

    void gzippedNiftiReadsTheSame() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/scan.nii", nifti(true)));
        QVERIFY(write(dir.path() + "/scan.nii.gz", gzip(nifti(true))));
        const LoadResult plain = loadScan(dir.path() + "/scan.nii");
        const LoadResult packed = loadScan(dir.path() + "/scan.nii.gz");
        QVERIFY(plain.volume && packed.volume);
        QCOMPARE(packed.volume->voxels, plain.volume->voxels);

        // A gzip that stops halfway is reported, not shown half empty.
        const QByteArray whole = gzip(nifti(true));
        QVERIFY(write(dir.path() + "/cut.nii.gz", whole.left(whole.size() / 2)));
        const LoadResult cut = loadScan(dir.path() + "/cut.nii.gz");
        QVERIFY(!cut.volume);
        QVERIFY(!cut.error.isEmpty());
    }

    void dicomSeriesIsOrderedByPosition_data() {
        QTest::addColumn<QByteArray>("syntax");
        QTest::newRow("explicit") << QByteArray("1.2.840.10008.1.2.1");
        QTest::newRow("implicit") << QByteArray("1.2.840.10008.1.2");
    }

    void dicomSeriesIsOrderedByPosition() {
        QFETCH(QByteArray, syntax);
        QTemporaryDir dir;
        // File names in an order that isn't the slices', as scanners write them.
        DicomOptions o;
        o.syntax = syntax;
        o.position = "0\\0\\10"; o.value = 300;
        QVERIFY(write(dir.path() + "/a.dcm", dicom(o)));
        o.position = "0\\0\\0"; o.value = 100;
        QVERIFY(write(dir.path() + "/b.dcm", dicom(o)));
        o.position = "0\\0\\5"; o.value = 200;
        QVERIFY(write(dir.path() + "/c", dicom(o)));
        // Another series in the same folder, and a file that isn't DICOM.
        o.series = "9.9.9"; o.value = 999;
        QVERIFY(write(dir.path() + "/other.dcm", dicom(o)));
        QVERIFY(write(dir.path() + "/notes.txt", QByteArray(400, 'x')));

        for (const QString &path : {dir.path() + "/a.dcm", dir.path()}) {
            const LoadResult result = loadScan(path);
            QVERIFY2(result.volume, qPrintable(result.error));
            const Volume &v = *result.volume;
            QCOMPARE(QList<int>({v.nx, v.ny, v.nz}), QList<int>({4, 3, 3}));
            // Column spacing, row spacing, and the distance between slices
            // rather than their thickness.
            QCOMPARE(QList<double>({v.sx, v.sy, v.sz}), QList<double>({0.75, 0.5, 5}));
            QVERIFY(v.oriented);
            QCOMPARE(v.modality, QString("MR"));
            QCOMPARE(v.description, QString("T2 phantom"));
            // Stored values go through the rescale: 2x + 10.
            QCOMPARE(v.at(0, 0, 0), 210.0f);
            QCOMPARE(v.at(3, 2, 1), 410.0f);
            QCOMPARE(v.at(1, 1, 2), 610.0f);
        }
    }

    void sagittalDicomTurnsToThePatient() {
        QTemporaryDir dir;
        // Rows run to the back and columns down to the feet; slices stack
        // from the patient's left to their right.
        DicomOptions o;
        o.orientation = "0\\1\\0\\0\\0\\-1";
        o.position = "20\\0\\0"; o.value = 1;
        QVERIFY(write(dir.path() + "/1.dcm", dicom(o)));
        o.position = "10\\0\\0"; o.value = 2;
        QVERIFY(write(dir.path() + "/2.dcm", dicom(o)));
        const LoadResult result = loadScan(dir.path());
        QVERIFY2(result.volume, qPrintable(result.error));
        const Volume &v = *result.volume;
        // Two slices across x, the image's four columns along y, its three rows along z.
        QCOMPARE(QList<int>({v.nx, v.ny, v.nz}), QList<int>({2, 4, 3}));
        QCOMPARE(QList<double>({v.sx, v.sy, v.sz}), QList<double>({10, 0.75, 0.5}));
        // x grows to the patient's left, where the first file sits.
        QCOMPARE(v.at(0, 0, 0), 14.0f);
        QCOMPARE(v.at(1, 0, 0), 12.0f);
    }

    void whatCannotBeReadSaysWhy() {
        QTemporaryDir dir;
        QCOMPARE(loadScan(dir.path() + "/nothing.nii").error, QString("missing"));

        QVERIFY(write(dir.path() + "/notes.txt", QByteArray(400, 'x')));
        QCOMPARE(loadScan(dir.path() + "/notes.txt").error, QString("unknown"));

        QDir(dir.path()).mkdir("empty");
        QCOMPARE(loadScan(dir.path() + "/empty").error, QString("empty-folder"));

        // An encoding nothing here decodes is named.
        DicomOptions o;
        o.syntax = "1.2.840.10008.1.2.4.100";
        QDir(dir.path()).mkdir("video");
        QVERIFY(write(dir.path() + "/video/packed.dcm", dicom(o)));
        const LoadResult packed = loadScan(dir.path() + "/video/packed.dcm");
        QCOMPARE(packed.error, QString("compressed"));
        QCOMPARE(packed.detail, QString("MPEG"));

        // Written the other way round, or in the newer NIfTI: named as such.
        o.syntax = "1.2.840.10008.1.2.2";
        QVERIFY(write(dir.path() + "/video/packed.dcm", dicom(o)));
        const LoadResult big = loadScan(dir.path() + "/video/packed.dcm");
        QCOMPARE(big.error, QString("unsupported"));
        QCOMPARE(big.detail, QString("big-endian DICOM"));
        QByteArray second(544, '\0');
        put<qint32>(second, 0, 540);
        std::memcpy(second.data() + 4, "n+2", 3);
        QVERIFY(write(dir.path() + "/two.nii", second));
        QCOMPARE(loadScan(dir.path() + "/two.nii").detail, QString("NIfTI-2"));

        QByteArray cut = dicom(DicomOptions());
        cut.chop(10);
        QDir(dir.path()).mkdir("cut");
        QVERIFY(write(dir.path() + "/cut/cut.dcm", cut));
        QCOMPARE(loadScan(dir.path() + "/cut/cut.dcm").error, QString("truncated"));
    }

    void compressedDicomIsDecoded_data() {
        QTest::addColumn<QByteArray>("syntax");
        QTest::addColumn<QByteArray>("packed");
        QTest::addColumn<int>("tolerance");
        QTest::newRow("JPEG 2000") << QByteArray("1.2.840.10008.1.2.4.90")
                                   << encoded({"-c:v", "jpeg2000", "-format", "j2k", "-pred", "1"}) << 0;
        QTest::newRow("JPEG-LS") << QByteArray("1.2.840.10008.1.2.4.80") << encoded({"-c:v", "jpegls"}) << 0;
        QTest::newRow("RLE") << QByteArray("1.2.840.10008.1.2.5") << rle() << 0;
        // Lossless JPEG is Omari's own decoder: ffmpeg garbles 16-bit ones.
        QTest::newRow("lossless JPEG") << QByteArray("1.2.840.10008.1.2.4.70") << losslessJpeg() << 0;
        // Twelve bits in sixteen: ffmpeg hands these over stretched to 16.
        QTest::newRow("12-bit JPEG 2000") << QByteArray("1.2.840.10008.1.2.4.90")
                                          << encoded({"-pix_fmt", "gray12le", "-c:v", "jpeg2000", "-format", "j2k", "-pred", "1"}) << 0;
    }

    void compressedDicomIsDecoded() {
        QFETCH(QByteArray, syntax);
        QFETCH(QByteArray, packed);
        QFETCH(int, tolerance);
        // Without ffmpeg there is nothing to compare, and that is a failure.
        QVERIFY(!packed.isEmpty());
        QTemporaryDir dir;
        DicomOptions o;
        o.syntax = syntax;
        o.columns = o.rows = 16;
        o.packed = packed;
        QVERIFY(write(dir.path() + "/packed.dcm", dicom(o)));
        const LoadResult result = loadScan(dir.path() + "/packed.dcm");
        QVERIFY2(result.volume, qPrintable(result.error + " " + result.detail));
        const Volume &v = *result.volume;
        QCOMPARE(QList<int>({v.nx, v.ny, v.nz}), QList<int>({16, 16, 1}));
        // Stored 1000 + 7i, shown through the rescale of 2x + 10.
        const bool twelve = QByteArray(QTest::currentDataTag()).startsWith("12-bit");
        for (int i : {0, 17, 255}) {
            // ffmpeg makes the 12-bit input by dropping the ramp's low four bits.
            const int stored = twelve ? (1000 + i * 7) >> 4 : 1000 + i * 7;
            const double expected = stored * 2 + 10;
            QVERIFY2(std::abs(v.at(i % 16, i / 16, 0) - expected) <= tolerance,
                     qPrintable(QString("pixel %1 is %2, not %3").arg(i).arg(v.at(i % 16, i / 16, 0)).arg(expected)));
        }
    }

    void aDamagedCompressedImageIsReported() {
        QTemporaryDir dir;
        DicomOptions o;
        o.syntax = "1.2.840.10008.1.2.4.90";
        o.columns = o.rows = 16;
        o.packed = QByteArray(200, 'x');
        QVERIFY(write(dir.path() + "/bad.dcm", dicom(o)));
        const LoadResult result = loadScan(dir.path() + "/bad.dcm");
        QVERIFY(!result.volume);
        QCOMPARE(result.error, QString("truncated"));
        QCOMPARE(result.detail, QString("bad.dcm"));
    }

    void aDicomTimeSeriesKeepsItsVolumes() {
        QTemporaryDir dir;
        // Two positions, three images at each, numbered in the order taken.
        DicomOptions o;
        int instance = 0;
        for (int time = 0; time < 3; ++time) {
            for (int position = 0; position < 2; ++position) {
                o.position = "0\\0\\" + QByteArray::number(position * 4);
                o.value = quint16(100 * time + position);
                o.instance = ++instance;
                QVERIFY(write(dir.path() + QString("/%1.dcm").arg(instance), dicom(o)));
            }
        }
        const LoadResult result = loadScan(dir.path());
        QVERIFY2(result.volume, qPrintable(result.error));
        const Volume &v = *result.volume;
        QCOMPARE(QList<int>({v.nx, v.ny, v.nz, v.nt}), QList<int>({4, 3, 2, 3}));
        QCOMPARE(v.sz, 4.0);
        // Stored 100t + p, shown through the rescale of 2x + 10.
        QCOMPARE(v.at(0, 0, 0, 0), 10.0f);
        QCOMPARE(v.at(0, 0, 1, 0), 12.0f);
        QCOMPARE(v.at(0, 0, 0, 2), 410.0f);
        QCOMPARE(v.at(0, 0, 1, 1), 212.0f);
    }

    void aDicomFileWithoutItsHeaderGroupIsRead() {
        QTemporaryDir dir;
        for (const QByteArray &syntax : {QByteArray("1.2.840.10008.1.2.1"), QByteArray("1.2.840.10008.1.2")}) {
            DicomOptions o;
            o.syntax = syntax;
            o.value = 7;
            // The same file with the element that names its encoding cut out.
            QByteArray bytes = dicom(o);
            const qsizetype header = 8 + syntax.size() + syntax.size() % 2;
            bytes.remove(132, header);
            QVERIFY(write(dir.path() + "/bare.dcm", bytes));
            const LoadResult result = loadScan(dir.path() + "/bare.dcm");
            QVERIFY2(result.volume, qPrintable(result.error));
            QCOMPARE(result.volume->at(0, 0, 0), 24.0f);
        }
    }

    void aCommandGivenSomethingItCantDoSaysSoAndDoesNothing() {
        QTemporaryDir dir;
        const QString scan = dir.path() + "/scan.nii";
        QVERIFY(write(scan, nifti(false)));
        const QByteArray before = nifti(false);
        auto unchanged = [&] {
            QFile file(scan);
            return file.open(QIODevice::ReadOnly) && file.readAll() == before;
        };
        QByteArray out, errors;

        // A picture is never written over a scan, nor under a name that
        // isn't a PNG's.
        for (const char *command : {"export", "render"}) {
            QCOMPARE(runOmari({command, scan, scan}, &out, &errors), 1);
            QVERIFY2(errors.contains(".png") && unchanged(), errors.constData());
            QCOMPARE(runOmari({command, scan, dir.path() + "/picture.jpg"}, &out, &errors), 1);
            QVERIFY(!QFile::exists(dir.path() + "/picture.jpg"));
        }
        // Nor over one that happens to be named as a picture.
        QVERIFY(QFile::copy(scan, dir.path() + "/odd.png"));
        QCOMPARE(runOmari({"export", scan, dir.path() + "/odd.png"}, &out, &errors), 1);
        QFile other(dir.path() + "/odd.png");
        QVERIFY(other.open(QIODevice::ReadOnly));
        QCOMPARE(other.readAll(), before);
        QCOMPARE(runOmari({"export", scan, dir.path() + "/out.png", "--overlay", dir.path() + "/out.png"}, &out, &errors), 1);
        QVERIFY2(errors.contains("over"), errors.constData());
        QVERIFY(QFile::link(scan, dir.path() + "/link.png"));
        QCOMPARE(runOmari({"export", scan, dir.path() + "/link.png"}, &out, &errors), 1);
        QVERIFY2(errors.contains("over") && unchanged(), errors.constData());

        // What an option is for has to be there.
        for (const QStringList &extra : {QStringList{"--opacity", "30"}, QStringList{"--register"}, QStringList{"--overlay-series", "1"}}) {
            QCOMPARE(runOmari(QStringList{"export", scan, dir.path() + "/out.png"} + extra, &out, &errors), 1);
            QVERIFY2(errors.contains("--overlay"), errors.constData());
        }
        QCOMPARE(runOmari({"render", scan, dir.path() + "/out.png", "--style", "whole", "--mark", scan}, &out, &errors), 1);
        QVERIFY2(errors.contains("--style whole"), errors.constData());
        QVERIFY(!QFile::exists(dir.path() + "/out.png"));

        // An ellipse that holds no voxel has no numbers, and none are given.
        QCOMPARE(runOmari({"stats", scan, "--center", "6100,2", "--radius", "3", "--json"}, &out, &errors), 1);
        QVERIFY2(out.isEmpty() && errors.contains("inside that ellipse"), errors.constData());

        // A series is for DICOM, and one that isn't there is no scan: not
        // another series read in its place.
        QCOMPARE(runOmari({"info", scan, "--series", "3"}, &out, &errors), 1);
        QVERIFY2(errors.contains("--series picks a DICOM series"), errors.constData());
        QTemporaryDir study;
        DicomOptions o;
        o.series = "1.1"; o.seriesNumber = 3; o.description = "FLAIR"; o.value = 5;
        QVERIFY(write(study.path() + "/f1.dcm", dicom(o)));
        o.series = "2.2"; o.seriesNumber = 2; o.description = "T1"; o.value = 7;
        for (int i = 0; i < 3; ++i) {
            o.position = "0\\0\\" + QByteArray::number(i);
            QVERIFY(write(study.path() + QString("/t%1.dcm").arg(i), dicom(o)));
        }
        auto open = [&](const QString &series) {
            if (runOmari({"info", study.path(), "--series", series, "--json"}, &out, &errors) != 0)
                return QString("failed");
            for (const QJsonValue &one : QJsonDocument::fromJson(out).object()["series"].toArray())
                if (one.toObject()["open"].toBool())
                    return one.toObject()["id"].toString();
            return QString();
        };
        QCOMPARE(open("1.1"), QString("1.1"));
        // By its number too, as info's own list names it.
        QCOMPARE(open("3"), QString("1.1"));
        QCOMPARE(open("2"), QString("2.2"));
        QCOMPARE(open("9"), QString("failed"));
        QVERIFY2(errors.contains("No series 9") && errors.contains("1.1 (series 3)") && errors.contains("2.2 (series 2)"), errors.constData());
        for (const QStringList &command : {QStringList{"export", study.path(), dir.path() + "/out.png"}, QStringList{"stats", study.path(), "--center", "1,1", "--radius", "1"},
                                           QStringList{"measurements", study.path()}, QStringList{"render", study.path(), dir.path() + "/out.png"}}) {
            QCOMPARE(runOmari(command + QStringList{"--series", "9"}, &out, &errors), 1);
            QVERIFY2(errors.contains("No series 9"), errors.constData());
        }
        QCOMPARE(runOmari({"register", study.path(), study.path(), "--second-series", "9"}, &out, &errors), 1);
        QVERIFY2(errors.contains("No series 9"), errors.constData());

        // A command mistyped is not a scan to open in a window.
        QCOMPARE(runOmari({"infoo", scan}, &out, &errors), 1);
        QVERIFY2(errors.contains("No command infoo"), errors.constData());
        QCOMPARE(runOmari({"skill", "--help"}, &out, &errors), 0);
        QVERIFY(out.contains("omari skill [install]"));
        QCOMPARE(runOmari({"open", "--help"}, &out, &errors), 0);
        QVERIFY(out.contains("omari open"));
    }

    void scanRangeIncludesVoxelsOutsideTheDisplaySample() {
        Volume v;
        v.nx = v.ny = 200;
        v.nz = 100;
        // At four million voxels the window samples one voxel per pair.
        // Both columns matter for the window, but the two spikes do not.
        v.voxels.fill(20, v.nx * v.ny * v.nz);
        for (qsizetype i = 1; i < v.voxels.size(); i += 2)
            v.voxels[i] = 80;
        v.voxels[1] = -1e8f;
        v.voxels[5] = 1e8f;
        scan::measureRange(v);
        QCOMPARE(v.min, -1e8f);
        QCOMPARE(v.max, 1e8f);
        QCOMPARE(v.low, 20.0f);
        QCOMPARE(v.high, 80.0f);
    }

    void aSampledSpikeLeavesTheScanVisibleAndAdjustable() {
        // This scan is small enough that the window sample includes the
        // spike as well as every step from zero to a thousand.
        Volume v;
        v.nx = 1001;
        v.ny = 8;
        v.nz = 1;
        for (int y = 0; y < v.ny; ++y)
            for (int x = 0; x < v.nx; ++x)
                v.voxels.append(float(x));
        v.voxels[0] = 1e8f;
        QTemporaryDir dir;
        const QString path = dir.filePath("spike.nii");
        QVERIFY(write(path, niftiOf(v)));
        Backend backend;
        backend.openPath(path);
        QTRY_VERIFY(backend.loaded());
        QCOMPARE(backend.valueMin(), 0.0);
        QCOMPARE(backend.valueMax(), 1e8);
        QVERIFY(qGray(backend.image().pixel(100, 1)) < 30);
        QVERIFY(qGray(backend.image().pixel(900, 1)) > 225);
        const double width = backend.windowWidth();
        QVERIFY(width > 950 && width <= 1000);
        backend.sharpen(2);
        QCOMPARE(backend.windowWidth(), width / 2);

        backend.openSecondPath(path);
        QTRY_VERIFY(backend.secondLoaded());
        backend.sharpen(2, 1);
        QCOMPARE(backend.secondWindowWidth(), width / 2);
    }

    void scansOfUnusualValuesAndSizesAreStillRead() {
        QTemporaryDir dir;
        QByteArray out, errors;
        // One value throughout, so large that one more is the same float.
        for (float value : {2e7f, 16777216.0f, 1e10f, 1e38f, -1e38f, 3.0f, 0.0f}) {
            Volume flat;
            flat.nx = flat.ny = flat.nz = 4, flat.nt = 1;
            flat.sx = flat.sy = flat.sz = 1;
            flat.voxels.fill(value, 64);
            scan::measureRange(flat);
            QVERIFY2(std::isfinite(flat.min) && std::isfinite(flat.max) && flat.max > flat.min && flat.high > flat.low,
                     qPrintable(QString("%1: %2 to %3").arg(value).arg(flat.min).arg(flat.max)));
        }
        // And both ends of what a float holds in one scan.
        Volume wide;
        wide.nx = wide.ny = wide.nz = 4, wide.nt = 1;
        wide.sx = wide.sy = wide.sz = 1;
        wide.voxels.fill(-3e38f, 32);
        wide.voxels.resize(64, 3e38f);
        scan::measureRange(wide);
        QVERIFY(wide.min == -3e38f && wide.max == 3e38f && std::isfinite(wide.low) && std::isfinite(wide.high));

        // The same ball whatever its values are counted in: a map of
        // diffusion in square meters a second has them at a billionth.
        const Volume ball = ballsIn(40, 48, 32, {1, 1, 1}, 100, {{14, 30, 20, 8, 200}});
        Volume faint = ball;
        for (float &value : faint.voxels)
            value *= 1e-11f;
        scan::measureRange(faint);
        const auto found = scan::flood(ball, 14, 30, 20, 0), foundFaint = scan::flood(faint, 14, 30, 20, 0);
        const qint64 count = scan::grownAt(ball, *found, found->automatic)->count;
        QVERIFY(count > 1500);
        QCOMPARE(scan::grownAt(faint, *foundFaint, foundFaint->automatic)->count, count);

        // Something small, with voxels of a micron, is drawn in 3D as the
        // same thing in millimeters is.
        QVERIFY(write(dir.path() + "/small.nii", niftiOf(ballsIn(40, 48, 32, {0.001, 0.001, 0.001}, 0, {{0.014, 0.030, 0.020, 0.008, 200}}))));
        QVERIFY2(runOmari({"render", dir.path() + "/small.nii", dir.path() + "/small.png", "--size", "64x64"}, &out, &errors) == 0, errors.constData());
        QVERIFY(!QImage(dir.path() + "/small.png").isNull());

        // Voxels a million times longer than wide are a mistake in the
        // file: the picture is as near to it as a picture can be.
        QVERIFY(write(dir.path() + "/long.nii", niftiOf(ballsIn(12, 8, 4, {1, 1e6, 1}, 100, {}))));
        QVERIFY2(runOmari({"export", dir.path() + "/long.nii", dir.path() + "/long.png"}, &out, &errors) == 0, errors.constData());
        const QImage tall(dir.path() + "/long.png");
        QVERIFY2(!tall.isNull() && tall.height() <= 16384 && tall.width() >= 1, qPrintable(QString("%1 x %2").arg(tall.width()).arg(tall.height())));

        // A window that is no number is none.
        QVERIFY(write(dir.path() + "/ball.nii", niftiOf(ball)));
        QCOMPARE(runOmari({"export", dir.path() + "/ball.nii", dir.path() + "/nan.png", "--window", "nan", "--level", "nan"}, &out, &errors), 1);
        QCOMPARE(runOmari({"render", dir.path() + "/ball.nii", dir.path() + "/nan.png", "--window", "inf"}, &out, &errors), 1);
        QVERIFY(!QFile::exists(dir.path() + "/nan.png"));
    }

    void oneImageLyingAnotherWayOpensAsItLies() {
        // A sagittal localizer: one voxel across, and a picture from the side.
        Volume side = ballsIn(1, 24, 20, {4, 1, 1}, 100, {});
        Volume front = ballsIn(24, 1, 20, {1, 4, 1}, 100, {});
        Volume flat = ballsIn(24, 20, 1, {1, 1, 4}, 100, {});
        QCOMPARE(scan::firstPlane(side), 2);
        QCOMPARE(scan::firstPlane(front), 1);
        QCOMPARE(scan::firstPlane(flat), 0);
        QCOMPARE(scan::firstPlane(ballsIn(24, 20, 16, {1, 1, 1}, 100, {})), 0);
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/side.nii", niftiOf(side)));
        Backend backend;
        backend.openPath(dir.path() + "/side.nii");
        QTRY_VERIFY(backend.loaded());
        QCOMPARE(backend.plane(), 2);
        QByteArray out, errors;
        QVERIFY2(runOmari({"export", dir.path() + "/side.nii", dir.path() + "/side.png", "--json"}, &out, &errors) == 0, errors.constData());
        QCOMPARE(QJsonDocument::fromJson(out).object()["plane"].toString(), QString("sagittal"));
        // Asked for, the thin plane is still given.
        QVERIFY(runOmari({"export", dir.path() + "/side.nii", dir.path() + "/thin.png", "--plane", "axial", "--json"}, &out, &errors) == 0);
        QCOMPARE(QJsonDocument::fromJson(out).object()["plane"].toString(), QString("axial"));
    }

    void whatWentWrongDoesNotStayInTheWayForGood() {
        Shown shown(nifti(false));
        QVERIFY(shown.ready());
        auto *error = shown.find("error");
        QVERIFY(error);
        QVERIFY(write(shown.dir.path() + "/notes.txt", "not a scan"));
        auto wrong = [&] {
            shown.backend.openSecondPath(shown.dir.path() + "/notes.txt");
            return QTest::qWaitFor([&] { return !shown.backend.error().isEmpty(); });
        };
        // Esc puts it away.
        QVERIFY(wrong());
        QVERIFY(!error->property("text").toString().isEmpty());
        QTest::keyClick(shown.window, Qt::Key_Escape);
        QCOMPARE(shown.backend.error(), QString());
        QCOMPARE(error->property("text").toString(), QString());
        // What is said next shows in its place, not under it.
        QVERIFY(wrong());
        QTest::keyClick(shown.window, Qt::Key_S, Qt::ControlModifier);
        QCOMPARE(shown.backend.error(), QString());
        QVERIFY(!error->property("text").toString().isEmpty());
        // Esc still puts a tool away first.
        QVERIFY(wrong());
        QTest::keyClick(shown.window, Qt::Key_M);
        QTest::keyClick(shown.window, Qt::Key_Escape);
        QCOMPARE(shown.window->property("tool").toString(), QString());
        QVERIFY(!shown.backend.error().isEmpty());
        // And left alone it goes by itself, as a notice does.
        QTRY_VERIFY_WITH_TIMEOUT(shown.backend.error().isEmpty(), 12000);
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void everySeriesIsListedAndCanBeChosen() {
        QTemporaryDir dir;
        DicomOptions o;
        o.series = "1.1"; o.seriesNumber = 3; o.description = "FLAIR"; o.value = 5;
        QVERIFY(write(dir.path() + "/f1.dcm", dicom(o)));
        o.series = "2.2"; o.seriesNumber = 2; o.description = "T1"; o.value = 7;
        for (int i = 0; i < 3; ++i) {
            o.position = "0\\0\\" + QByteArray::number(i);
            QVERIFY(write(dir.path() + QString("/t%1.dcm").arg(i), dicom(o)));
        }

        // A folder opens on its largest series, and lists them by number.
        LoadResult result = loadScan(dir.path());
        QVERIFY(result.volume);
        QCOMPARE(result.seriesId, QString("2.2"));
        QCOMPARE(result.series.size(), 2);
        QCOMPARE(result.series[0].description, QString("T1"));
        QCOMPARE(result.series[0].images, 3);
        QCOMPARE(result.series[1].description, QString("FLAIR"));
        QCOMPARE(result.series[1].images, 1);
        QCOMPARE(QList<int>({result.series[1].columns, result.series[1].rows}), QList<int>({4, 3}));

        // A file opens its own series; an id picks another.
        result = loadScan(dir.path() + "/f1.dcm");
        QCOMPARE(result.seriesId, QString("1.1"));
        QCOMPARE(result.volume->nz, 1);
        result = loadScan(dir.path() + "/f1.dcm", "2.2");
        QCOMPARE(result.seriesId, QString("2.2"));
        QCOMPARE(result.volume->nz, 3);
        QCOMPARE(result.volume->at(0, 0, 0), 24.0f);
    }

    void niftiKeepsEveryVolumeOfATimeSeries() {
        QTemporaryDir dir;
        // The same 24 voxels twice over, the second time 100 higher.
        QByteArray bytes = nifti(false);
        put<qint16>(bytes, 40, 4);
        put<qint16>(bytes, 48, 2);
        for (qint16 i = 0; i < 24; ++i) {
            bytes.append(2, '\0');
            put<qint16>(bytes, bytes.size() - 2, qint16(100 + i));
        }
        QVERIFY(write(dir.path() + "/series.nii", bytes));
        const LoadResult result = loadScan(dir.path() + "/series.nii");
        QVERIFY2(result.volume, qPrintable(result.error));
        QCOMPARE(result.volume->nt, 2);
        QCOMPARE(result.volume->at(1, 0, 0, 0), 1.0f);
        QCOMPARE(result.volume->at(1, 0, 0, 1), 101.0f);

        // One that promises more volumes than it holds is reported.
        put<qint16>(bytes, 48, 3);
        QVERIFY(write(dir.path() + "/short.nii", bytes));
        QCOMPARE(loadScan(dir.path() + "/short.nii").error, QString("truncated"));
    }

    void niftiAcceptsZeroForAnUnusedAxis() {
        QByteArray bytes = nifti(false);
        put<qint16>(bytes, 40, 4);
        put<qint16>(bytes, 48, 0);
        const LoadResult stack = scan::loadNifti(bytes);
        QVERIFY2(stack.volume, qPrintable(stack.error));
        QCOMPARE(stack.volume->nt, 1);
        QCOMPARE(stack.volume->at(3, 2, 1), 23.0f);

        // All five axes after x and y are declared but unused.
        put<qint16>(bytes, 40, 7);
        put<qint16>(bytes, 46, 0);
        bytes.truncate(352 + 12 * 2);
        const LoadResult image = scan::loadNifti(gzip(bytes));
        QVERIFY2(image.volume, qPrintable(image.error));
        QCOMPARE(image.volume->nz, 1);
        QCOMPARE(image.volume->nt, 1);
        QCOMPARE(image.volume->at(3, 2, 0), 11.0f);
    }

    void niftiRejectsNegativeAxesAndEmptyImageSides() {
        QByteArray bytes = nifti(false);
        put<qint16>(bytes, 40, 7);
        for (int axis = 1; axis <= 7; ++axis) {
            QByteArray bad = bytes;
            put<qint16>(bad, 40 + axis * 2, -1);
            QCOMPARE(scan::loadNifti(bad).error, QString("truncated"));
            if (axis <= 2) {
                put<qint16>(bad, 40 + axis * 2, 0);
                QCOMPARE(scan::loadNifti(bad).error, QString("truncated"));
            }
        }
    }

    void niftiReportsSeriesTooLargeToKeepWhole() {
        // The header alone is enough to tell that the 32 volumes would
        // exceed the series limit. No large fixture is needed.
        QByteArray bytes = nifti(false);
        put<qint16>(bytes, 40, 4);
        for (int axis = 1; axis <= 3; ++axis)
            put<qint16>(bytes, 40 + axis * 2, 256);
        put<qint16>(bytes, 48, 32);
        QCOMPARE(scan::loadNifti(bytes).error, QString("too-large"));
        QCOMPARE(scan::loadNifti(gzip(bytes)).error, QString("too-large"));
    }

    void niftiOnlyIgnoresExtraSingletonAxes() {
        QByteArray bytes = nifti(false);
        put<qint16>(bytes, 40, 7);
        for (int axis = 4; axis <= 7; ++axis)
            put<qint16>(bytes, 40 + axis * 2, 1);
        const LoadResult single = scan::loadNifti(bytes);
        QVERIFY2(single.volume, qPrintable(single.error));
        QCOMPARE(single.volume->nt, 1);
        bytes.append(bytes.mid(352));
        for (int axis = 5; axis <= 7; ++axis) {
            put<qint16>(bytes, 40 + axis * 2, 2);
            QCOMPARE(scan::loadNifti(bytes).error, QString("unsupported"));
            put<qint16>(bytes, 40 + axis * 2, 1);
        }
    }

    void niftiOriginComesFromTheSform() {
        QTemporaryDir dir;
        QByteArray bytes = nifti(false);
        // x runs to the patient's left, y to the front (so it is flipped),
        // z up. A qform that says otherwise is passed over for the sform.
        const float rows[3][4] = {{-1, 0, 0, 10}, {0, 2, 0, -20}, {0, 0, 3, 5}};
        putSform(bytes, rows);
        putQform(bytes, 99, 99, 99);
        QVERIFY(write(dir.path() + "/scan.nii", bytes));
        const LoadResult result = loadScan(dir.path() + "/scan.nii");
        QVERIFY2(result.volume, qPrintable(result.error));
        const Volume &v = *result.volume;
        QVERIFY(v.located);
        // The file's voxel (0, 0, 0) is at right 10, anterior -20, superior
        // 5: left -10, posterior 20. y is flipped, so the grid starts at the
        // file's last row, two rows of 2 mm further to the front.
        QCOMPARE(QList<double>({v.origin[0], v.origin[1], v.origin[2]}), QList<double>({-10, 16, 5}));
        // The turned voxel (3, 2, 1) is the file's (3, 0, 1): right 7,
        // anterior -20, superior 8.
        const std::array<double, 3> mm = scan::toPatient(v, 3, 2, 1);
        QCOMPARE(QList<double>(mm.begin(), mm.end()), QList<double>({-7, 20, 8}));
        QCOMPARE(v.at(3, 2, 1), 15.0f);
        const std::array<double, 3> back = scan::toVoxel(v, {-6.5, 19, 9.5});
        QCOMPARE(QList<double>(back.begin(), back.end()), QList<double>({3.5, 1.5, 1.5}));
    }

    void niftiOriginComesFromTheQform() {
        QTemporaryDir dir;
        // NIfTI's own axes, so x and y are flipped; the grid starts at the
        // file's far corner, voxel (3, 2, 0), at right 8, anterior 10.
        QByteArray bytes = nifti(false);
        putQform(bytes, 5, 6, 7);
        QVERIFY(write(dir.path() + "/scan.nii", bytes));
        LoadResult result = loadScan(dir.path() + "/scan.nii");
        QVERIFY2(result.volume, qPrintable(result.error));
        QVERIFY(result.volume->located);
        QCOMPARE(QList<double>({result.volume->origin[0], result.volume->origin[1], result.volume->origin[2]}),
                 QList<double>({-8, -10, 7}));

        // A negative qfac turns z downwards: the grid starts one 3 mm slice lower.
        putQform(bytes, 5, 6, 7, -1);
        QVERIFY(write(dir.path() + "/down.nii", bytes));
        result = loadScan(dir.path() + "/down.nii");
        QVERIFY(result.volume);
        QCOMPARE(QList<double>({result.volume->origin[0], result.volume->origin[1], result.volume->origin[2]}),
                 QList<double>({-8, -10, 4}));
        QCOMPARE(result.volume->at(0, 0, 0), 23.0f);

        // Without either, the scan doesn't say where it lies.
        QVERIFY(write(dir.path() + "/bare.nii", nifti(false)));
        result = loadScan(dir.path() + "/bare.nii");
        QVERIFY(result.volume);
        QVERIFY(!result.volume->located);
    }

    void dicomOriginIsTheFirstSlice() {
        QTemporaryDir dir;
        DicomOptions o;
        for (int i : {2, 0, 1}) {
            o.position = "-10\\-20\\" + QByteArray::number(5 * i);
            o.instance = i + 1;
            QVERIFY(write(dir.path() + QString("/%1.dcm").arg(i), dicom(o)));
        }
        LoadResult result = loadScan(dir.path());
        QVERIFY2(result.volume, qPrintable(result.error));
        QVERIFY(result.volume->located);
        QCOMPARE(QList<double>({result.volume->origin[0], result.volume->origin[1], result.volume->origin[2]}),
                 QList<double>({-10, -20, 0}));
        const std::array<double, 3> mm = scan::toPatient(*result.volume, 1, 2, 2);
        QCOMPARE(QList<double>(mm.begin(), mm.end()), QList<double>({-9.25, -19, 10}));

        // Sagittal slices at left 20 and 10, rows running to the feet: the
        // grid starts at the slice further right and the image's last row.
        QTemporaryDir sagittal;
        o = DicomOptions();
        o.orientation = "0\\1\\0\\0\\0\\-1";
        o.position = "20\\0\\0";
        QVERIFY(write(sagittal.path() + "/1.dcm", dicom(o)));
        o.position = "10\\0\\0";
        QVERIFY(write(sagittal.path() + "/2.dcm", dicom(o)));
        result = loadScan(sagittal.path());
        QVERIFY2(result.volume, qPrintable(result.error));
        QCOMPARE(QList<double>({result.volume->origin[0], result.volume->origin[1], result.volume->origin[2]}),
                 QList<double>({10, 0, -1}));

        // Without a position, it isn't placed.
        QTemporaryDir bare;
        QByteArray bytes = dicom(DicomOptions());
        const QByteArray position = element(0x0020, 0x0032, "DS", "0\\0\\0");
        bytes.remove(bytes.indexOf(position), position.size());
        QVERIFY(write(bare.path() + "/1.dcm", bytes));
        result = loadScan(bare.path() + "/1.dcm");
        QVERIFY2(result.volume, qPrintable(result.error));
        QVERIFY(!result.volume->located);
    }

    void dicomDetailsAreReadable() {
        QTemporaryDir dir;
        DicomOptions o;
        o.extra = {{0x0008, 0x0005, "CS", "ISO_IR 100"},
                   {0x0008, 0x0020, "DA", "2013.07.17"},
                   {0x0008, 0x0030, "TM", "1415"},
                   {0x0008, 0x0070, "LO", "Siemens"},
                   {0x0008, 0x0080, "LO", QByteArray("H\xf4pital Nord")},
                   {0x0010, 0x0010, "PN", "Doe^Jane^Q"},
                   {0x0010, 0x0030, "DA", "19660101"},
                   {0x0010, 0x0040, "CS", "F"},
                   {0x0010, 0x1010, "AS", "042Y"},
                   {0x0018, 0x0020, "CS", "GR\\IR"},
                   {0x0018, 0x0021, "CS", "SP\\MP"},
                   {0x0018, 0x0080, "DS", "2300.000"},
                   {0x0018, 0x0081, "DS", "2.98"},
                   {0x0018, 0x0082, "DS", "900"},
                   {0x0018, 0x0087, "DS", "15000"},
                   {0x0018, 0x0088, "DS", "5"},
                   {0x0018, 0x1314, "DS", "9"},
                   {0x0018, 0x5100, "CS", "HFS"}};
        QVERIFY(write(dir.path() + "/1.dcm", dicom(o)));
        const LoadResult result = loadScan(dir.path() + "/1.dcm");
        QVERIFY2(result.volume, qPrintable(result.error));
        const QMap<QString, QString> details = detailMap(*result.volume);
        QCOMPARE(details["patient-name"], QString("Doe, Jane Q"));
        QCOMPARE(details["patient-sex"], QString("F"));
        QCOMPARE(details["patient-age"], QString("42Y"));
        QCOMPARE(details["patient-birth-date"], QString("1966-01-01"));
        QCOMPARE(details["study-date"], QString("2013-07-17"));
        QCOMPARE(details["study-time"], QString("14:15:00"));
        QCOMPARE(details["series-description"], QString("T2 phantom"));
        QCOMPARE(details["sequence"], QString("GR/IR SP/MP"));
        QCOMPARE(details["tr"], QString("2300"));
        QCOMPARE(details["te"], QString("2.98"));
        QCOMPARE(details["ti"], QString("900"));
        QCOMPARE(details["flip-angle"], QString("9"));
        // Given in gauss, shown in tesla.
        QCOMPARE(details["field-strength"], QString("1.5"));
        QCOMPARE(details["slice-thickness"], QString("4"));
        QCOMPARE(details["slice-gap"], QString("1"));
        QCOMPARE(details["institution"], QString::fromUtf8("Hôpital Nord"));
        // In the order volume.h lists them, and only what the file has.
        QCOMPARE(detailKeys(*result.volume),
                 QStringList({"patient-name", "patient-sex", "patient-age", "patient-birth-date", "study-date",
                              "study-time", "series-description", "modality", "sequence", "tr", "te", "ti",
                              "flip-angle", "slice-thickness", "slice-gap", "field-strength", "patient-position",
                              "manufacturer", "institution"}));

        // A sequence's name stands for its kind.
        o.extra = {{0x0018, 0x0024, "SH", "*tfl3d1_16ns"}, {0x0018, 0x0020, "CS", "GR"}};
        QVERIFY(write(dir.path() + "/1.dcm", dicom(o)));
        QCOMPARE(detailMap(*loadScan(dir.path() + "/1.dcm").volume)["sequence"], QString("*tfl3d1_16ns"));
    }

    void enhancedFramesArePlacedByTheirFunctionalGroups_data() {
        QTest::addColumn<QByteArray>("syntax");
        QTest::newRow("explicit") << QByteArray("1.2.840.10008.1.2.1");
        // Without value representations, sequences of a defined length show
        // themselves only by their tags.
        QTest::newRow("implicit") << QByteArray("1.2.840.10008.1.2");
    }

    void enhancedFramesArePlacedByTheirFunctionalGroups() {
        QFETCH(QByteArray, syntax);
        QTemporaryDir dir;
        // An oblique slab: rows run to the left, columns to the back and a
        // little down, slices 5 mm apart up and a little back. Three
        // positions, two volumes, the frames stored in no order at all, each
        // with a rescale of its own.
        EnhancedOptions o;
        o.syntax = syntax;
        o.orientation = "1\\0\\0\\0\\0.8\\-0.6";
        const double normal[3] = {0, 0.6, 0.8};
        auto slope = [](int k, int t) { return 1 + k + 2 * t; };
        auto intercept = [](int k, int t) { return -10.0 * k + 1000 * t; };
        for (const auto &[k, t] : QList<std::pair<int, int>>{{2, 1}, {0, 0}, {1, 1}, {2, 0}, {0, 1}, {1, 0}}) {
            EnhancedFrame f;
            f.position = QByteArray::number(-20) + "\\" + QByteArray::number(30 + 5 * k * normal[1]) + "\\"
                + QByteArray::number(-40 + 5 * k * normal[2]);
            f.dimensions = {1, quint32(k + 1), quint32(t + 1)};
            f.slope = slope(k, t);
            f.intercept = intercept(k, t);
            f.value = quint16(100 * t + 20 * k);
            o.frames << f;
        }
        QVERIFY(write(dir.path() + "/enhanced.dcm", enhanced(o)));
        const LoadResult result = loadScan(dir.path() + "/enhanced.dcm");
        QVERIFY2(result.volume, qPrintable(result.error + " " + result.detail));
        const Volume &v = *result.volume;
        QCOMPARE(QList<int>({v.nx, v.ny, v.nz, v.nt}), QList<int>({4, 3, 3, 2}));
        QCOMPARE(v.sx, 0.75);
        QCOMPARE(v.sy, 0.5);
        QVERIFY(std::abs(v.sz - 5) < 1e-9);
        QVERIFY(v.oriented && v.located);
        QCOMPARE(result.series.size(), 1);
        QCOMPARE(result.series[0].images, 6);
        // Each voxel is its frame's stored value through its frame's rescale.
        for (int t = 0; t < 2; ++t) {
            for (int k = 0; k < 3; ++k) {
                for (int i : {0, 5, 11}) {
                    const double stored = 100 * t + 20 * k + i;
                    QCOMPARE(v.at(i % 4, i / 4, k, t), float(stored * slope(k, t) + intercept(k, t)));
                }
            }
        }
        // The corners lie where the frames' positions and orientation put
        // them, not where the vendor's private copy says.
        const std::array<double, 3> start = scan::toPatient(v, 0, 0, 0);
        QCOMPARE(QList<double>(start.begin(), start.end()), QList<double>({-20, 30, -40}));
        const std::array<double, 3> far = scan::toPatient(v, 3, 2, 2);
        const double expected[3] = {-20 + 3 * 0.75, 30 + 2 * 0.5 * 0.8 + 10 * normal[1], -40 - 2 * 0.5 * 0.6 + 10 * normal[2]};
        for (int a = 0; a < 3; ++a)
            QVERIFY2(std::abs(far[a] - expected[a]) < 1e-6, qPrintable(QString("axis %1: %2").arg(a).arg(far[a])));
        QVERIFY(std::abs(v.axes[1][1] - 0.8) < 1e-9 && std::abs(v.axes[1][2] + 0.6) < 1e-9);
        // The shared groups give the acquisition's details.
        const QMap<QString, QString> details = detailMap(v);
        QCOMPARE(details["tr"], QString("600"));
        QCOMPARE(details["flip-angle"], QString("90"));
        QCOMPARE(details["slice-thickness"], QString("4"));
    }

    void anEnhancedFileOfSeveralKindsIsSeveralSeries() {
        QTemporaryDir dir;
        // Magnitude and phase of two slices, each kind with its own rescale.
        EnhancedOptions o;
        for (const QByteArray &kind : {QByteArray("M"), QByteArray("P")}) {
            for (int k = 0; k < 2; ++k) {
                EnhancedFrame f;
                f.position = "0\\0\\" + QByteArray::number(3 * k);
                f.type = "ORIGINAL\\PRIMARY\\T1\\" + kind;
                f.dimensions = {1, quint32(k + 1), kind == "M" ? 0u : 3u};
                f.value = quint16(10 * k);
                f.slope = kind == "M" ? 2 : 1.5;
                f.intercept = kind == "M" ? 0 : -3000;
                f.echo = 4.6;
                o.frames << f;
            }
        }
        QVERIFY(write(dir.path() + "/t1.dcm", enhanced(o)));
        LoadResult result = loadScan(dir.path() + "/t1.dcm");
        QVERIFY2(result.volume, qPrintable(result.error + " " + result.detail));
        QCOMPARE(result.series.size(), 2);
        QCOMPARE(result.series[0].id, QString("1.2.3"));
        QCOMPARE(result.series[0].description, QString("T2 phantom (M)"));
        QCOMPARE(result.series[0].images, 2);
        QCOMPARE(result.series[1].id, QString("1.2.3#2"));
        QCOMPARE(result.series[1].description, QString("T2 phantom (P)"));
        QCOMPARE(result.seriesId, QString("1.2.3"));
        QCOMPARE(QList<int>({result.volume->nz, result.volume->nt}), QList<int>({2, 1}));
        QCOMPARE(result.volume->at(1, 0, 1), 22.0f);
        QCOMPARE(detailMap(*result.volume)["te"], QString("4.6"));

        result = loadScan(dir.path() + "/t1.dcm", "1.2.3#2");
        QVERIFY2(result.volume, qPrintable(result.error));
        QCOMPARE(result.seriesId, QString("1.2.3#2"));
        QCOMPARE(result.volume->description, QString("T2 phantom (P)"));
        QCOMPARE(QList<int>({result.volume->nz, result.volume->nt}), QList<int>({2, 1}));
        QCOMPARE(result.volume->at(1, 0, 1), float(11 * 1.5 - 3000));
    }

    void enhancedFilesOfOneSeriesAreItsVolumes() {
        QTemporaryDir dir;
        // Two echoes, a file each, named in the opposite order to their
        // instance numbers: two volumes of two slices.
        for (int echo = 0; echo < 2; ++echo) {
            EnhancedOptions o;
            o.instance = echo + 1;
            for (int k : {1, 0}) {
                EnhancedFrame f;
                f.position = "0\\0\\" + QByteArray::number(4 * k);
                f.dimensions = {1, quint32(k + 1), 1};
                f.echo = echo == 0 ? 10 : 12.46;
                f.value = quint16(100 * echo + k);
                o.frames << f;
            }
            QVERIFY(write(dir.path() + QString("/%1.dcm").arg(2 - echo), enhanced(o)));
        }
        const LoadResult result = loadScan(dir.path());
        QVERIFY2(result.volume, qPrintable(result.error + " " + result.detail));
        const Volume &v = *result.volume;
        QCOMPARE(QList<int>({v.nx, v.ny, v.nz, v.nt}), QList<int>({4, 3, 2, 2}));
        QCOMPARE(result.series.size(), 1);
        QCOMPARE(result.series[0].images, 4);
        QCOMPARE(v.at(0, 0, 0, 0), 0.0f);
        QCOMPARE(v.at(0, 0, 1, 0), 1.0f);
        QCOMPARE(v.at(0, 0, 0, 1), 100.0f);
        QCOMPARE(v.at(1, 0, 1, 1), 102.0f);
        // Each volume's echo time, in their order.
        QCOMPARE(detailMap(v)["te"], QString("10 / 12.46"));

        // A file named from the current folder is read once, not twice.
        const QString current = QDir::currentPath();
        QDir::setCurrent(dir.path());
        const LoadResult relative = loadScan("1.dcm");
        QDir::setCurrent(current);
        QVERIFY2(relative.volume, qPrintable(relative.error + " " + relative.detail));
        QCOMPARE(relative.volume->nt, 2);
        QCOMPARE(relative.series[0].images, 4);
    }

    void anOlderMultiFrameFileRunsAlongItsNormal() {
        QTemporaryDir dir;
        // One position for the file and frames 2.5 mm apart, as files
        // written before functional groups do.
        DicomOptions o;
        o.position = "1\\2\\3";
        o.extra = {{0x0018, 0x0088, "DS", "2.5"}, {0x0028, 0x0008, "IS", "3"}};
        QByteArray bytes = dicom(o);
        // The flat frame of the helper, twice more.
        const qsizetype pixels = bytes.size() - 4 * 3 * 2;
        put<quint32>(bytes, pixels - 4, 4 * 3 * 2 * 3);
        for (quint16 value : {1, 2}) {
            for (int i = 0; i < 12; ++i)
                bytes += word(value);
        }
        QVERIFY(write(dir.path() + "/frames.dcm", bytes));
        const LoadResult result = loadScan(dir.path() + "/frames.dcm");
        QVERIFY2(result.volume, qPrintable(result.error + " " + result.detail));
        const Volume &v = *result.volume;
        QCOMPARE(QList<int>({v.nx, v.ny, v.nz, v.nt}), QList<int>({4, 3, 3, 1}));
        QCOMPARE(v.sz, 2.5);
        QCOMPARE(QList<double>({v.origin[0], v.origin[1], v.origin[2]}), QList<double>({1, 2, 3}));
        QCOMPARE(v.at(0, 0, 0), 10.0f);
        QCOMPARE(v.at(0, 0, 2), 14.0f);
    }

    void slicesLyingSeveralWaysAreSeveralSeries() {
        // A localizer: two slices in each of three planes, frames of one
        // file and separate files alike.
        const QList<std::pair<QByteArray, QList<QByteArray>>> planes = {
            {"1\\0\\0\\0\\1\\0", {"0\\0\\0", "0\\0\\5"}},
            {"1\\0\\0\\0\\0\\-1", {"0\\0\\0", "0\\-5\\0"}},
            {"0\\1\\0\\0\\0\\-1", {"0\\0\\0", "-5\\0\\0"}}};
        auto check = [](const LoadResult &result) {
            QVERIFY2(result.volume, qPrintable(result.error + " " + result.detail));
            QCOMPARE(result.series.size(), 3);
            QCOMPARE(result.series[0].id, QString("1.2.3"));
            QCOMPARE(result.series[1].id, QString("1.2.3#2"));
            QCOMPARE(result.series[2].id, QString("1.2.3#3"));
            // Axial, coronal, sagittal, in the order they were taken; told
            // apart by plane alone.
            QCOMPARE(QList<int>({result.series[0].plane, result.series[1].plane, result.series[2].plane}),
                     QList<int>({0, 1, 2}));
            for (const SeriesInfo &info : result.series) {
                QCOMPARE(info.part, 0);
                QCOMPARE(info.images, 2);
            }
        };
        QTemporaryDir frames;
        EnhancedOptions o;
        for (const auto &[orientation, positions] : planes) {
            for (const QByteArray &position : positions) {
                EnhancedFrame f;
                f.position = position;
                f.orientation = orientation;
                f.value = quint16(o.frames.size() * 10);
                o.frames << f;
            }
        }
        QVERIFY(write(frames.path() + "/localizer.dcm", enhanced(o)));
        LoadResult result = loadScan(frames.path() + "/localizer.dcm");
        check(result);
        QCOMPARE(QList<int>({result.volume->nx, result.volume->ny, result.volume->nz}), QList<int>({4, 3, 2}));
        QCOMPARE(result.volume->sz, 5.0);
        // The sagittal part on its own grid: slices from the right, at left
        // -5, then 0.
        result = loadScan(frames.path() + "/localizer.dcm", "1.2.3#3");
        QVERIFY2(result.volume, qPrintable(result.error));
        const Volume &sagittal = *result.volume;
        QCOMPARE(QList<int>({sagittal.nx, sagittal.ny, sagittal.nz}), QList<int>({2, 4, 3}));
        QCOMPARE(sagittal.sx, 5.0);
        QCOMPARE(sagittal.origin[0], -5.0);
        QCOMPARE(sagittal.at(0, 0, 2), 50.0f);
        QCOMPARE(sagittal.at(1, 0, 2), 40.0f);

        // Separate files, named against the order they were taken in: the
        // ids hang on the images' numbers, so every file opens its own
        // part, under the same id whichever file is opened.
        QTemporaryDir files;
        DicomOptions d;
        int instance = 0;
        for (const auto &[orientation, positions] : planes) {
            for (const QByteArray &position : positions) {
                d.orientation = orientation;
                d.position = position;
                d.instance = ++instance;
                QVERIFY(write(files.path() + QString("/%1.dcm").arg(char('z' - instance)), dicom(d)));
            }
        }
        result = loadScan(files.path());
        check(result);
        for (int i = 1; i <= 6; ++i) {
            const LoadResult one = loadScan(files.path() + QString("/%1.dcm").arg(char('z' - i)));
            QVERIFY2(one.volume, qPrintable(one.error));
            QCOMPARE(one.seriesId, i <= 2 ? QString("1.2.3") : QString("1.2.3#%1").arg((i + 1) / 2));
            QCOMPARE(one.series.size(), 3);
            for (int k = 0; k < 3; ++k)
                QCOMPARE(one.series[k].id, result.series[k].id);
        }
    }

    void unevenlySpacedSlicesAreCutIntoEvenParts() {
        QTemporaryDir dir;
        auto frame = [](double z, quint16 value = 0) {
            EnhancedFrame f;
            f.position = "0\\0\\" + QByteArray::number(z);
            f.value = value;
            return f;
        };
        auto load = [&](const QList<EnhancedFrame> &frames, const QString &series = {}) {
            EnhancedOptions o;
            o.frames = frames;
            write(dir.path() + "/scan.dcm", enhanced(o));
            return loadScan(dir.path() + "/scan.dcm", series);
        };
        // Two parallel slabs 4 mm apart within, far apart between.
        LoadResult result = load({frame(30, 3), frame(0, 0), frame(34, 4), frame(4, 1), frame(38, 5), frame(8, 2)});
        QVERIFY2(result.volume, qPrintable(result.error + " " + result.detail));
        QCOMPARE(result.series.size(), 2);
        QCOMPARE(QList<int>({result.series[0].plane, result.series[0].part, result.series[1].part}), QList<int>({-1, 1, 2}));
        QCOMPARE(result.volume->nz, 3);
        QCOMPARE(result.volume->sz, 4.0);
        result = load({frame(30, 3), frame(0, 0), frame(34, 4), frame(4, 1), frame(38, 5), frame(8, 2)}, "1.2.3#2");
        QVERIFY2(result.volume, qPrintable(result.error));
        QCOMPARE(result.volume->nz, 3);
        QCOMPARE(result.volume->sz, 4.0);
        // The slab whose frame comes first in the file is the first part.
        QCOMPARE(result.volume->origin[2], 0.0);
        QCOMPARE(result.volume->at(0, 0, 2), 2.0f);

        // A slice missing: the slices on either side of the gap, each part
        // at its own spacing, never one stack 4 mm apart.
        result = load({frame(0), frame(4), frame(12), frame(16), frame(20)});
        QVERIFY2(result.volume, qPrintable(result.error));
        QCOMPARE(result.series.size(), 2);
        QCOMPARE(result.volume->nz, 2);
        result = load({frame(0), frame(4), frame(12), frame(16), frame(20)}, "1.2.3#2");
        QCOMPARE(result.volume->nz, 3);
        QCOMPARE(result.volume->origin[2], 12.0);

        // A folder opens the largest part; a file, the part it is in.
        QTemporaryDir folder;
        DicomOptions d;
        const QList<double> places = {0, 4, 30, 33, 36, 39, 42};
        for (int i = 0; i < places.size(); ++i) {
            d.position = "0\\0\\" + QByteArray::number(places[i]);
            d.instance = i + 1;
            QVERIFY(write(folder.path() + QString("/%1.dcm").arg(i), dicom(d)));
        }
        result = loadScan(folder.path());
        QVERIFY2(result.volume, qPrintable(result.error));
        QCOMPARE(result.seriesId, QString("1.2.3#2"));
        QCOMPARE(QList<int>({result.volume->nz, result.series[0].images, result.series[1].images}), QList<int>({5, 2, 5}));
        QCOMPARE(result.volume->sz, 3.0);
        result = loadScan(folder.path() + "/1.dcm");
        QCOMPARE(result.seriesId, QString("1.2.3"));
        QCOMPARE(result.volume->nz, 2);

        // No sensible stack at all: said so.
        result = load({frame(0), frame(1), frame(3), frame(6), frame(10)});
        QVERIFY(!result.volume);
        QCOMPARE(result.error, QString("unsupported"));
        QCOMPARE(result.detail, QString("unevenly spaced DICOM"));
    }

    void aCopyOfAnImageIsTakenOnce() {
        QTemporaryDir dir;
        DicomOptions o;
        for (int i = 0; i < 3; ++i) {
            o.position = "0\\0\\" + QByteArray::number(i * 4);
            o.instance = i + 1;
            o.extra = {{0x0008, 0x0018, "UI", "1.2.3.4." + QByteArray::number(i)}};
            QVERIFY(write(dir.path() + QString("/%1.dcm").arg(i), dicom(o)));
        }
        // The middle image again, under another name.
        QVERIFY(QFile::copy(dir.path() + "/1.dcm", dir.path() + "/copy of 1.dcm"));
        LoadResult result = loadScan(dir.path());
        QVERIFY2(result.volume, qPrintable(result.error + " " + result.detail));
        QCOMPARE(QList<int>({result.volume->nz, result.volume->nt}), QList<int>({3, 1}));
        QCOMPARE(result.series[0].images, 3);
        result = loadScan(dir.path() + "/copy of 1.dcm");
        QVERIFY2(result.volume, qPrintable(result.error));
        QCOMPARE(result.volume->nz, 3);

        // Without the ids, nothing is taken for a copy: two images at every
        // place are two volumes.
        QTemporaryDir bare;
        o.extra.clear();
        for (int i = 0; i < 6; ++i) {
            o.position = "0\\0\\" + QByteArray::number(i % 3 * 4);
            o.instance = i + 1;
            QVERIFY(write(bare.path() + QString("/%1.dcm").arg(i), dicom(o)));
        }
        result = loadScan(bare.path());
        QVERIFY2(result.volume, qPrintable(result.error));
        QCOMPARE(QList<int>({result.volume->nz, result.volume->nt}), QList<int>({3, 2}));
    }

    void aTimeSeriesStoppedShortKeepsItsWholeVolumes() {
        // Three positions and three volumes, numbered by acquisition, with
        // the last volume stopped after its first slice.
        auto write3 = [](const QString &folder, const QList<std::pair<int, int>> &skip) {
            DicomOptions o;
            int instance = 0;
            for (int time = 0; time < 3; ++time) {
                for (int position = 0; position < 3; ++position) {
                    ++instance;
                    if (skip.contains(std::make_pair(time, position)))
                        continue;
                    o.position = "0\\0\\" + QByteArray::number(position * 4);
                    o.instance = instance;
                    o.value = quint16(100 * time + position);
                    o.extra = {{0x0020, 0x0012, "IS", QByteArray::number(time + 1)}};
                    write(folder + QString("/%1.dcm").arg(instance), dicom(o));
                }
            }
        };
        QTemporaryDir stopped;
        write3(stopped.path(), {{2, 1}, {2, 2}});
        LoadResult result = loadScan(stopped.path());
        QVERIFY2(result.volume, qPrintable(result.error + " " + result.detail));
        QCOMPARE(QList<int>({result.volume->nz, result.volume->nt}), QList<int>({3, 2}));
        QCOMPARE(result.volume->at(0, 0, 2, 1), 2.0f * 102 + 10);
        // Said, not left out silently.
        QCOMPARE(detailMap(*result.volume)["left-out"], QString("1"));

        // An image missing from a volume before the last is no such thing.
        QTemporaryDir holed;
        write3(holed.path(), {{1, 1}});
        result = loadScan(holed.path());
        QVERIFY(!result.volume);
        QCOMPARE(result.detail, QString("uneven multi-volume DICOM"));
    }

    void aHeaderClaimingBillionsOfFramesIsReportedNotAllocated() {
        QTemporaryDir dir;
        for (const QByteArray &syntax : {QByteArray("1.2.840.10008.1.2.1"), QByteArray("1.2.840.10008.1.2.5")}) {
            DicomOptions o;
            o.syntax = syntax;
            o.extra = {{0x0028, 0x0008, "IS", "2000000000"}};
            if (syntax.endsWith(".5")) {
                o.columns = o.rows = 16;
                o.packed = rle();
            }
            QVERIFY(write(dir.path() + "/huge.dcm", dicom(o)));
            QElapsedTimer timer;
            timer.start();
            const LoadResult result = loadScan(dir.path() + "/huge.dcm");
            QVERIFY(!result.volume);
            QCOMPARE(result.error, QString("truncated"));
            QVERIFY(timer.elapsed() < 5000);
        }
    }


    void niftiDetailsAreReadable() {
        QTemporaryDir dir;
        // Two volumes 2.5 seconds apart, in a file that says it is in seconds.
        QByteArray bytes = nifti(true);
        put<qint16>(bytes, 40, 4);
        put<qint16>(bytes, 48, 2);
        bytes.append(48, '\0');
        putFloat(bytes, 92, 2.5f);
        bytes[123] = char(2 | 8);
        QVERIFY(write(dir.path() + "/series.nii", bytes));
        LoadResult result = loadScan(dir.path() + "/series.nii");
        QVERIFY2(result.volume, qPrintable(result.error));
        QCOMPARE(detailKeys(*result.volume), QStringList({"description", "tr", "data-type", "space"}));
        QMap<QString, QString> details = detailMap(*result.volume);
        QCOMPARE(details["description"], QString("T1 phantom"));
        QCOMPARE(details["tr"], QString("2500"));
        QCOMPARE(details["data-type"], QString("int16"));
        QCOMPARE(details["space"], QString("scanner"));

        // In milliseconds; and a single volume has no repetition time.
        bytes[123] = char(2 | 16);
        QVERIFY(write(dir.path() + "/series.nii", bytes));
        QCOMPARE(detailMap(*loadScan(dir.path() + "/series.nii").volume)["tr"], QString("2.5"));
        QVERIFY(write(dir.path() + "/one.nii", nifti(true)));
        QVERIFY(!detailMap(*loadScan(dir.path() + "/one.nii").volume).contains("tr"));
    }

    void ellipseStatsMeasureEachPlane() {
        // Voxels of 1 by 2 by 3 mm holding x + 10y + 100z, and 1000 more in
        // the second volume.
        const Volume v = grid(5, 4, 3, 1, 2, 3, 2);

        // Axial slice 1: a circle of one pixel's radius around the centre
        // of pixel (2, 1) holds it and its four neighbours.
        scan::RegionStats s = scan::ellipseStats(v, 0, 1, 0, 2.5, 1.5, 1, 1);
        QCOMPARE(s.count, qsizetype(5));
        QCOMPARE(s.mean, 112.0);
        QCOMPARE(s.min, 102.0);
        QCOMPARE(s.max, 122.0);
        QCOMPARE(s.sd, std::sqrt(202.0 / 4));
        QCOMPARE(s.area, M_PI * 2);
        QCOMPARE(scan::ellipseStats(v, 0, 1, 1, 2.5, 1.5, 1, 1).mean, 1112.0);

        // Coronal slice y = 2: row 0 is the top, z = 2. The neighbour above
        // falls off the slice.
        s = scan::ellipseStats(v, 1, 2, 0, 2.5, 0.5, 1, 1);
        QCOMPARE(s.count, qsizetype(4));
        QCOMPARE(s.min, 122.0);
        QCOMPARE(s.max, 223.0);
        QCOMPARE(s.mean, (222.0 + 221 + 223 + 122) / 4);
        QCOMPARE(s.area, M_PI * 3);

        // Sagittal slice x = 4, columns along y: an ellipse half a pixel
        // across and one down takes the pixel and the one above it.
        s = scan::ellipseStats(v, 2, 4, 0, 0.5, 2.5, 0.5, 1);
        QCOMPARE(s.count, qsizetype(2));
        QCOMPARE(s.mean, 54.0);
        QCOMPARE(s.sd, std::sqrt(2 * 50.0 * 50.0));
        QCOMPARE(s.area, M_PI * 0.5 * 2 * 3);

        // A voxel that isn't a number is left out; one voxel has no spread.
        Volume holes = v;
        holes.voxels[(1 * 4 + 1) * 5 + 1] = NAN;
        s = scan::ellipseStats(holes, 0, 1, 0, 1.5, 1.5, 0.4, 0.4);
        QCOMPARE(s.count, qsizetype(0));
        QCOMPARE(s.mean, 0.0);
        s = scan::ellipseStats(holes, 0, 1, 0, 2.5, 1.5, 0.4, 0.4);
        QCOMPARE(s.count, qsizetype(1));
        QCOMPARE(s.sd, 0.0);

        // Off the slice, or on no slice at all: nothing.
        QCOMPARE(scan::ellipseStats(v, 0, 1, 0, -10, -10, 2, 2).count, qsizetype(0));
        QCOMPARE(scan::ellipseStats(v, 0, 9, 0, 2.5, 1.5, 1, 1).count, qsizetype(0));
    }

    void anglesAndDistancesAreInMillimeters() {
        const Volume v = grid(5, 4, 3, 1, 2, 3);
        QCOMPARE(scan::distance(v, 0, {0, 0}, {3, 2}), 5.0);
        QCOMPARE(scan::distance(v, 1, {0, 0}, {0, 1}), 3.0);
        QCOMPARE(scan::distance(v, 2, {1, 0}, {0, 0}), 2.0);
        QCOMPARE(scan::angle(v, 0, {1, 0}, {0, 0}, {0, 1}), 90.0);
        // 45 degrees in pixels, but a pixel is twice as tall as it is wide.
        QCOMPARE(scan::angle(v, 0, {1, 0}, {0, 0}, {1, 1}), std::atan2(2.0, 1.0) * 180 / M_PI);
        QCOMPARE(scan::angle(v, 0, {-1, 0}, {0, 0}, {2, 0}), 180.0);
        QCOMPARE(scan::angle(v, 0, {0, 0}, {0, 0}, {2, 0}), 0.0);
    }

    void resampleLinesUpTwoScans() {
        Volume fixed = grid(5, 4, 3, 1, 2, 3);
        fixed.located = true;
        fixed.origin[0] = -10, fixed.origin[1] = 5, fixed.origin[2] = 0;
        fixed.details = {{"modality", "MR"}};

        // The same grid: the same voxels.
        Volume moving = grid(5, 4, 3, 1, 2, 3, 2);
        moving.located = true;
        std::copy_n(fixed.origin, 3, moving.origin);
        moving.description = "FLAIR";
        moving.details = {{"tr", "9000"}};
        auto same = scan::resample(moving, fixed);
        QCOMPARE(same->voxels, fixed.voxels);
        QCOMPARE(same->nt, 1);
        QCOMPARE(same->description, QString("FLAIR"));
        QCOMPARE(same->details.size(), 1);
        QCOMPARE(same->details[0].key, QString("tr"));
        QCOMPARE(QList<double>({same->origin[0], same->origin[1], same->origin[2]}), QList<double>({-10, 5, 0}));
        // Its second volume, and a volume past the last is the last.
        QCOMPARE(scan::resample(moving, fixed, 1)->at(1, 1, 1), 1111.0f);
        QCOMPARE(scan::resample(moving, fixed, 7)->at(1, 1, 1), 1111.0f);
        QCOMPARE(same->min, 0.0f);
        QCOMPARE(same->max, 234.0f);

        // Moved 2 voxels to the left and one slice down: fixed voxel (x, y, z)
        // shows the moving one at (x - 2, y, z + 1), and no value at all
        // where there is none.
        moving.origin[0] = fixed.origin[0] + 2;
        moving.origin[2] = fixed.origin[2] - 3;
        auto shifted = scan::resample(moving, fixed);
        QCOMPARE(shifted->at(2, 1, 0), moving.at(0, 1, 1));
        QCOMPARE(shifted->at(4, 3, 1), moving.at(2, 3, 2));
        QVERIFY(std::isnan(shifted->at(1, 1, 0)));
        QVERIFY(std::isnan(shifted->at(2, 1, 2)));
        // The range is of what it covers.
        QCOMPARE(shifted->min, moving.at(0, 0, 1));
        QCOMPARE(shifted->max, moving.at(2, 3, 2));

        // Voxels twice as wide: every other fixed voxel falls between two.
        Volume wide = grid(3, 4, 3, 2, 2, 3);
        wide.located = true;
        std::copy_n(fixed.origin, 3, wide.origin);
        auto between = scan::resample(wide, fixed);
        QCOMPARE(between->at(1, 2, 1), wide.at(0, 2, 1) + 0.5f);
        QCOMPARE(between->at(4, 2, 1), wide.at(2, 2, 1));

        // Not placed: the centres meet. A 3 by 2 by 1 scan sits in the middle.
        Volume small = grid(3, 2, 1, 1, 2, 3);
        auto centred = scan::resample(small, fixed);
        QCOMPARE(centred->at(1, 1, 1), small.at(0, 0, 0));
        QCOMPARE(centred->at(3, 2, 1), small.at(2, 1, 0));
        QVERIFY(std::isnan(centred->at(0, 1, 1)));
        QVERIFY(std::isnan(centred->at(1, 1, 0)));
    }

    void commandsGiveOriginDetailsAndStats() {
        QTemporaryDir dir;
        QByteArray bytes = nifti(false);
        putQform(bytes, 5, 6, 7);
        QVERIFY(write(dir.path() + "/scan.nii", bytes));
        QVERIFY(write(dir.path() + "/bare.nii", nifti(false)));

        QByteArray out, errors;
        QCOMPARE(runOmari({"info", dir.path() + "/scan.nii", "--json"}, &out), 0);
        QJsonObject info = QJsonDocument::fromJson(out).object();
        QCOMPARE(info["origin_mm"].toArray(), QJsonArray({-8.0, -10.0, 7.0}));
        QCOMPARE(info["details"].toObject()["data-type"].toString(), QString("int16"));
        QCOMPARE(info["details"].toObject()["description"].toString(), QString("T1 phantom"));
        QCOMPARE(runOmari({"info", dir.path() + "/bare.nii", "--json"}, &out), 0);
        info = QJsonDocument::fromJson(out).object();
        QVERIFY(info["origin_mm"].isNull());
        QCOMPARE(runOmari({"info", dir.path() + "/scan.nii"}, &out), 0);
        QVERIFY2(out.contains("\ndata-type: int16\n"), out.constData());
        QVERIFY2(out.contains("First voxel at -8, -10, 7 mm"), out.constData());

        // The same numbers the window gets, for the slice counted from 1.
        QCOMPARE(runOmari({"stats", dir.path() + "/scan.nii", "--plane", "coronal", "--slice", "2", "--center",
                           "2,1", "--radius", "1.5,1", "--json"},
                          &out),
                 0);
        const QJsonObject stats = QJsonDocument::fromJson(out).object();
        const scan::RegionStats expected = scan::ellipseStats(*loadScan(dir.path() + "/scan.nii").volume, 1, 1, 0, 2, 1, 1.5, 1);
        QVERIFY(expected.count > 0);
        QCOMPARE(stats["count"].toInt(), int(expected.count));
        QCOMPARE(stats["mean"].toDouble(), expected.mean);
        QCOMPARE(stats["sd"].toDouble(), expected.sd);
        QCOMPARE(stats["area_mm2"].toDouble(), expected.area);
        QCOMPARE(stats["radius"].toArray(), QJsonArray({1.5, 1.0}));
        QCOMPARE(runOmari({"stats", dir.path() + "/scan.nii", "--center", "2,1", "--radius", "1"}, &out), 0);
        QVERIFY2(out.contains("voxels on axial slice 2"), out.constData());

        QCOMPARE(runOmari({"stats", dir.path() + "/scan.nii", "--radius", "1"}, &out, &errors), 1);
        QVERIFY2(errors.contains("--center"), errors.constData());
        QCOMPARE(runOmari({"stats", dir.path() + "/scan.nii", "--center", "1,1", "--radius", "1", "--slice", "9"}, &out, &errors), 1);
        QVERIFY2(errors.contains("--slice is 1 to 2"), errors.constData());
    }

    void backendWalksTheScan() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/scan.nii", nifti(true)));
        Backend backend;
        QVERIFY(!backend.loaded());
        backend.openPath(dir.path() + "/scan.nii");
        QVERIFY(backend.loading());
        QTRY_VERIFY(backend.loaded());
        QVERIFY(!backend.loading());
        QCOMPARE(backend.fileName(), QString("scan.nii"));

        // It opens on the middle axial slice.
        QCOMPARE(backend.plane(), 0);
        QCOMPARE(backend.sliceCount(), 2);
        QCOMPARE(backend.slice(), 1);
        QCOMPARE(backend.image().size(), QSize(4, 3));
        // 4 voxels of 1 mm across, 3 of 2 mm down.
        QCOMPARE(backend.aspect(), 4.0 / 6.0);
        QCOMPARE(backend.leftEdge() + backend.rightEdge() + backend.topEdge() + backend.bottomEdge(), QString("RLAP"));

        // Steps stop at the ends; playing starts over.
        backend.step(5);
        QCOMPARE(backend.slice(), 1);
        backend.step(-5);
        QCOMPARE(backend.slice(), 0);
        backend.advance();
        backend.advance();
        QCOMPARE(backend.slice(), 0);

        backend.setPlane(1);
        QCOMPARE(backend.sliceCount(), 3);
        QCOMPARE(backend.image().size(), QSize(4, 2));
        QCOMPARE(backend.topEdge(), QString("S"));
        // The head is up: the top row of a coronal slice is the last z.
        backend.setPlane(2);
        QCOMPARE(backend.sliceCount(), 4);
        QCOMPARE(backend.image().size(), QSize(3, 2));
        QCOMPARE(backend.leftEdge(), QString("A"));
        // Each plane remembers its own slice.
        backend.setPlane(0);
        QCOMPARE(backend.slice(), 0);
    }

    void backendWindowsTheIntensities() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/scan.nii", nifti(true)));
        Backend backend;
        backend.openPath(dir.path() + "/scan.nii");
        QTRY_VERIFY(backend.loaded());
        backend.setSlice(0);

        // Voxel values run 0 to 23, and the first slice shows 11 down to 0.
        const double width = backend.windowWidth();
        const double level = backend.windowLevel();
        const int before = qGray(backend.image().pixel(1, 1));
        backend.brighten(0.25);
        QVERIFY(qGray(backend.image().pixel(1, 1)) > before);
        QCOMPARE(backend.windowLevel(), level - 0.25 * width);
        backend.sharpen(2);
        QCOMPARE(backend.windowWidth(), width / 2);
        backend.resetWindow();
        QCOMPARE(backend.windowWidth(), width);
        QCOMPARE(qGray(backend.image().pixel(1, 1)), before);
        // The brightest voxel of the slice is brighter than its darkest.
        QVERIFY(qGray(backend.image().pixel(0, 0)) > qGray(backend.image().pixel(3, 2)));
    }

    void backendStepsThroughVolumesAndSeries() {
        QTemporaryDir dir;
        QByteArray bytes = nifti(false);
        put<qint16>(bytes, 40, 4);
        put<qint16>(bytes, 48, 2);
        for (qint16 i = 0; i < 24; ++i) {
            bytes.append(2, '\0');
            put<qint16>(bytes, bytes.size() - 2, qint16(100 + i));
        }
        QVERIFY(write(dir.path() + "/series.nii", bytes));
        Backend backend;
        backend.openPath(dir.path() + "/series.nii");
        QTRY_VERIFY(backend.loaded());
        QCOMPARE(backend.volumeCount(), 2);
        QCOMPARE(backend.series().size(), 0);
        backend.setSlice(0);
        QCOMPARE(backend.probe(1, 0).value("value").toDouble(), 1.0);
        backend.setVolume(5);
        QCOMPARE(backend.volume(), 1);
        QCOMPARE(backend.probe(1, 0).value("value").toDouble(), 101.0);

        // A study of two series: the other one opens by its place in the list.
        QDir(dir.path()).mkdir("study");
        DicomOptions o;
        o.series = "1.1"; o.seriesNumber = 1; o.description = "T1"; o.value = 5;
        QVERIFY(write(dir.path() + "/study/a.dcm", dicom(o)));
        QVERIFY(write(dir.path() + "/study/b.dcm", [&] { o.position = "0\\0\\4"; return dicom(o); }()));
        o.series = "2.2"; o.seriesNumber = 2; o.description = ""; o.value = 9;
        QVERIFY(write(dir.path() + "/study/c.dcm", dicom(o)));
        backend.openPath(dir.path() + "/study/");
        QTRY_COMPARE(backend.fileName(), QString("study"));
        QCOMPARE(backend.series().size(), 2);
        QCOMPARE(backend.seriesIndex(), 0);
        QCOMPARE(backend.depth(), 2);
        QCOMPARE(backend.volume(), 0);
        backend.chooseSeries(1);
        QTRY_COMPARE(backend.seriesIndex(), 1);
        QCOMPARE(backend.depth(), 1);
        QCOMPARE(backend.fileName(), QString("study"));
        QCOMPARE(backend.probe(0, 0).value("value").toDouble(), 28.0);
    }

    void backendProbesAndMeasures() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/scan.nii", nifti(true)));
        Backend backend;
        backend.openPath(dir.path() + "/scan.nii");
        QTRY_VERIFY(backend.loaded());
        backend.setSlice(0);

        // A point of the slice names its voxel, whichever plane it is cut in.
        QVariantMap at = backend.probe(3.5, 2.5);
        QCOMPARE(QList<int>({at["x"].toInt(), at["y"].toInt(), at["z"].toInt()}), QList<int>({3, 2, 0}));
        QCOMPARE(at["value"].toDouble(), 0.0);
        QVERIFY(backend.probe(4, 0).isEmpty());
        QVERIFY(backend.probe(-0.5, 0).isEmpty());
        backend.setPlane(2);
        backend.setSlice(3);
        // Sagittal: across is y, and the top row is the highest z.
        at = backend.probe(2, 0);
        QCOMPARE(QList<int>({at["x"].toInt(), at["y"].toInt(), at["z"].toInt()}), QList<int>({3, 2, 1}));
        QCOMPARE(at["value"].toDouble(), 12.0);

        // Voxels are 1 by 2 by 3 mm: a ruler measures in the patient, not in
        // pixels.
        Measurements &m = *backend.measurements();
        auto ruler = [&](int plane, QPointF a, QPointF b) {
            const int index = m.add("ruler", plane, 0, {a, b});
            return m.items().value(index).toMap().value("length").toDouble();
        };
        QCOMPARE(ruler(0, {0, 0}, {3, 0}), 3.0);
        QCOMPARE(ruler(0, {0, 0}, {0, 2}), 4.0);
        QCOMPARE(ruler(0, {0, 0}, {3, 2}), 5.0);
        QCOMPARE(ruler(1, {0, 0}, {0, 1}), 3.0);
    }

    void aSliceIsSavedWithSquarePixels() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/scan.nii.gz", gzip(nifti(true))));
        FakePicker picker;
        Backend backend(&picker);
        backend.openPath(dir.path() + "/scan.nii.gz");
        QTRY_VERIFY(backend.loaded());

        // The dialog opens on a name that says what the picture is.
        backend.exportSlice();
        QCOMPARE(picker.offered.fileName(), QString("scan-axial-002.png"));

        // The user moves on before the portal replies.
        const QRgb firstPixel = backend.image().pixel(0, 0);
        backend.setPlane(2);
        QSignalSpy saved(&backend, &Backend::saved);
        emit picker.saveSelected(QUrl::fromLocalFile(dir.path() + "/slice.png"));
        // The portal callback schedules the write and returns to the window.
        QVERIFY(saved.isEmpty());
        QTRY_COMPARE(saved.size(), 1);
        QCOMPARE(saved[0][0].toString(), QString("slice.png"));
        // 4 by 3 voxels of 1 by 2 mm: twice as tall once the pixels are square.
        const QImage image(dir.path() + "/slice.png");
        QCOMPARE(image.size(), QSize(4, 6));
        QCOMPARE(qGray(image.pixel(0, 0)), qGray(firstPixel));

        // A place that can't be written says so, and writes nothing.
        backend.exportSlice();
        emit picker.saveSelected(QUrl::fromLocalFile(dir.path() + "/no/such/folder/slice.png"));
        QTRY_COMPARE(backend.error(), QString("save"));
        QCOMPARE(saved.size(), 1);
        QCOMPARE(backend.errorDetail(), QString("slice.png"));
    }

    void aFinishedExportKeepsAnUnrelatedErrorVisible() {
        Shown shown(nifti(true));
        QVERIFY(shown.ready());
        QSignalSpy saved(&shown.backend, &Backend::saved);
        shown.backend.exportSlice();
        emit shown.picker.saveSelected(QUrl::fromLocalFile(shown.dir.filePath("slice.png")));
        // A later operation reports an error before the window gets the
        // write result. The Saved notice must leave that message in place.
        emit shown.picker.failed("Could not open the scan picker");
        QTRY_COMPARE(saved.size(), 1);
        QCOMPARE(shown.backend.error(), QString("picker"));
        QCOMPARE(shown.backend.errorDetail(), QString("Could not open the scan picker"));
        QCOMPARE(shown.text("error"), shown.backend.errorDetail());
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void closingWaitsForEveryExportAndStaysOnFailure() {
        const bool quits = QGuiApplication::quitOnLastWindowClosed();
        QGuiApplication::setQuitOnLastWindowClosed(false);
        const auto restore = qScopeGuard([quits] { QGuiApplication::setQuitOnLastWindowClosed(quits); });
        Shown shown(nifti(true));
        QVERIFY(shown.ready());
        auto save = [&](const QString &name) {
            shown.backend.exportSlice();
            emit shown.picker.saveSelected(QUrl::fromLocalFile(shown.dir.filePath(name)));
        };
        QSignalSpy saved(&shown.backend, &Backend::saved);
        save("missing/first.png");
        save("second.png");
        shown.window->close();
        QVERIFY(shown.window->isVisible());
        QTRY_COMPARE(saved.size(), 1);
        QCOMPARE(shown.text("error"), QString("Couldn't save first.png."));
        QVERIFY(shown.window->isVisible());
        QVERIFY(!QImage(shown.dir.filePath("second.png")).isNull());

        // Retrying successfully allows the requested close to complete.
        save("first.png");
        shown.window->close();
        QVERIFY(shown.window->isVisible());
        QCOMPARE(shown.text("error"), QString("Saving the picture. Omari closes when it's done."));
        // Another notice doesn't take its place while the window waits.
        QVERIFY(QMetaObject::invokeMethod(shown.window, "tell", Q_ARG(QVariant, QString("Something else"))));
        QCOMPARE(shown.text("error"), QString("Saving the picture. Omari closes when it's done."));
        QTRY_VERIFY(!shown.window->isVisible());
        QCOMPARE(saved.size(), 2);
        QVERIFY(shown.backend.error().isEmpty());
        QVERIFY(!QImage(shown.dir.filePath("first.png")).isNull());
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void aPictureCannotReplaceAScan() {
        QTemporaryDir dir;
        const QByteArray bytes = nifti(true);
        const QString scan = dir.filePath("scan.nii");
        const QString odd = dir.filePath("scan.png");
        const QString link = dir.filePath("picture.png");
        QVERIFY(write(scan, bytes));
        QVERIFY(write(odd, bytes));
        QVERIFY(QFile::link(scan, link));
        FakePicker picker;
        Backend backend(&picker);
        backend.openPath(scan);
        QTRY_VERIFY(backend.loaded());
        QSignalSpy saved(&backend, &Backend::saved);
        for (const QString &path : {scan, link, odd}) {
            backend.dismissError();
            backend.exportSlice();
            emit picker.saveSelected(QUrl::fromLocalFile(path));
            QTRY_COMPARE(backend.error(), QString("save"));
            QVERIFY(saved.isEmpty());
            QFile file(path);
            QVERIFY(file.open(QIODevice::ReadOnly));
            QCOMPARE(file.readAll(), bytes);
        }
        // An existing PNG can still be replaced.
        const QString output = dir.filePath("output.PNG");
        QVERIFY(backend.saveSlice(output));
        backend.setPlane(2);
        QVERIFY(backend.saveSlice(output));
        QCOMPARE(QImage(output).size(), QSize(3, 3));
    }

    void skillInstallationIsExplicitAndRespectsExistingLinks() {
        QTemporaryDir home;
        QVERIFY(home.isValid());
        const QString file = home.filePath(".agents/skills/omari/SKILL.md");
        const QString link = home.filePath(".claude/skills/omari");
        QByteArray out, errors;
        auto run = [&](const QStringList &args) {
            return runOmari(QStringList{"skill"} + args, &out, &errors, home.path());
        };
        QCOMPARE(run({"install", "--help"}), 0);
        QVERIFY(out.contains("omari skill [install]"));
        QCOMPARE(run({"install", "extra"}), 1);
        QVERIFY(!errors.isEmpty());
        QCOMPARE(run({"--json"}), 0);
        const QString text = QJsonDocument::fromJson(out).object()["skill"].toString();
        QVERIFY(text.contains("name: omari"));
        QVERIFY(!QFile::exists(file));

        QCOMPARE(run({"install", "--json"}), 0);
        const auto installed = QJsonDocument::fromJson(out).object();
        QCOMPARE(installed["file"].toString(), file);
        QVERIFY(installed["link"].isNull());
        QFile skill(file);
        QVERIFY(skill.open(QIODevice::ReadOnly));
        QCOMPARE(skill.readAll(), text.toUtf8());
        skill.close();
        QVERIFY(QDir().mkpath(home.filePath(".claude")));
        for (int i = 0; i < 2; ++i) {
            QCOMPARE(run({"--json", "install"}), 0);
            QCOMPARE(QJsonDocument::fromJson(out).object()["link"].toString(), link);
            QCOMPARE(QFileInfo(link).symLinkTarget(), QFileInfo(file).absolutePath());
        }

        // A link managed by the user is left untouched, even when broken.
        const QString other = home.filePath("other");
        QVERIFY(QFile::remove(link));
        QVERIFY(QFile::link(other, link));
        QVERIFY(write(file, "keep"));
        QCOMPARE(run({"install"}), 1);
        QCOMPARE(QFileInfo(link).symLinkTarget(), other);
        QVERIFY(skill.open(QIODevice::ReadOnly));
        QCOMPARE(skill.readAll(), QByteArray("keep"));
        skill.close();
        QVERIFY(QFile::remove(link));
        QVERIFY(QFile::remove(file));
        QVERIFY(QFile::link(other, file));
        QCOMPARE(run({"install"}), 1);
        QVERIFY(!QFile::exists(other));
    }

    void skillInstallationSharesTheSkillsFolderWithClaude() {
        QTemporaryDir home;
        QVERIFY(home.isValid());
        const QString skills = home.filePath(".agents/skills");
        const QString shared = home.filePath(".claude/skills");
        const QString file = skills + "/omari/SKILL.md";
        QVERIFY(QDir().mkpath(home.filePath(".claude")));
        // The shared folder doesn't exist until the first install.
        QVERIFY(QFile::link("../.agents/skills", shared));
        QByteArray out, errors;
        for (int i = 0; i < 2; ++i) {
            if (i)
                QVERIFY(write(file, "old version"));
            QCOMPARE(runOmari({"skill", "install", "--json"}, &out, &errors, home.path()), 0);
            const auto result = QJsonDocument::fromJson(out).object();
            QCOMPARE(result["file"].toString(), file);
            QCOMPARE(result["link"].toString(), shared + "/omari");
            QCOMPARE(QFileInfo(shared).symLinkTarget(), skills);
            QVERIFY(!QFileInfo(shared + "/omari").isSymLink());
            QFile skill(shared + "/omari/SKILL.md");
            QVERIFY(skill.open(QIODevice::ReadOnly));
            QVERIFY(skill.readAll().contains("name: omari"));
        }
    }

    void skillInstallationUpdatesALinkedSkillFolder() {
        QTemporaryDir home;
        QVERIFY(home.isValid());
        const QString folder = home.filePath(".agents/skills/omari");
        const QString link = home.filePath(".claude/skills/omari");
        const QString managed = home.filePath("dotfiles/omari");
        const QString file = managed + "/SKILL.md";
        QVERIFY(QDir().mkpath(home.filePath(".agents/skills")));
        QVERIFY(QDir().mkpath(home.filePath(".claude")));
        QVERIFY(QFile::link(managed, folder));
        QByteArray out, errors;
        auto install = [&] { return runOmari({"skill", "install"}, &out, &errors, home.path()); };
        // A dangling folder link is left for the user to fix.
        QCOMPARE(install(), 1);
        QVERIFY(!QFileInfo::exists(managed));
        QCOMPARE(QFileInfo(folder).symLinkTarget(), managed);
        QVERIFY(QDir().mkpath(managed));
        QVERIFY(write(file, "old version"));
        QCOMPARE(install(), 0);
        QCOMPARE(QFileInfo(folder).symLinkTarget(), managed);
        QCOMPARE(QFileInfo(link).canonicalFilePath(), QFileInfo(managed).canonicalFilePath());
        QFile skill(file);
        QVERIFY(skill.open(QIODevice::ReadOnly));
        QVERIFY(skill.readAll().contains("name: omari"));
        skill.close();

        // A managed directory is fine, but never write through a file link.
        const QString other = home.filePath("other");
        QVERIFY(write(other, "keep"));
        QVERIFY(QFile::remove(file));
        QVERIFY(QFile::link(other, file));
        QCOMPARE(install(), 1);
        QVERIFY(errors.contains("is a link to another file"));
        QCOMPARE(QFileInfo(file).symLinkTarget(), other);
        QVERIFY(skill.open(QIODevice::ReadOnly));
        QCOMPARE(skill.readAll(), QByteArray("keep"));
    }

    void commandsNeedNoDisplay() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/scan.nii", nifti(true)));
        const QString omari = QCoreApplication::applicationDirPath() + "/omari";
        // No display at all, as on a server or in an agent's shell.
        QProcessEnvironment bare = QProcessEnvironment::systemEnvironment();
        for (const char *name : {"DISPLAY", "WAYLAND_DISPLAY", "QT_QPA_PLATFORM"})
            bare.remove(name);
        auto run = [&](const QStringList &arguments, QByteArray *out, QByteArray *errors = nullptr) {
            QProcess process;
            process.setProcessEnvironment(bare);
            process.start(omari, arguments);
            if (!process.waitForFinished(30000))
                return -1;
            *out = process.readAllStandardOutput();
            if (errors)
                *errors = process.readAllStandardError();
            return process.exitStatus() == QProcess::NormalExit ? process.exitCode() : -1;
        };

        QByteArray out, errors;
        QCOMPARE(run({"info", dir.path() + "/scan.nii", "--json"}, &out), 0);
        const QJsonObject info = QJsonDocument::fromJson(out).object();
        QCOMPARE(info["size"].toArray(), QJsonArray({4, 3, 2}));
        QCOMPARE(info["voxel_mm"].toArray(), QJsonArray({1.0, 2.0, 3.0}));
        QCOMPARE(info["slices"].toObject()["sagittal"].toInt(), 4);
        QCOMPARE(info["description"].toString(), QString("T1 phantom"));
        QCOMPARE(info["max"].toDouble(), 23.0);

        QCOMPARE(run({"export", dir.path() + "/scan.nii", dir.path() + "/out.png", "--plane", "coronal", "--slice", "1", "--json"}, &out), 0);
        const QJsonObject exported = QJsonDocument::fromJson(out).object();
        QCOMPARE(exported["slices"].toInt(), 3);
        // 4 voxels of 1 mm across, 2 of 3 mm up.
        QCOMPARE(QImage(dir.path() + "/out.png").size(), QSize(4, 6));

        // What can't be done exits 1 and says why, and writes nothing.
        QCOMPARE(run({"export", dir.path() + "/scan.nii", dir.path() + "/no.png", "--slice", "9"}, &out, &errors), 1);
        QVERIFY2(errors.contains("--slice is 1 to 2"), errors.constData());
        QVERIFY(!QFile::exists(dir.path() + "/no.png"));
        QCOMPARE(run({"info", dir.path() + "/missing.nii"}, &out, &errors), 1);
        QVERIFY2(errors.contains("Can't read"), errors.constData());

        QCOMPARE(run({"--version"}, &out), 0);
        QVERIFY(out.startsWith("omari "));
        QCOMPARE(run({"skill"}, &out), 0);
        QVERIFY(out.contains("omari export"));
    }

    void aFailedOpenKeepsTheScanOnScreen() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/scan.nii", nifti(true)));
        QVERIFY(write(dir.path() + "/notes.txt", QByteArray(400, 'x')));
        Backend backend;
        backend.openPath(dir.path() + "/scan.nii");
        QTRY_VERIFY(backend.loaded());
        backend.openPath(dir.path() + "/notes.txt");
        QTRY_VERIFY(!backend.loading());
        QCOMPARE(backend.error(), QString("unknown"));
        QVERIFY(backend.loaded());
        QCOMPARE(backend.fileName(), QString("scan.nii"));
        // The next one that works clears the complaint.
        backend.openPath(dir.path() + "/scan.nii");
        QTRY_VERIFY(!backend.loading());
        QCOMPARE(backend.error(), QString());
    }

    void themeFallsBack() {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QColor("black"));
        QVERIFY(!theme.light());
        QCOMPARE(theme.radius(), 0);
    }

    void themeReadsThePalette() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.path() + "/theme/colors.toml", "mode = \"light\"\n"
                                                         "theme_type = \"dark\"\n"
                                                         "accent = \"#112233\"\n"
                                                         "bg = #fafafa # paper\n"
                                                         "foreground = '#202020'\n"
                                                         "color1 = \"#aa0000\"\n"));

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#112233"));
        QCOMPARE(theme.accentForeground(), QColor("white"));
        QCOMPARE(theme.background(), QColor("#fafafa"));
        QCOMPARE(theme.foreground(), QColor("#202020"));
        QCOMPARE(theme.colors().value("red").value<QColor>(), QColor("#aa0000"));
        QVERIFY(theme.light());
    }

    void themeAsksHyprlandAgainOnlyWhenItReloads() {
        // The fake Hyprland lives outside the theme directory, whose changes
        // the Theme also follows.
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));

        // Once on start, and once more when the event socket connects.
        Theme theme(dir.path(), nullptr, command, events.fullServerName());
        QTRY_VERIFY(events.hasPendingConnections());
        QLocalSocket *hyprland = events.nextPendingConnection();
        QTRY_COMPARE(lines(hypr.filePath("calls")), 2);
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":10}"));
        QTest::qWait(300);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        // Events arrive in pieces; only a whole configreloaded line counts.
        hyprland->write("activewindow>>kitty,~\nconfigrel");
        hyprland->flush();
        QTest::qWait(100);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("oaded>>\n");
        QTRY_COMPARE(theme.radius(), 10);
        QCOMPARE(lines(hypr.filePath("calls")), 3);
    }

    void themeReachesHyprlandOnceItListens() {
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        Theme theme(dir.path(), nullptr, command, hypr.filePath("events.sock"));
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":8}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));
        QTRY_VERIFY_WITH_TIMEOUT(events.hasPendingConnections(), 5000);
        QTRY_COMPARE(theme.radius(), 8);
    }

    void translatorFallsBackToEnglish() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("en"));
        QVERIFY(translator.translate("Main", "Save").isNull());
    }

    void translatorFollowsTheLanguageFile() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "pt-BR\n"));
        QVERIFY(write(dir.path() + "/pt.json", R"({"Save": "Guardar", "Open": "Abrir"})"));
        QVERIFY(write(dir.path() + "/pt-BR.json", R"({"Save": "Salvar"})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("pt-BR"));
        QCOMPARE(translator.translate("Main", "Save"), QString("Salvar"));
        QCOMPARE(translator.translate("Main", "Open"), QString("Abrir"));
        QVERIFY(translator.translate("Main", "Quit").isNull());
    }

    void translatorSeesAFirstPick() {
        // Before the first pick there is no ~/.config/omarchy to watch.
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/da.json", R"({"Save": "Gem"})"));
        Translator translator(dir.path() + "/omarchy/language", dir.path());
        QVERIFY(QDir(dir.path()).mkpath("omarchy"));
        QVERIFY(write(dir.path() + "/omarchy/language", "da\n"));
        QTRY_COMPARE(translator.translate("Main", "Save"), QString("Gem"));
    }

    void translatorPicksPluralForms() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "ru\n"));
        QVERIFY(write(dir.path() + "/en.json", R"({"%n clips": {"one": "%n clip", "other": "%n clips"},
                                                   "%n files": {"one": "%n file", "other": "%n files"}})"));
        QVERIFY(write(dir.path() + "/ru.json", R"({"%n clips": {"one": "%n клип", "few": "%n клипа", "many": "%n клипов", "other": "%n клипа"}})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 21), QString("%n клип"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 22), QString("%n клипа"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 25), QString("%n клипов"));
        // An untranslated counted string falls back to English, with English rules.
        QCOMPARE(translator.translate("Main", "%n files", nullptr, 21), QString("%n files"));
    }

    void englishCatalogListsEveryString() {
        // en.json is what translators work from: every text the sources
        // translate is in it, as itself or, when counted, as its English
        // plural forms, and nothing else is.
        const QString sources = QFileInfo(QFINDTESTDATA("../src/Main.qml")).absolutePath();
        QStringList problems;
        const QMap<QString, bool> used = translatables(sources, &problems);
        const QJsonObject english = readCatalog(sources + "/i18n/en.json");
        for (auto it = used.begin(); it != used.end(); ++it) {
            const QJsonValue value = english.value(it.key());
            if (value.isUndefined())
                problems << "missing from en.json: " + it.key();
            else if (it.value() && (value.toObject().keys() != QStringList{"one", "other"}
                                    || value.toObject().value("other").toString() != it.key()))
                problems << "counted, so needs its one and other forms: " + it.key();
            else if (!it.value() && value.toString() != it.key())
                problems << "should be itself: " + it.key();
        }
        for (const QString &key : english.keys())
            if (!used.contains(key))
                problems << "in en.json but no source translates it: " + key;
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void catalogsMatchTheEnglishOne() {
        // A catalog may lack a string (it shows in English meanwhile), but what
        // it has translates something in en.json, with the same placeholders,
        // and a counted string has every form its language uses.
        const QString folder = QFileInfo(QFINDTESTDATA("../src/i18n/en.json")).absolutePath();
        const QJsonObject english = readCatalog(folder + "/en.json");
        QStringList problems;
        for (const QFileInfo &file : QDir(folder).entryInfoList({"*.json"}, QDir::Files)) {
            const QString code = file.completeBaseName();
            const QJsonObject catalog = readCatalog(file.filePath());
            if (catalog.isEmpty())
                problems << code + ": not a JSON object, or empty";
            // Some languages reach a form only at a million ("many" in French).
            QSet<QString> categories{"other", Translator::pluralCategory(code, 1000000)};
            for (long long n = 0; n <= 1000; ++n)
                categories << Translator::pluralCategory(code, n);
            for (auto it = catalog.begin(); it != catalog.end(); ++it) {
                const QString where = code + ": " + it.key() + ": ";
                const QJsonValue source = english.value(it.key());
                if (source.isUndefined()) {
                    problems << where + "not in en.json";
                } else if (source.isString()) {
                    if (!it.value().isString() || it.value().toString().isEmpty())
                        problems << where + "needs a translation";
                    else if (placeholders(it.value().toString()) != placeholders(it.key()))
                        problems << where + "has other placeholders than the English";
                } else {
                    const QJsonObject forms = it.value().toObject();
                    const QStringList wanted = placeholders(source.toObject().value("other").toString());
                    for (const QString &category : categories)
                        if (forms.value(category).toString().isEmpty())
                            problems << where + "needs its " + category + " form";
                    // A form other than "other" may say its number in words.
                    for (auto form = forms.begin(); form != forms.end(); ++form) {
                        const QStringList has = placeholders(form.value().toString());
                        QStringList needed = wanted;
                        if (form.key() != "other")
                            needed.removeIf([&](const QString &p) { return p.endsWith('n') && !has.contains(p); });
                        if (has != needed)
                            problems << where + form.key() + " has other placeholders than the English";
                    }
                }
            }
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void windowLoadsAndAnswersTheKeyboard() {
        // A temp language and theme, so the test never depends on the desktop's.
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        QVERIFY(write(dir.path() + "/scan.nii", nifti(true)));
        FakePicker picker;
        Backend backend(&picker);

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        // With nothing open, O and Space both ask for a scan, and the keys
        // that walk one do nothing.
        auto *button = item(window->contentItem(), "openButton");
        QVERIFY(button && button->isVisible());
        // The caption reads on the accent: black on the fallback yellow.
        QCOMPARE(button->property("contentItem").value<QQuickItem *>()->property("color").value<QColor>(),
                 theme.accentForeground());
        QTest::keyClick(window, Qt::Key_O);
        QCOMPARE(picker.asked, 1);
        QTest::keyClick(window, Qt::Key_Space);
        QCOMPARE(picker.asked, 2);
        QTest::keyClick(window, Qt::Key_Up);

        // What can't be read is said in the window.
        auto *error = item(window->contentItem(), "error");
        QVERIFY(error);
        emit picker.openSelected(QUrl::fromLocalFile(dir.path() + "/language"));
        QTRY_COMPARE(plain(error->property("text").toString()), QString("Can't read language."));
        QVERIFY(error->isVisible());

        emit picker.openSelected(QUrl::fromLocalFile(dir.path() + "/scan.nii"));
        QTRY_VERIFY(backend.loaded());
        QVERIFY(!error->isVisible());
        auto *position = item(window->contentItem(), "position");
        QVERIFY(position && position->isVisible());
        QCOMPARE(plain(position->property("text").toString()), QString("Slice 2 of 2"));
        QCOMPARE(plain(item(window->contentItem(), "name")->property("text").toString()), QString("T1 phantom"));
        // The corner says how the scan shows; what its grid is, the details do.
        QVERIFY(!item(window->contentItem(), "size"));
        QCOMPARE(plain(item(window->contentItem(), "window")->property("text").toString()),
                 QString("Window %1 · Level %2").arg(std::lround(backend.windowWidth())).arg(std::lround(backend.windowLevel())));
        QCOMPARE(window->title(), QString("scan.nii — Omari"));

        QTest::keyClick(window, Qt::Key_Down);
        QCOMPARE(plain(position->property("text").toString()), QString("Slice 1 of 2"));
        QTest::keyClick(window, Qt::Key_K);
        QCOMPARE(backend.slice(), 1);
        QTest::keyClick(window, Qt::Key_2);
        QCOMPARE(backend.plane(), 1);
        QCOMPARE(plain(position->property("text").toString()), QString("Slice 2 of 3"));
        QTest::keyClick(window, Qt::Key_End);
        QCOMPARE(backend.slice(), 2);
        QTest::keyClick(window, Qt::Key_Tab);
        QCOMPARE(backend.plane(), 2);
        QTest::keyClick(window, Qt::Key_1);
        QCOMPARE(backend.plane(), 0);

        const double width = backend.windowWidth();
        const double level = backend.windowLevel();
        QTest::keyClick(window, Qt::Key_C);
        QVERIFY(backend.windowWidth() < width);
        QTest::keyClick(window, Qt::Key_B, Qt::ShiftModifier);
        QVERIFY(backend.windowLevel() > level);
        QTest::keyClick(window, Qt::Key_R);
        QCOMPARE(backend.windowWidth(), width);
        QCOMPARE(backend.windowLevel(), level);

        // Space plays through the slices, starting over at the end, and pauses.
        backend.setSlice(0);
        QTest::keyClick(window, Qt::Key_Space);
        QVERIFY(window->property("playing").toBool());
        QTRY_COMPARE(backend.slice(), 1);
        QTRY_COMPARE(backend.slice(), 0);
        QTest::keyClick(window, Qt::Key_Space);
        QVERIFY(!window->property("playing").toBool());
        QCOMPARE(picker.asked, 2);

        // Zooming in says so; 0 fits the slice again, and so does a new plane.
        auto *view = item(window->contentItem(), "view");
        auto *zoom = item(window->contentItem(), "zoom");
        QVERIFY(view && zoom && !zoom->isVisible());
        QTest::keyClick(window, Qt::Key_Plus);
        QCOMPARE(view->property("zoom").toDouble(), 1.25);
        QVERIFY(zoom->isVisible());
        QCOMPARE(plain(zoom->property("text").toString()), QString("Zoom 125%"));
        QTest::keyClick(window, Qt::Key_0);
        QCOMPARE(view->property("zoom").toDouble(), 1.0);
        QTest::keyClick(window, Qt::Key_Plus);
        QTest::keyClick(window, Qt::Key_2);
        QCOMPARE(view->property("zoom").toDouble(), 1.0);
        QTest::keyClick(window, Qt::Key_1);

        // The pointer reads the voxel under it.
        auto *probe = item(window->contentItem(), "probe");
        QVERIFY(probe && !probe->isVisible());
        auto place = [&](double column, double row) {
            QPointF at;
            QMetaObject::invokeMethod(view, "fromImage", Q_RETURN_ARG(QPointF, at), Q_ARG(double, column), Q_ARG(double, row));
            return view->mapToScene(at).toPoint();
        };
        backend.setSlice(0);
        QTest::mouseMove(window, place(0.5, 0.5));
        QTRY_VERIFY(probe->isVisible());
        QCOMPARE(plain(probe->property("text").toString()), QString("Voxel 1, 1, 1 · Value 11"));

        // A drag changes brightness and contrast; with the ruler it draws a
        // ruler instead, which stays when Escape puts the ruler away.
        auto drawn = [&] { return view->property("annotations").toList(); };
        QTest::mousePress(window, Qt::LeftButton, {}, place(0.5, 0.5));
        QTest::mouseMove(window, place(0.5, 0.5) + QPoint(40, 0));
        QTest::mouseRelease(window, Qt::LeftButton, {}, place(0.5, 0.5) + QPoint(40, 0));
        QVERIFY(backend.windowWidth() < width);
        QVERIFY(drawn().isEmpty());
        QTest::keyClick(window, Qt::Key_R);

        // The tool is named for as long as it is chosen, and how to use it
        // is said beside it for a while.
        QTest::keyClick(window, Qt::Key_M);
        QVERIFY(item(window->contentItem(), "measuring")->isVisible());
        QCOMPARE(plain(item(window->contentItem(), "measuring")->property("text").toString()), QString("Ruler"));
        QVERIFY(item(window->contentItem(), "hint")->isVisible());
        QCOMPARE(plain(item(window->contentItem(), "hint")->property("text").toString()),
                 QString("Ruler: drag from one end to the other"));
        QTest::mousePress(window, Qt::LeftButton, {}, place(0.5, 0.5));
        QTest::mouseMove(window, place(2, 1));
        QTest::mouseMove(window, place(3.5, 2.5));
        QTest::mouseRelease(window, Qt::LeftButton, {}, place(3.5, 2.5));
        QCOMPARE(drawn().size(), 1);
        QCOMPARE(backend.windowWidth(), width);
        // Three voxels of 1 mm across and two of 2 mm down, give or take the
        // pixel the pointer lands on.
        const QString label = drawn().constFirst().toMap().value("label").toStringList().value(0);
        QVERIFY2(std::abs(label.chopped(3).toDouble() - 5.0) < 0.2, qPrintable(label));
        // The ruler belongs to its slice.
        QTest::keyClick(window, Qt::Key_Up);
        QVERIFY(drawn().isEmpty());
        QTest::keyClick(window, Qt::Key_Down);
        QCOMPARE(drawn().size(), 1);
        QTest::keyClick(window, Qt::Key_Escape);
        QCOMPARE(window->property("tool").toString(), QString());
        QVERIFY(!item(window->contentItem(), "measuring")->isVisible());
        QCOMPARE(drawn().size(), 1);
        QTest::keyClick(window, Qt::Key_Delete);
        QVERIFY(drawn().isEmpty());

        // E asks where to save the slice, and the window says when it is saved.
        QTest::keyClick(window, Qt::Key_E);
        QCOMPARE(picker.offered.fileName(), QString("scan-axial-001.png"));
        emit picker.saveSelected(QUrl::fromLocalFile(dir.path() + "/saved.png"));
        QTRY_COMPARE(plain(error->property("text").toString()), QString("Saved saved.png"));
        QVERIFY(QFile::exists(dir.path() + "/saved.png"));

        // A study with two series: S lists them, and the keys that walk the
        // scan walk the list until one is chosen.
        QDir(dir.path()).mkdir("study");
        DicomOptions o;
        o.series = "1.1"; o.seriesNumber = 1; o.description = "T1"; o.value = 5;
        QVERIFY(write(dir.path() + "/study/a.dcm", dicom(o)));
        QVERIFY(write(dir.path() + "/study/b.dcm", [&] { o.position = "0\\0\\4"; return dicom(o); }()));
        o.series = "2.2"; o.seriesNumber = 2; o.description = "FLAIR"; o.value = 9;
        QVERIFY(write(dir.path() + "/study/c.dcm", dicom(o)));
        auto *seriesLine = item(window->contentItem(), "seriesLine");
        QVERIFY(seriesLine && !seriesLine->isVisible());
        emit picker.openSelected(QUrl::fromLocalFile(dir.path() + "/study"));
        QTRY_COMPARE(backend.fileName(), QString("study"));
        QVERIFY(seriesLine->isVisible());
        QCOMPARE(plain(seriesLine->property("text").toString()), QString("Series 1 of 2"));
        // How to get to the other is said once, for a while.
        QCOMPARE(plain(window->property("hint").toString()), QString("Series 1 of 2 · S to choose"));
        auto *seriesList = window->findChild<QObject *>("seriesList");
        QVERIFY(seriesList);
        QTest::keyClick(window, Qt::Key_S);
        QTRY_VERIFY(seriesList->property("opened").toBool());
        const int sliceBefore = backend.slice();
        QTest::keyClick(window, Qt::Key_Down);
        QCOMPARE(backend.slice(), sliceBefore);
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_COMPARE(backend.seriesIndex(), 1);
        QTRY_VERIFY(!seriesList->property("visible").toBool());
        QCOMPARE(plain(item(window->contentItem(), "name")->property("text").toString()), QString("FLAIR"));

        auto *help = window->findChild<QObject *>("help");
        openHelp(window);
        QTRY_VERIFY(help->property("opened").toBool());
        // A Material popup animates out: `opened` drops at once, `visible` after.
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }

    void backendLinksThePlanesThroughOnePoint() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/scan.nii", nifti(true)));
        Backend backend;
        backend.openPath(dir.path() + "/scan.nii");
        QTRY_VERIFY(backend.loaded());
        QCOMPARE(backend.planes().size(), 3);
        PlaneView *axial = backend.planeView(0), *coronal = backend.planeView(1), *sagittal = backend.planeView(2);
        auto point = [&] { return QList<int>({backend.pointX(), backend.pointY(), backend.pointZ()}); };
        auto slices = [&] { return QList<int>({axial->slice(), coronal->slice(), sagittal->slice()}); };

        // It opens in the middle of the 4 by 3 by 2 voxels; each plane shows
        // the slice through the point, which is z, y and x.
        QCOMPARE(point(), QList<int>({2, 1, 1}));
        QCOMPARE(slices(), QList<int>({1, 1, 2}));
        QCOMPARE(sagittal->sliceCount(), 4);
        // The crosshair sits in the middle of the voxel: axial has x across
        // and y down, coronal x across and the head up, sagittal y across.
        QCOMPARE(axial->crosshair(), QPointF(2.5, 1.5));
        QCOMPARE(coronal->crosshair(), QPointF(2.5, 0.5));
        QCOMPARE(sagittal->crosshair(), QPointF(1.5, 0.5));

        // A point picked in one plane moves the other two, never its own.
        QSignalSpy moved(&backend, &Backend::pointChanged);
        QSignalSpy followed(sagittal, &PlaneView::pointChanged);
        backend.pointAt(0, 3.2, 0.7);
        QCOMPARE(point(), QList<int>({3, 0, 1}));
        QCOMPARE(slices(), QList<int>({1, 0, 3}));
        QCOMPARE(axial->crosshair(), QPointF(3.5, 0.5));
        QCOMPARE(moved.size(), 1);
        QCOMPARE(followed.size(), 1);
        // Anywhere in the same voxel changes nothing.
        backend.pointAt(0, 3.9, 0.1);
        QCOMPARE(moved.size(), 1);
        backend.pointAt(1, 0.5, 1.5);
        QCOMPARE(point(), QList<int>({0, 0, 0}));
        QCOMPARE(coronal->slice(), 0);
        backend.pointAt(2, 2.5, 0.5);
        QCOMPARE(point(), QList<int>({0, 2, 1}));
        QCOMPARE(sagittal->crosshair(), QPointF(2.5, 0.5));
        QCOMPARE(coronal->crosshair(), QPointF(0.5, 0.5));

        // A point off the slice takes the nearest voxel at its edge.
        backend.pointAt(0, 99, -5);
        QCOMPARE(point(), QList<int>({3, 0, 1}));
        backend.pointAt(1, -1, 99);
        QCOMPARE(point(), QList<int>({0, 0, 0}));
        backend.pointAt(2, 99, -3);
        QCOMPARE(point(), QList<int>({0, 2, 1}));

        // The active plane's slice is the point's too.
        backend.setPlane(1);
        QCOMPARE(backend.slice(), 2);
        backend.step(-1);
        QCOMPARE(point(), QList<int>({0, 1, 1}));
        QCOMPARE(axial->crosshair(), QPointF(0.5, 1.5));

        // What is under a point, and how far apart two are, in a plane that
        // isn't the active one.
        const QVariantMap at = backend.probe(2, 1.5, 0.5);
        QCOMPARE(QList<int>({at["x"].toInt(), at["y"].toInt(), at["z"].toInt()}), QList<int>({0, 1, 1}));
        QVERIFY(backend.probe(2, 3, 0).isEmpty());
        backend.setPlane(2);
        QCOMPARE(backend.probe(1.5, 0.5), at);
        backend.setPlane(1);
        Measurements &m = *backend.measurements();
        auto ruler = [&](int plane, QPointF a, QPointF b) {
            const int index = m.add("ruler", plane, 0, {a, b});
            return m.items().value(index).toMap().value("length").toDouble();
        };
        QCOMPARE(ruler(0, {0, 0}, {0, 2}), 4.0);
        QCOMPARE(ruler(2, {0, 0}, {0, 1}), 3.0);
        QCOMPARE(ruler(1, {0, 0}, {0, 1}), 3.0);
    }

    void backendDrawsOnlyThePlanesThatShow() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/scan.nii", nifti(true)));
        Backend backend;
        QCOMPARE(backend.layout(), 0);
        backend.openPath(dir.path() + "/scan.nii");
        QTRY_VERIFY(backend.loaded());
        PlaneView *axial = backend.planeView(0), *coronal = backend.planeView(1), *sagittal = backend.planeView(2);
        QSignalSpy drawnAxial(axial, &PlaneView::imageChanged);
        QSignalSpy drawnCoronal(coronal, &PlaneView::imageChanged);
        QSignalSpy drawnSagittal(sagittal, &PlaneView::imageChanged);
        auto drawn = [&] { return QList<int>({int(drawnAxial.size()), int(drawnCoronal.size()), int(drawnSagittal.size())}); };

        // Alone, only the active plane is drawn.
        QVERIFY(!axial->image().isNull());
        QVERIFY(coronal->image().isNull());
        QVERIFY(sagittal->image().isNull());
        QCOMPARE(backend.image().cacheKey(), axial->image().cacheKey());
        backend.brighten(0.1);
        QCOMPARE(drawn(), QList<int>({1, 0, 0}));
        // Pointing moves the hidden planes' slices without drawing them; a
        // plane is drawn when it is turned to, and only if it has changed.
        backend.pointAt(0, 0, 0);
        QCOMPARE(drawn(), QList<int>({1, 0, 0}));
        backend.setPlane(1);
        QCOMPARE(drawn(), QList<int>({1, 1, 0}));
        QCOMPARE(coronal->image().size(), QSize(4, 2));
        backend.setPlane(0);
        QCOMPARE(drawn(), QList<int>({1, 1, 0}));

        // The grid draws what it lacks, and nothing twice.
        QSignalSpy layout(&backend, &Backend::layoutChanged);
        backend.setLayout(1);
        QCOMPARE(backend.layout(), 1);
        QCOMPARE(layout.size(), 1);
        QCOMPARE(drawn(), QList<int>({1, 1, 1}));
        QCOMPARE(sagittal->image().size(), QSize(3, 2));
        // A plane's own slice draws that plane alone; the others only move
        // their crosshair. Playing through stays one plane's work.
        backend.step(-1);
        QCOMPARE(drawn(), QList<int>({2, 1, 1}));
        backend.advance();
        QCOMPARE(drawn(), QList<int>({3, 1, 1}));
        // Pointing in one plane draws the other two.
        backend.pointAt(0, 3.5, 2.5);
        QCOMPARE(drawn(), QList<int>({3, 2, 2}));
        // Brightness, contrast and the volume change all three.
        backend.sharpen(2);
        QCOMPARE(drawn(), QList<int>({4, 3, 3}));
        backend.resetWindow();
        QCOMPARE(drawn(), QList<int>({5, 4, 4}));

        // The layout outlives the scan, and the next one is drawn in all three.
        QSignalSpy scanned(&backend, &Backend::scanChanged);
        backend.openPath(dir.path() + "/scan.nii");
        QTRY_COMPARE(scanned.size(), 1);
        QCOMPARE(backend.layout(), 1);
        QCOMPARE(drawn(), QList<int>({6, 5, 5}));
        // The scan in 3D is the last layout there is, and has all three
        // planes beside it.
        backend.setLayout(7);
        QCOMPARE(backend.layout(), 2);
        QCOMPARE(drawn(), QList<int>({6, 5, 5}));
        backend.setLayout(0);
        QCOMPARE(layout.size(), 3);
    }

    void windowShowsThreeLinkedPlanes() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        QVERIFY(write(dir.path() + "/scan.nii", nifti(true)));
        FakePicker picker;
        Backend backend(&picker);
        backend.openPath(dir.path() + "/scan.nii");
        QTRY_VERIFY(backend.loaded());

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QQuickItem *root = window->contentItem();

        // V shows the three planes in place of the one, and back.
        auto *single = item(root, "view");
        QVERIFY(single && single->isVisible());
        QVERIFY(!single->property("crosshairVisible").toBool());
        QTest::keyClick(window, Qt::Key_V);
        QCOMPARE(backend.layout(), 1);
        QVERIFY(!single->isVisible());
        QVERIFY(rested(window));
        QQuickItem *panes[3], *views[3];
        for (int plane = 0; plane < 3; ++plane) {
            panes[plane] = item(root, QString("pane%1").arg(plane));
            views[plane] = item(root, QString("pane%1.view").arg(plane));
            QVERIFY(panes[plane] && views[plane] && views[plane]->isVisible());
            QVERIFY(views[plane]->property("crosshairVisible").toBool());
        }
        // The words are over the large pane, as over a single one, and no
        // panel takes a pane's place.
        QVERIFY(item(root, "name")->isVisible());
        QVERIFY(!item(root, "panel") && !item(root, "panel.name"));
        QCOMPARE(plain(item(root, "pane2.label")->property("text").toString()), QString("Slice 3 of 4"));
        // What a click does here is said the first time, for a while.
        QCOMPARE(plain(window->property("hint").toString()),
                 QString("Click to move the crosshair, Shift and drag for brightness and contrast"));
        // The active plane large on the left, without a caption, which the
        // bar below is; sagittal and coronal small beside it, captioned.
        QVERIFY(panes[0]->property("large").toBool() && !panes[1]->property("large").toBool());
        QCOMPARE(panes[0]->position(), QPointF(0, 0));
        QVERIFY(panes[0]->width() > 1.8 * panes[2]->width() && panes[0]->height() > 1.8 * panes[2]->height());
        QVERIFY(panes[2]->x() >= panes[0]->x() + panes[0]->width() && panes[2]->y() == 0);
        QVERIFY(panes[1]->x() == panes[2]->x() && panes[1]->y() >= panes[2]->y() + panes[2]->height());
        QVERIFY(!item(root, "pane0.caption")->isVisible());
        QVERIFY(item(root, "pane1.caption")->isVisible() && item(root, "pane2.caption")->isVisible());
        QTest::keyClick(window, Qt::Key_V);
        QCOMPARE(backend.layout(), 0);
        QVERIFY(rested(window));
        QVERIFY(single->isVisible());
        QVERIFY(!views[0]->isVisible());
        QTest::keyClick(window, Qt::Key_V);
        // The pointer is put where a voxel is once the panes are in place.
        QVERIFY(rested(window));

        auto place = [&](int plane, double column, double row) {
            QPointF at;
            QMetaObject::invokeMethod(views[plane], "fromImage", Q_RETURN_ARG(QPointF, at), Q_ARG(double, column), Q_ARG(double, row));
            return views[plane]->mapToScene(at).toPoint();
        };
        auto slices = [&] {
            return QList<int>({backend.planeView(0)->slice(), backend.planeView(1)->slice(), backend.planeView(2)->slice()});
        };

        // A click in one pane moves the other two to the place, and their
        // crosshairs follow.
        QCOMPARE(slices(), QList<int>({1, 1, 2}));
        QTest::mouseMove(window, place(0, 3.5, 2.5));
        QTest::mouseClick(window, Qt::LeftButton, {}, place(0, 3.5, 2.5));
        QCOMPARE(slices(), QList<int>({1, 2, 3}));
        QCOMPARE(backend.plane(), 0);
        QCOMPARE(views[1]->property("crosshair").toPointF(), QPointF(3.5, 0.5));
        QCOMPARE(views[2]->property("crosshair").toPointF(), QPointF(2.5, 0.5));
        QCOMPARE(plain(item(root, "probe")->property("text").toString()), QString("Voxel 4, 3, 2 · Value 12"));
        // A drag keeps pointing, in the pane it started in. Pointing in a
        // small pane leaves the large one large: nothing jumps under the hand.
        QTest::mouseMove(window, place(2, 0.5, 1.5));
        QCOMPARE(backend.plane(), 0);
        QTest::mousePress(window, Qt::LeftButton, {}, place(2, 0.5, 1.5));
        QCOMPARE(backend.plane(), 0);
        QVERIFY(panes[0]->property("large").toBool());
        QCOMPARE(slices(), QList<int>({0, 0, 3}));
        QTest::mouseMove(window, place(2, 1.5, 0.5));
        QTest::mouseRelease(window, Qt::LeftButton, {}, place(2, 1.5, 0.5));
        QCOMPARE(slices(), QList<int>({1, 1, 3}));

        // The wheel over a pane walks that pane's slices.
        auto wheel = [&](QPoint at, int delta) {
            QWheelEvent event(at, window->mapToGlobal(at), QPoint(), QPoint(0, delta), Qt::NoButton, Qt::NoModifier,
                              Qt::NoScrollPhase, false);
            QGuiApplication::sendEvent(window, &event);
        };
        QTest::mouseMove(window, place(1, 2, 1));
        wheel(place(1, 2, 1), -120);
        QCOMPARE(backend.plane(), 0);
        QCOMPARE(slices(), QList<int>({1, 0, 3}));
        QCOMPARE(plain(item(root, "pane1.label")->property("text").toString()), QString("Slice 1 of 3"));

        // 1, 2 and 3 choose the large pane, which the keys act on, and no
        // pane is outlined: the large one is the active one.
        QTest::keyClick(window, Qt::Key_3);
        QVERIFY(panes[2]->property("large").toBool());
        QVERIFY(!panes[0]->property("large").toBool() && !panes[1]->property("large").toBool());
        QVERIFY(rested(window));
        QCOMPARE(panes[2]->position(), QPointF(0, 0));
        QVERIFY(panes[2]->width() > 1.8 * panes[1]->width());
        QVERIFY(!item(root, "pane2.outline") && !item(root, "pane1.outline"));
        QTest::keyClick(window, Qt::Key_Down);
        QCOMPARE(slices(), QList<int>({1, 0, 2}));
        QTest::keyClick(window, Qt::Key_1);
        QVERIFY(panes[0]->property("large").toBool());
        QVERIFY(rested(window));
        QTest::keyClick(window, Qt::Key_Plus);
        QCOMPARE(views[0]->property("zoom").toDouble(), 1.25);
        QCOMPARE(views[2]->property("zoom").toDouble(), 1.0);
        QCOMPARE(plain(item(root, "zoom")->property("text").toString()), QString("Zoom 125%"));
        QVERIFY(item(root, "zoom")->isVisible());
        QTest::keyClick(window, Qt::Key_0);
        QVERIFY(!item(root, "zoom")->isVisible());

        // Shift and a drag change brightness and contrast, and point nowhere.
        const double width = backend.windowWidth();
        QTest::mouseMove(window, place(0, 1, 1));
        QTest::mousePress(window, Qt::LeftButton, Qt::ShiftModifier, place(0, 1, 1));
        QTest::mouseMove(window, place(0, 1, 1) + QPoint(40, 0));
        QTest::mouseRelease(window, Qt::LeftButton, Qt::ShiftModifier, place(0, 1, 1) + QPoint(40, 0));
        QVERIFY(backend.windowWidth() < width);
        QCOMPARE(slices(), QList<int>({1, 0, 2}));
        QTest::keyClick(window, Qt::Key_R);

        // X hides the crosshair and shows it again.
        QTest::keyClick(window, Qt::Key_X);
        for (auto *view : views)
            QVERIFY(!view->property("crosshairVisible").toBool());
        QTest::keyClick(window, Qt::Key_X);
        QVERIFY(views[1]->property("crosshairVisible").toBool());

        // With the ruler, a drag draws a ruler in the pane it starts in and
        // points nowhere; the ruler shows on that plane only.
        auto drawn = [&](int plane) { return int(views[plane]->property("annotations").toList().size()); };
        QTest::keyClick(window, Qt::Key_M);
        QVERIFY(item(root, "measuring")->isVisible());
        QTest::mouseMove(window, place(1, 0.5, 0.5));
        QTest::mousePress(window, Qt::LeftButton, {}, place(1, 0.5, 0.5));
        QTest::mouseMove(window, place(1, 2, 1));
        QTest::mouseMove(window, place(1, 3.5, 1.5));
        QTest::mouseRelease(window, Qt::LeftButton, {}, place(1, 3.5, 1.5));
        QCOMPARE(slices(), QList<int>({1, 0, 2}));
        QCOMPARE(QList<int>({drawn(0), drawn(1), drawn(2)}), QList<int>({0, 1, 0}));
        // Three voxels of 1 mm across and one of 3 mm down.
        const QString label = views[1]->property("annotations").toList().constFirst().toMap().value("label").toStringList().value(0);
        QVERIFY2(std::abs(label.chopped(3).toDouble() - std::hypot(3.0, 3.0)) < 0.2, qPrintable(label));
        // It belongs to its slice: pointing elsewhere in another pane hides
        // it, and pointing back shows it again.
        QTest::keyClick(window, Qt::Key_M);
        QTest::mouseMove(window, place(0, 0.5, 1.5));
        QTest::mouseClick(window, Qt::LeftButton, {}, place(0, 0.5, 1.5));
        QCOMPARE(slices(), QList<int>({1, 1, 0}));
        QCOMPARE(drawn(1), 0);
        QTest::mouseClick(window, Qt::LeftButton, {}, place(0, 0.5, 0.5));
        QCOMPARE(slices(), QList<int>({1, 0, 0}));
        QCOMPARE(drawn(1), 1);
        QTest::keyClick(window, Qt::Key_Delete, Qt::ShiftModifier);
        QCOMPARE(drawn(1), 0);

        // The three planes stay for the next scan.
        QSignalSpy scanned(&backend, &Backend::scanChanged);
        emit picker.openSelected(QUrl::fromLocalFile(dir.path() + "/scan.nii"));
        QTRY_COMPARE(scanned.size(), 1);
        QCOMPARE(backend.layout(), 1);
        QVERIFY(views[0]->isVisible());
        QVERIFY(!single->isVisible());

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }

    void measurementsKeepTheirNumbers() {
        // Voxels of 1 by 2 by 3 mm holding x + 10y + 100z, and 1000 more in
        // the second volume.
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/grid.nii", niftiOf(grid(8, 6, 4, 1, 2, 3, 2))));
        Backend backend;
        Measurements &m = *backend.measurements();
        // Nothing can be measured with nothing open.
        QCOMPARE(m.add("ruler", 0, 2, {QPointF(0, 0)}), -1);
        backend.openPath(dir.path() + "/grid.nii");
        QTRY_VERIFY(backend.loaded());
        QCOMPARE(backend.volumeCount(), 2);
        QSignalSpy changed(&m, &Measurements::changed);
        auto at = [&](int index) { return m.items().value(index).toMap(); };

        // A ruler on axial slice 2: three pixels of 1 mm across and two of
        // 2 mm down. The newest is the selected one.
        QCOMPARE(m.add("ruler", 0, 2, {QPointF(0, 0), QPointF(3, 2)}), 0);
        QCOMPARE(at(0)["kind"].toString(), QString("ruler"));
        QCOMPARE(at(0)["plane"].toInt(), 0);
        QCOMPARE(at(0)["slice"].toInt(), 2);
        QCOMPARE(at(0)["length"].toDouble(), 5.0);
        QCOMPARE(at(0)["handles"].toList(), QVariantList({QPointF(0, 0), QPointF(3, 2)}));
        QVERIFY(at(0)["selected"].toBool());
        QCOMPARE(m.selected(), 0);
        // An angle on coronal slice 1, whose pixels are 1 mm across and 3 mm
        // down: 45 degrees in pixels is more in the patient.
        QCOMPARE(m.add("angle", 1, 1, {QPointF(1, 0), QPointF(0, 0), QPointF(1, 1)}), 1);
        QCOMPARE(m.current()["degrees"].toDouble(), std::atan2(3.0, 1.0) * 180 / M_PI);
        QVERIFY(!at(0)["selected"].toBool());
        // A region on axial slice 2: a circle of a pixel's radius around the
        // centre of pixel (2, 1) holds it and its four neighbours.
        QCOMPARE(m.add("region", 0, 2, {QPointF(1.5, 0.5), QPointF(3.5, 2.5)}), 2);
        QVariantMap region = m.current();
        QCOMPARE(region["count"].toInt(), 5);
        QCOMPARE(region["mean"].toDouble(), 212.0);
        QCOMPARE(region["min"].toDouble(), 202.0);
        QCOMPARE(region["max"].toDouble(), 222.0);
        QCOMPARE(region["sd"].toDouble(), std::sqrt(202.0 / 4));
        QCOMPARE(region["area"].toDouble(), M_PI * 2);
        QCOMPARE(region["handles"].toList(),
                 QVariantList({QPointF(1.5, 0.5), QPointF(3.5, 0.5), QPointF(3.5, 2.5), QPointF(1.5, 2.5)}));
        QCOMPARE(m.count(), 3);
        QCOMPARE(changed.size(), 3);
        QCOMPARE(m.add("star", 0, 2, {QPointF(0, 0)}), -1);

        // What is on a plane's slice, and only that.
        QCOMPARE(m.on(0, 2).size(), 2);
        QCOMPARE(m.on(1, 1).value(0).toMap()["kind"].toString(), QString("angle"));
        QVERIFY(m.on(0, 1).isEmpty());

        // The region's numbers are those of the volume that shows.
        backend.setVolume(1);
        QCOMPARE(changed.size(), 4);
        QCOMPARE(m.current()["mean"].toDouble(), 1212.0);
        QCOMPARE(m.current()["volume"].toInt(), 1);
        backend.step(1);
        QCOMPARE(changed.size(), 4);
        backend.setVolume(0);
        QCOMPARE(m.current()["mean"].toDouble(), 212.0);

        // A point moves, and the numbers follow it.
        m.movePoint(0, 1, QPointF(3, 0));
        QCOMPARE(at(0)["length"].toDouble(), 3.0);
        // A region's corner moves its two edges: corner 1 is the top right.
        m.movePoint(2, 1, QPointF(4.5, -0.5));
        QCOMPARE(m.list()[2].points, QList<QPointF>({QPointF(1.5, -0.5), QPointF(4.5, 2.5)}));

        // With Shift, the box is as wide as it is tall in millimeters, by the
        // longer side from the opposite corner: 4 pixels of 1 mm across, so
        // 2 pixels of 2 mm down.
        const int circle = m.add("region", 0, 2, {QPointF(1, 1)});
        m.movePoint(circle, 2, QPointF(5, 2), true);
        QCOMPARE(m.list()[circle].points[1], QPointF(5, 3));
        QCOMPARE(m.current()["area"].toDouble(), M_PI * 2 * 2);
        // Up and to the left, 4 pixels of 2 mm down make 8 across.
        m.movePoint(circle, 2, QPointF(0, -3), true);
        QCOMPARE(m.list()[circle].points[1], QPointF(-7, -3));
        // The first corner is measured from the second.
        m.movePoint(circle, 0, QPointF(-6, -2), true);
        QCOMPARE(m.list()[circle].points[0], QPointF(-5, -2));

        // Selecting, and removing: the one before the selected one is
        // selected next, or the next one when it was the first.
        QCOMPARE(m.count(), 4);
        m.select(1);
        QCOMPARE(m.selected(), 1);
        QVERIFY(at(1)["selected"].toBool());
        QVERIFY(!at(3)["selected"].toBool());
        m.removeSelected();
        QCOMPARE(m.count(), 3);
        QCOMPARE(m.selected(), 0);
        QCOMPARE(m.current()["kind"].toString(), QString("ruler"));
        m.remove(0);
        QCOMPARE(m.selected(), 0);
        QCOMPARE(m.current()["kind"].toString(), QString("region"));
        m.select(-1);
        QVERIFY(m.current().isEmpty());
        m.remove(1);
        QCOMPARE(m.count(), 1);
        QCOMPARE(m.selected(), -1);
        m.remove(5);
        QCOMPARE(m.count(), 1);
        m.clear();
        QCOMPARE(m.count(), 0);
        QVERIFY(m.items().isEmpty());

        // An angle waiting for its second arm is the selected one, isn't
        // copied, and is dropped by cancel. Only an angle can wait.
        m.add("ruler", 0, 2, {QPointF(0, 0), QPointF(3, 2)});
        const int open = m.add("angle", 0, 2, {QPointF(4, 0), QPointF(2, 0)});
        QCOMPARE(m.list()[open].points[2], QPointF(2, 0));
        m.select(0);
        m.setUnfinished(open);
        QCOMPARE(m.unfinished(), open);
        QCOMPARE(m.selected(), open);
        QCOMPARE(m.copy(), 1);
        QCOMPARE(m.table().count('\n'), 2);
        m.cancel();
        QCOMPARE(m.count(), 1);
        QCOMPARE(m.unfinished(), -1);
        QCOMPARE(m.selected(), 0);
        m.setUnfinished(0);
        QCOMPARE(m.unfinished(), -1);
        // Selecting another finishes it where it is.
        m.setUnfinished(m.add("angle", 0, 2, {QPointF(4, 0), QPointF(2, 0)}));
        m.select(0);
        QCOMPARE(m.unfinished(), -1);
        QCOMPARE(m.count(), 2);

        // Another scan, or the same one again, starts without any.
        QSignalSpy scanned(&backend, &Backend::scanChanged);
        backend.openPath(dir.path() + "/grid.nii");
        QTRY_COMPARE(scanned.size(), 1);
        QCOMPARE(m.count(), 0);
        QCOMPARE(m.selected(), -1);
    }

    void measurementsAreCopiedAsATable() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/grid.nii", niftiOf(grid(8, 6, 4, 1, 2, 3, 2))));
        Backend backend;
        backend.openPath(dir.path() + "/grid.nii");
        QTRY_VERIFY(backend.loaded());
        backend.setVolume(1);
        Measurements &m = *backend.measurements();
        QCOMPARE(m.copy(), 0);
        m.add("ruler", 0, 2, {QPointF(0, 0), QPointF(3, 2)});
        m.add("angle", 1, 1, {QPointF(1, 0), QPointF(0, 0), QPointF(0, 1)});
        // Sagittal slice x = 4 has y across and the head up, in pixels of 2
        // by 3 mm: around (y 1, z 2) of the second volume.
        m.add("region", 2, 4, {QPointF(0.5, 0.5), QPointF(2.5, 2.5)});
        const QVariantMap region = m.current();
        QCOMPARE(region["mean"].toDouble(), 1214.0);
        QVERIFY(qFuzzyCompare(region["sd"].toDouble(), std::sqrt(20200.0 / 4)));

        // Slices and volumes count from 1, numbers are C-locale whatever
        // the language, and a cell that doesn't apply is empty.
        const QString table = QString("Kind\tPlane\tSlice\tVolume\tLength (mm)\tAngle (°)\tMean\tSD\tMin\tMax\tArea (mm²)\tVoxels\n"
                                      "ruler\taxial\t3\t\t5.00\t\t\t\t\t\t\t\n"
                                      "angle\tcoronal\t2\t\t\t90.00\t\t\t\t\t\t\n"
                                      "region\tsagittal\t5\t2\t\t\t1214\t%1\t1114\t1314\t18.85\t5\n")
                                  .arg(QString::number(region["sd"].toDouble(), 'g', 10));
        QCOMPARE(m.table(), table);
        const QLocale before;
        QLocale::setDefault(QLocale(QLocale::Danish));
        QCOMPARE(m.table(), table);
        QLocale::setDefault(before);
        QCOMPARE(m.copy(), 3);
        QCOMPARE(QGuiApplication::clipboard()->text(), table);
    }

    void windowKeepsMeasurements() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        // Voxels of 1 by 2 by 3 mm holding x + 10y + 100z.
        QVERIFY(write(dir.path() + "/grid.nii", niftiOf(grid(8, 6, 4, 1, 2, 3))));
        FakePicker picker;
        Backend backend(&picker);
        backend.openPath(dir.path() + "/grid.nii");
        QTRY_VERIFY(backend.loaded());

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QQuickItem *root = window->contentItem();
        auto *view = item(root, "view");
        QVERIFY(view);
        Measurements &m = *backend.measurements();

        auto place = [&](double column, double row) {
            QPointF at;
            QMetaObject::invokeMethod(view, "fromImage", Q_RETURN_ARG(QPointF, at), Q_ARG(double, column), Q_ARG(double, row));
            return view->mapToScene(at).toPoint();
        };
        auto drag = [&](QPoint from, QPoint to) {
            QTest::mouseMove(window, from);
            QTest::mousePress(window, Qt::LeftButton, {}, from);
            QTest::mouseMove(window, (from + to) / 2);
            QTest::mouseMove(window, to);
            QTest::mouseRelease(window, Qt::LeftButton, {}, to);
        };
        auto drawn = [&] { return view->property("annotations").toList(); };
        auto text = [&](const QString &name) {
            QQuickItem *line = item(root, name);
            return line && line->isVisible() ? plain(line->property("text").toString()) : QString();
        };
        auto near = [](double value, double expected) { return std::abs(value - expected) < 0.5; };
        // The middle axial slice, z = 2.
        QCOMPARE(backend.slice(), 2);

        // G draws a region from corner to corner: a circle a little more than
        // a pixel round pixel (2, 1) holds it and its four neighbours.
        QTest::keyClick(window, Qt::Key_G);
        QCOMPARE(window->property("tool").toString(), QString("region"));
        // The corner names the tool, and says how to use it for a while.
        QCOMPARE(text("measuring"), QString("Region"));
        QCOMPARE(text("hint"), QString("Region: drag across the ellipse, Shift for a circle"));
        drag(place(1.4, 0.4), place(3.6, 2.6));
        QCOMPARE(m.count(), 1);
        QCOMPARE(m.current()["count"].toInt(), 5);
        QCOMPARE(m.current()["mean"].toDouble(), 212.0);
        QCOMPARE(drawn().size(), 1);
        QCOMPARE(plain(drawn().value(0).toMap()["label"].toStringList()), QStringList({"Mean 212 · SD 7.11", "7.6 mm² · 5 voxels"}));
        // The corner adds only what the label doesn't say.
        QCOMPARE(text("selection0"), QString("Range 202–222"));
        QCOMPARE(text("selection1"), QString());
        QCOMPARE(text("measured"), QString());
        // A click without a drag adds nothing.
        QTest::mouseClick(window, Qt::LeftButton, {}, place(6.5, 4.5));
        QCOMPARE(m.count(), 1);

        // M draws a ruler, and the drag leaves the brightness alone.
        const double width = backend.windowWidth();
        QTest::keyClick(window, Qt::Key_M);
        QCOMPARE(text("measuring"), QString("Ruler"));
        QCOMPARE(text("hint"), QString("Ruler: drag from one end to the other"));
        drag(place(0.5, 0.5), place(3.5, 2.5));
        QCOMPARE(m.count(), 2);
        QVERIFY2(near(m.current()["length"].toDouble(), 5), qPrintable(text("selection0")));
        QCOMPARE(backend.windowWidth(), width);

        // A draws an angle's first arm to the vertex; the second follows the
        // pointer until a click places it. Three pixels across are 3 mm,
        // three down 6 mm: a right angle in the patient.
        QTest::keyClick(window, Qt::Key_A);
        QCOMPARE(text("measuring"), QString("Angle"));
        QCOMPARE(text("hint"), QString("Angle: drag the first arm to the vertex, then click"));
        drag(place(6.5, 1.5), place(3.5, 1.5));
        QCOMPARE(m.count(), 3);
        QCOMPARE(m.unfinished(), 2);
        // Half drawn, it says what finishes it for as long as it waits,
        // whatever hint has run out meanwhile.
        QCOMPARE(text("measuring"), QString("Angle"));
        QCOMPARE(text("hint"), QString("Angle: click to place the second arm, Esc to drop it"));
        QMetaObject::invokeMethod(window, "suggest", Q_ARG(QVariant, QString()));
        QCOMPARE(text("hint"), QString("Angle: click to place the second arm, Esc to drop it"));
        QTest::mouseMove(window, place(3.5, 3.5));
        QTest::mouseMove(window, place(3.5, 4.5));
        QVERIFY(near(m.current()["degrees"].toDouble(), 90));
        QTest::mouseClick(window, Qt::LeftButton, {}, place(3.5, 4.5));
        QCOMPARE(m.unfinished(), -1);
        QCOMPARE(m.count(), 3);
        QCOMPARE(text("selection0"), QString());
        QCOMPARE(drawn().size(), 3);
        QCOMPARE(text("measured"), QString());
        // Moving on, nothing changes.
        QTest::mouseMove(window, place(5.5, 5.5));
        QVERIFY(near(m.current()["degrees"].toDouble(), 90));

        // Escape drops an angle still waiting for its second arm, then puts
        // the tool away; the measurements stay.
        drag(place(6.5, 4.5), place(5.5, 3.5));
        QCOMPARE(m.count(), 4);
        QTest::keyClick(window, Qt::Key_Escape);
        QCOMPARE(m.count(), 3);
        QCOMPARE(m.unfinished(), -1);
        QCOMPARE(window->property("tool").toString(), QString("angle"));
        QTest::keyClick(window, Qt::Key_Escape);
        QCOMPARE(window->property("tool").toString(), QString());
        QCOMPARE(text("measuring"), QString());
        QCOMPARE(text("hint"), QString());
        QCOMPARE(drawn().size(), 3);
        // Without a tool, a drag over a measurement changes the brightness.
        drag(place(0.5, 0.5), place(1.5, 0.5));
        QVERIFY(backend.windowWidth() < width);
        QCOMPARE(m.count(), 3);
        QTest::keyClick(window, Qt::Key_R);

        // They belong to their slice, and are listed as elsewhere meanwhile.
        QTest::keyClick(window, Qt::Key_Up);
        QVERIFY(drawn().isEmpty());
        QCOMPARE(text("measured"), QString("3 on other slices"));
        QVERIFY2(text("selection0").endsWith(" · Axial, slice 3"), qPrintable(text("selection0")));
        QTest::keyClick(window, Qt::Key_Down);
        QCOMPARE(drawn().size(), 3);
        QVERIFY(!text("selection0").contains("slice"));
        // Zoomed in, they follow the slice.
        QTest::keyClick(window, Qt::Key_Plus);
        QTest::keyClick(window, Qt::Key_Plus);
        QCOMPARE(drawn().size(), 3);
        QTest::keyClick(window, Qt::Key_0);

        // With a tool, the ruler's end is picked up by its handle, which
        // selects it, and dragged: three pixels of 1 mm across.
        QTest::keyClick(window, Qt::Key_M);
        drag(place(0.5, 0.5), place(0.5, 2.5));
        QCOMPARE(m.count(), 3);
        QCOMPARE(m.selected(), 1);
        QVERIFY2(near(m.current()["length"].toDouble(), 3), qPrintable(text("selection0")));
        // A click on the region's label selects it and draws nothing.
        QPoint label;
        for (int y = 0; y < view->height() && label.isNull(); y += 4) {
            for (int x = 0; x < view->width() && label.isNull(); x += 4) {
                QVariantMap hit;
                QMetaObject::invokeMethod(view, "hit", Q_RETURN_ARG(QVariantMap, hit), Q_ARG(double, x), Q_ARG(double, y));
                if (hit.value("index", -1).toInt() == 0 && hit.value("handle").toInt() == -1)
                    label = view->mapToScene(QPointF(x, y)).toPoint();
            }
        }
        QVERIFY(!label.isNull());
        QTest::mouseMove(window, label);
        QTest::mouseClick(window, Qt::LeftButton, {}, label);
        QCOMPARE(m.selected(), 0);
        QCOMPARE(m.count(), 3);
        // Selected, the region's corners are handles: the bottom right one
        // drawn two pixels further, and the numbers follow.
        drag(place(3.6, 2.6), place(5.6, 2.6));
        QCOMPARE(m.count(), 3);
        QVERIFY(near(m.current()["points"].toList().value(1).toPointF().x(), 5.6));
        QVERIFY(m.current()["count"].toInt() > 5);

        // Ctrl+C copies them all as a table, and says so.
        QTest::keyClick(window, Qt::Key_C, Qt::ControlModifier);
        QCOMPARE(text("error"), QString("Copied 3 measurements"));
        QCOMPARE(QGuiApplication::clipboard()->text().count('\n'), 4);
        QCOMPARE(QGuiApplication::clipboard()->text(), m.table());

        // Delete removes the selected one, and Backspace too.
        QTest::keyClick(window, Qt::Key_Delete);
        QCOMPARE(m.count(), 2);
        QCOMPARE(m.current()["kind"].toString(), QString("ruler"));
        QTest::keyClick(window, Qt::Key_Backspace);
        QCOMPARE(m.count(), 1);
        QCOMPARE(m.current()["kind"].toString(), QString("angle"));
        QCOMPARE(drawn().size(), 1);
        QTest::keyClick(window, Qt::Key_C, Qt::ControlModifier);
        QCOMPARE(text("error"), QString("Copied 1 measurement"));
        // Shift+Delete removes them all.
        drag(place(0.5, 4.5), place(2.5, 4.5));
        QCOMPARE(m.count(), 2);
        QTest::keyClick(window, Qt::Key_Delete, Qt::ShiftModifier);
        QCOMPARE(m.count(), 0);
        QVERIFY(drawn().isEmpty());
        QCOMPARE(text("measured"), QString());
        QCOMPARE(text("selection0"), QString());

        // After an explicit discard, the next scan starts without any.
        drag(place(0.5, 4.5), place(2.5, 4.5));
        QCOMPARE(m.count(), 1);
        QTest::keyClick(window, Qt::Key_O);
        auto *question = window->findChild<QObject *>("unsavedQuestion");
        QVERIFY(question);
        QTRY_VERIFY(question->property("opened").toBool());
        auto *discard = item(question->property("contentItem").value<QQuickItem *>(), "questionOther");
        QVERIFY(discard && discard->isVisible());
        QTest::mouseClick(window, Qt::LeftButton, {}, discard->mapToScene(discard->boundingRect().center()).toPoint());
        QTRY_COMPARE(picker.asked, 1);
        emit picker.openSelected(QUrl::fromLocalFile(dir.path() + "/grid.nii"));
        QTRY_COMPARE(m.count(), 0);
        QVERIFY(drawn().isEmpty());

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }

    void windowMeasuresInTheGrid() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        QVERIFY(write(dir.path() + "/grid.nii", niftiOf(grid(8, 6, 4, 1, 2, 3))));
        FakePicker picker;
        Backend backend(&picker);
        backend.openPath(dir.path() + "/grid.nii");
        QTRY_VERIFY(backend.loaded());
        backend.setLayout(1);

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QQuickItem *root = window->contentItem();
        Measurements &m = *backend.measurements();

        QQuickItem *views[3];
        for (int plane = 0; plane < 3; ++plane) {
            views[plane] = item(root, QString("pane%1.view").arg(plane));
            QVERIFY(views[plane] && views[plane]->isVisible());
        }
        auto place = [&](int plane, double column, double row) {
            QPointF at;
            QMetaObject::invokeMethod(views[plane], "fromImage", Q_RETURN_ARG(QPointF, at), Q_ARG(double, column), Q_ARG(double, row));
            return views[plane]->mapToScene(at).toPoint();
        };
        auto drag = [&](QPoint from, QPoint to) {
            QTest::mouseMove(window, from);
            QTest::mousePress(window, Qt::LeftButton, {}, from);
            QTest::mouseMove(window, (from + to) / 2);
            QTest::mouseMove(window, to);
            QTest::mouseRelease(window, Qt::LeftButton, {}, to);
        };
        auto drawn = [&] {
            QList<int> counts;
            for (auto *view : views)
                counts << int(view->property("annotations").toList().size());
            return counts;
        };
        auto slices = [&] {
            return QList<int>({backend.planeView(0)->slice(), backend.planeView(1)->slice(), backend.planeView(2)->slice()});
        };
        auto text = [&](const QString &name) {
            QQuickItem *line = item(root, name);
            return line && line->isVisible() ? plain(line->property("text").toString()) : QString();
        };
        // The point is in the middle: x 4, y 3, z 2.
        QCOMPARE(slices(), QList<int>({2, 3, 4}));

        // With a tool, a drag in a pane draws in it rather than pointing.
        // A region on the sagittal slice, whose pixels are 2 by 3 mm.
        QTest::keyClick(window, Qt::Key_G);
        QCOMPARE(text("measuring"), QString("Region"));
        QCOMPARE(text("hint"), QString("Region: drag across the ellipse, Shift for a circle"));
        drag(place(2, 0.4, 0.4), place(2, 2.6, 2.6));
        QCOMPARE(slices(), QList<int>({2, 3, 4}));
        QCOMPARE(m.count(), 1);
        QCOMPARE(m.current()["plane"].toInt(), 2);
        QCOMPARE(m.current()["slice"].toInt(), 4);
        // Round (y 1, z 2) of x = 4: 214 and its neighbours.
        QCOMPARE(m.current()["mean"].toDouble(), 214.0);
        // An angle on the coronal slice.
        QTest::keyClick(window, Qt::Key_A);
        drag(place(1, 6.5, 1.5), place(1, 3.5, 1.5));
        QCOMPARE(m.unfinished(), 1);
        QTest::mouseMove(window, place(1, 3.5, 3.5));
        QTest::mouseClick(window, Qt::LeftButton, {}, place(1, 3.5, 3.5));
        QCOMPARE(m.unfinished(), -1);
        // Three pixels of 1 mm across, two of 3 mm down.
        QVERIFY(std::abs(m.current()["degrees"].toDouble() - 90) < 0.5);
        // A ruler on the axial slice.
        QTest::keyClick(window, Qt::Key_M);
        drag(place(0, 0.5, 0.5), place(0, 3.5, 2.5));
        QVERIFY(std::abs(m.current()["length"].toDouble() - 5) < 0.2);
        QCOMPARE(slices(), QList<int>({2, 3, 4}));
        QCOMPARE(drawn(), QList<int>({1, 1, 1}));
        // What shows is labelled where it is, and the label in the large
        // pane says all there is to say of a ruler.
        QCOMPARE(text("measured"), QString());
        QCOMPARE(text("selection0"), QString());

        // Its end is dragged by its handle, in its pane.
        drag(place(0, 3.5, 2.5), place(0, 3.5, 0.5));
        QCOMPARE(m.count(), 3);
        QVERIFY(std::abs(m.current()["length"].toDouble() - 3) < 0.2);

        // Pointing elsewhere moves the other two panes off their slices, and
        // pointing back brings their measurements back.
        QTest::keyClick(window, Qt::Key_M);
        QTest::mouseMove(window, place(0, 0.5, 0.5));
        QTest::mouseClick(window, Qt::LeftButton, {}, place(0, 0.5, 0.5));
        QCOMPARE(slices(), QList<int>({2, 0, 0}));
        QCOMPARE(drawn(), QList<int>({1, 0, 0}));
        QCOMPARE(text("measured"), QString("2 on other slices"));
        QTest::mouseClick(window, Qt::LeftButton, {}, place(0, 4.5, 3.5));
        QCOMPARE(slices(), QList<int>({2, 3, 4}));
        QCOMPARE(drawn(), QList<int>({1, 1, 1}));

        // Delete removes the selected one; Shift+Delete the rest.
        QTest::keyClick(window, Qt::Key_Delete);
        QCOMPARE(drawn(), QList<int>({0, 1, 1}));
        QCOMPARE(m.current()["kind"].toString(), QString("angle"));
        // The selected one is now in a small pane, whose label may be brief,
        // so the corner says it in full.
        QVERIFY2(text("selection0").startsWith("Angle "), qPrintable(text("selection0")));
        QTest::keyClick(window, Qt::Key_Delete, Qt::ShiftModifier);
        QCOMPARE(drawn(), QList<int>({0, 0, 0}));

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }

    void backendGivesTheScanDetails() {
        Backend backend;
        QVERIFY(backend.details().isEmpty());
        QVERIFY(!backend.located());

        // A DICOM series of two slices: its details in the order volume.h
        // lists them, where its first voxel lies, and its values after the
        // rescale (2x + 10).
        QTemporaryDir dir;
        DicomOptions o;
        o.extra = {{0x0008, 0x0070, "LO", "Siemens"},
                   {0x0010, 0x0010, "PN", "Doe^Jane"},
                   {0x0010, 0x0040, "CS", "F"},
                   {0x0018, 0x0080, "DS", "2300"}};
        o.position = "-10\\-20\\9";
        o.value = 9;
        QVERIFY(write(dir.path() + "/2.dcm", dicom(o)));
        o.position = "-10\\-20\\5";
        o.value = 7;
        QVERIFY(write(dir.path() + "/1.dcm", dicom(o)));
        backend.openPath(dir.path() + "/1.dcm");
        QTRY_VERIFY(backend.loaded());
        QCOMPARE(backend.depth(), 2);
        QCOMPARE(backend.details(),
                 QVariantList({QVariantMap{{"key", "patient-name"}, {"value", "Doe, Jane"}},
                               QVariantMap{{"key", "patient-sex"}, {"value", "F"}},
                               QVariantMap{{"key", "series-description"}, {"value", "T2 phantom"}},
                               QVariantMap{{"key", "modality"}, {"value", "MR"}},
                               QVariantMap{{"key", "tr"}, {"value", "2300"}},
                               QVariantMap{{"key", "slice-thickness"}, {"value", "4"}},
                               QVariantMap{{"key", "manufacturer"}, {"value", "Siemens"}}}));
        QVERIFY(backend.located());
        QCOMPARE(backend.origin(), QVariantList({-10.0, -20.0, 5.0}));
        QCOMPARE(backend.valueMin(), 24.0);
        QCOMPARE(backend.valueMax(), 28.0);

        // A NIfTI file says less about the patient, and more about how it
        // is stored. Its x and y run right and to the front, so the grid
        // starts at the file's far corner.
        QVERIFY(write(dir.path() + "/scan.nii", nifti(true)));
        backend.openPath(dir.path() + "/scan.nii");
        QTRY_COMPARE(backend.fileName(), QString("scan.nii"));
        QCOMPARE(backend.details(),
                 QVariantList({QVariantMap{{"key", "description"}, {"value", "T1 phantom"}},
                               QVariantMap{{"key", "data-type"}, {"value", "int16"}},
                               QVariantMap{{"key", "space"}, {"value", "scanner"}}}));
        QVERIFY(backend.located());
        QCOMPARE(backend.origin(), QVariantList({-3.0, -4.0, 0.0}));
        QCOMPARE(backend.valueMin(), 0.0);
        QCOMPARE(backend.valueMax(), 23.0);

        // Without a position, the scan isn't placed.
        QVERIFY(write(dir.path() + "/bare.nii", nifti(false)));
        backend.openPath(dir.path() + "/bare.nii");
        QTRY_COMPARE(backend.fileName(), QString("bare.nii"));
        QVERIFY(!backend.located());
    }

    void detailsPanelSaysWhatTheFileSays() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        FakePicker picker;
        Backend backend(&picker);

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        auto *details = window->findChild<QObject *>("details");
        QVERIFY(details);
        auto text = [&](const QString &name) {
            QQuickItem *found = item(window->contentItem(), name);
            return found ? plain(found->property("text").toString()) : QString("(no %1)").arg(name);
        };

        // With nothing open there is nothing to tell.
        QTest::keyClick(window, Qt::Key_I);
        QTest::qWait(50);
        QVERIFY(!details->property("visible").toBool());

        // A NIfTI file: the grid, and the little its header says.
        QVERIFY(write(dir.path() + "/scan.nii", nifti(true)));
        emit picker.openSelected(QUrl::fromLocalFile(dir.path() + "/scan.nii"));
        QTRY_VERIFY(backend.loaded());
        QTest::keyClick(window, Qt::Key_I);
        QTRY_VERIFY(details->property("opened").toBool());
        QCOMPARE(text("detail-file"), QString("scan.nii"));
        QCOMPARE(text("detail-size"), QString("4 × 3 × 2 voxels"));
        QCOMPARE(text("detail-voxel-size"), QString("1 × 2 × 3 mm"));
        QCOMPARE(text("detail-field-of-view"), QString("4 × 6 × 6 mm"));
        QCOMPARE(text("detail-values"), QString("0 to 23"));
        QCOMPARE(text("detail-first-voxel"), QString("3 mm right, 4 mm anterior, 0 mm superior"));
        QCOMPARE(text("detail-description"), QString("T1 phantom"));
        QCOMPARE(text("detail-data-type"), QString("int16"));
        QCOMPARE(text("detail-space-label"), QString("Coordinates relative to"));
        QCOMPARE(text("detail-space"), QString("The scanner"));
        // A single volume isn't counted, and sections with nothing in them
        // aren't there at all.
        QVERIFY(!item(window->contentItem(), "detail-volumes"));
        QVERIFY(item(window->contentItem(), "section-study"));
        QVERIFY(item(window->contentItem(), "section-scan"));
        for (const char *empty : {"section-patient", "section-acquisition", "section-scanner"})
            QVERIFY2(!item(window->contentItem(), empty), empty);
        // The keys that walk the scan don't while it is open; Escape closes it.
        const int slice = backend.slice();
        QTest::keyClick(window, Qt::Key_Down);
        QCOMPARE(backend.slice(), slice);
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!details->property("visible").toBool());

        // A DICOM image says much more, and each value is written for people.
        DicomOptions o;
        o.extra = {{0x0008, 0x0020, "DA", "20130717"},
                   {0x0008, 0x0030, "TM", "141500"},
                   {0x0008, 0x0070, "LO", "Siemens"},
                   {0x0010, 0x0010, "PN", "Doe^Jane"},
                   {0x0010, 0x0030, "DA", "19660101"},
                   {0x0010, 0x0040, "CS", "F"},
                   {0x0010, 0x1010, "AS", "042Y"},
                   {0x0018, 0x0080, "DS", "2300"},
                   {0x0018, 0x0081, "DS", "2.98"},
                   {0x0018, 0x0087, "DS", "15000"},
                   {0x0018, 0x0095, "DS", "130"},
                   {0x0018, 0x1314, "DS", "9"},
                   {0x0018, 0x5100, "CS", "HFS"}};
        QVERIFY(write(dir.path() + "/1.dcm", dicom(o)));
        emit picker.openSelected(QUrl::fromLocalFile(dir.path() + "/1.dcm"));
        QTRY_COMPARE(backend.fileName(), QString("1.dcm"));
        QTest::keyClick(window, Qt::Key_I);
        QTRY_VERIFY(details->property("opened").toBool());
        QCOMPARE(text("detail-patient-name"), QString("Doe, Jane"));
        QCOMPARE(text("detail-patient-sex"), QString("Female"));
        QCOMPARE(text("detail-patient-age"), QString("42 years"));
        QCOMPARE(text("detail-patient-birth-date"), QString("1/1/1966"));
        QCOMPARE(text("detail-study-date"), QString("7/17/2013"));
        QVERIFY2(text("detail-study-time").startsWith("2:15"), qPrintable(text("detail-study-time")));
        QCOMPARE(text("detail-modality"), QString("Magnetic resonance (MR)"));
        QCOMPARE(text("detail-patient-position"), QString("Head first, supine"));
        QCOMPARE(text("detail-tr-label"), QString("Repetition time (TR)"));
        QCOMPARE(text("detail-tr"), QString("2,300 ms"));
        QCOMPARE(text("detail-te"), QString("2.98 ms"));
        QCOMPARE(text("detail-flip-angle"), QString("9°"));
        QCOMPARE(text("detail-pixel-bandwidth"), QString("130 Hz/px"));
        QCOMPARE(text("detail-field-strength"), QString("1.5 T"));
        QCOMPARE(text("detail-slice-thickness"), QString("4 mm"));
        QCOMPARE(text("detail-manufacturer"), QString("Siemens"));
        for (const char *section : {"section-patient", "section-study", "section-acquisition", "section-scan", "section-scanner"})
            QVERIFY2(item(window->contentItem(), section), section);
        // The NIfTI file's own details are gone with it.
        QVERIFY(!item(window->contentItem(), "detail-data-type"));
        QTest::keyClick(window, Qt::Key_I);
        QTRY_VERIFY(!details->property("visible").toBool());

        // In the smallest window it scrolls, and the window's keys stay put.
        window->resize(720, 600);
        QTest::keyClick(window, Qt::Key_I);
        QTRY_VERIFY(details->property("opened").toBool());
        auto *view = item(window->contentItem(), "detailsView");
        QVERIFY(view);
        QTRY_VERIFY(view->property("contentHeight").toDouble() > view->height());
        QCOMPARE(view->property("contentY").toDouble(), 0.0);
        QTest::keyClick(window, Qt::Key_PageDown);
        QVERIFY(view->property("contentY").toDouble() > 0);
        QTest::keyClick(window, Qt::Key_End);
        QCOMPARE(view->property("contentY").toDouble(), view->property("contentHeight").toDouble() - view->height());
        QTest::keyClick(window, Qt::Key_K);
        QVERIFY(view->property("contentY").toDouble() < view->property("contentHeight").toDouble() - view->height());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!details->property("visible").toBool());

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }

    void resampleFollowsObliqueScans() {
        // A scan turned a quarter turn about the patient's long axis: its x
        // runs to the back and its y to the right, from 3 mm to the left.
        // Fixed voxel (x, y, z) is then its voxel (y, 3 - x, z).
        Volume fixed = grid(4, 4, 2, 1, 1, 1);
        fixed.located = true;
        Volume turned = grid(4, 4, 2, 1, 1, 1);
        turned.located = true;
        turned.origin[0] = 3;
        const double axes[3][3] = {{0, 1, 0}, {-1, 0, 0}, {0, 0, 1}};
        std::copy_n(&axes[0][0], 9, &turned.axes[0][0]);
        qsizetype covered = -1;
        auto out = scan::resample(turned, fixed, 0, &covered);
        QCOMPARE(covered, qsizetype(32));
        for (int z = 0; z < 2; ++z)
            for (int y = 0; y < 4; ++y)
                for (int x = 0; x < 4; ++x)
                    QCOMPARE(out->at(x, y, z), turned.at(y, 3 - x, z));

        // Its points in the patient follow the turn, both ways.
        const std::array<double, 3> mm = scan::toPatient(turned, 1, 2, 1);
        QCOMPARE(QList<double>(mm.begin(), mm.end()), QList<double>({1, 1, 1}));
        const std::array<double, 3> back = scan::toVoxel(turned, {1, 1, 1});
        QCOMPARE(QList<double>(back.begin(), back.end()), QList<double>({1, 2, 1}));

        // Far apart, it covers none of the first.
        turned.origin[0] = 300;
        scan::resample(turned, fixed, 0, &covered);
        QCOMPARE(covered, qsizetype(0));

        // A file tilted 10 degrees about the left-right axis keeps the way
        // its axes truly run: y to the back and up, z up and to the front.
        const double c = std::cos(qDegreesToRadians(10.0)), s = std::sin(qDegreesToRadians(10.0));
        QByteArray bytes = nifti(false);
        const float rows[3][4] = {{-1, 0, 0, 0}, {0, float(-2 * c), float(3 * s), 0}, {0, float(2 * s), float(3 * c), 0}};
        putSform(bytes, rows);
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/tilted.nii", bytes));
        const LoadResult result = loadScan(dir.path() + "/tilted.nii");
        QVERIFY(result.volume);
        const double expected[3][3] = {{1, 0, 0}, {0, c, s}, {0, -s, c}};
        for (int a = 0; a < 3; ++a)
            for (int b = 0; b < 3; ++b)
                QVERIFY2(std::abs(result.volume->axes[a][b] - expected[a][b]) < 1e-6, qPrintable(QString("axis %1, %2").arg(a).arg(b)));
    }

    void backendOpensASecondScanOnTheFirstsGrid() {
        QTemporaryDir dir;
        const QString t1 = dir.path() + "/t1.nii", flair = dir.path() + "/flair.nii";
        QVERIFY(write(t1, placedNifti(1, 2, 3, {0, 0, 0}, "T1")));
        // Voxels twice as wide across, from 1 mm further left: the first's
        // voxel x lies at (x - 1) / 2 of the second's.
        QVERIFY(write(flair, placedNifti(2, 2, 3, {1, 0, 0}, "FLAIR")));
        FakePicker picker;
        Backend backend(&picker);
        // Nothing to compare with yet.
        backend.chooseSecondScan();
        QCOMPARE(picker.askedSecond, 0);
        backend.openPath(t1);
        QTRY_VERIFY(backend.loaded());

        // The dialog for a second scan is its own, and what it picks never
        // replaces the first.
        QSignalSpy scanned(&backend, &Backend::scanChanged);
        backend.chooseSecondScan();
        QCOMPARE(picker.askedSecond, 1);
        QCOMPARE(picker.asked, 0);
        emit picker.secondSelected(QUrl::fromLocalFile(flair));
        QVERIFY(backend.secondLoading());
        QVERIFY(backend.loaded());
        QTRY_VERIFY(backend.secondLoaded());
        QVERIFY(!backend.secondLoading());
        QCOMPARE(scanned.size(), 0);
        QCOMPARE(backend.description(), QString("T1"));
        QCOMPARE(backend.secondName(), QString("FLAIR"));
        QCOMPARE(backend.secondSeriesIndex(), -1);
        QVERIFY(!backend.linedUpByCenters());
        QCOMPARE(backend.error(), QString());
        QCOMPARE(backend.compareMode(), int(Backend::SideBySide));

        // On the first's grid, every voxel the same place in the patient.
        const Volume *second = backend.second();
        QCOMPARE(QList<int>({second->nx, second->ny, second->nz}), QList<int>({4, 3, 2}));
        QCOMPARE(QList<double>({second->sx, second->sy, second->sz}), QList<double>({1, 2, 3}));
        QCOMPARE(second->at(1, 1, 1), 16.0f);
        QCOMPARE(second->at(3, 2, 1), 21.0f);
        QCOMPARE(second->at(2, 1, 1), 16.5f);

        // The pointer reads both, and where it is.
        backend.setSlice(1);
        QVariantMap voxel = backend.probe(3.5, 2.5);
        QCOMPARE(voxel.value("value").toFloat(), 23.0f);
        QCOMPARE(voxel.value("second").toFloat(), 21.0f);
        QCOMPARE(voxel.value("column").toDouble(), 3.5);
        QCOMPARE(voxel.value("row").toDouble(), 2.5);

        // Each has its own window. Told which, the keys change that one;
        // otherwise the pointer's pane side by side, the second alone, and
        // the first in any other way of showing them.
        const double width = backend.windowWidth(), level = backend.windowLevel();
        const double secondWidth = backend.secondWindowWidth(), secondLevel = backend.secondWindowLevel();
        QCOMPARE(backend.windowScan(), 0);
        backend.brighten(0.1, 1);
        QCOMPARE(backend.secondWindowLevel(), secondLevel - 0.1 * secondWidth);
        QCOMPARE(backend.windowLevel(), level);
        backend.sharpen(2, 1);
        QCOMPARE(backend.secondWindowWidth(), secondWidth / 2);
        QCOMPARE(backend.windowWidth(), width);
        backend.setHoveredScan(1);
        QCOMPARE(backend.windowScan(), 1);
        backend.resetWindow();
        QCOMPARE(backend.secondWindowWidth(), secondWidth);
        QCOMPARE(backend.secondWindowLevel(), secondLevel);
        backend.brighten(0.1);
        QVERIFY(backend.secondWindowLevel() < secondLevel);
        QCOMPARE(backend.windowLevel(), level);
        backend.setCompareMode(Backend::Overlay);
        QCOMPARE(backend.windowScan(), 0);
        backend.brighten(0.1);
        QVERIFY(backend.windowLevel() < level);
        backend.setCompareMode(Backend::SecondAlone);
        QCOMPARE(backend.windowScan(), 1);
        backend.resetWindow(0);
        backend.resetWindow(1);
        QCOMPARE(backend.windowLevel(), level);
        QCOMPARE(backend.secondWindowLevel(), secondLevel);

        // The overlay's strength stays within 0 and 100 percent.
        QCOMPARE(backend.overlayOpacity(), 50);
        backend.setOverlayOpacity(140);
        QCOMPARE(backend.overlayOpacity(), 100);
        backend.setOverlayOpacity(-10);
        QCOMPARE(backend.overlayOpacity(), 0);
        backend.setOverlayOpacity(30);
        QCOMPARE(backend.overlayOpacity(), 30);

        // Closed, the pointer reads the first alone again.
        QSignalSpy seconds(&backend, &Backend::secondChanged);
        backend.closeSecond();
        QCOMPARE(seconds.size(), 1);
        QVERIFY(!backend.secondLoaded());
        QCOMPARE(backend.secondName(), QString());
        QVERIFY(!backend.probe(3.5, 2.5).contains("second"));
        QCOMPARE(backend.windowScan(), 0);
        backend.closeSecond();
        QCOMPARE(seconds.size(), 1);
    }

    void backendComparesAnotherSeriesUntilTheFirstIsReplaced() {
        QTemporaryDir dir;
        DicomOptions o;
        o.series = "1.1"; o.seriesNumber = 1; o.description = "T1"; o.value = 5;
        QVERIFY(write(dir.path() + "/a.dcm", dicom(o)));
        QVERIFY(write(dir.path() + "/b.dcm", [&] { o.position = "0\\0\\4"; return dicom(o); }()));
        o.series = "2.2"; o.seriesNumber = 2; o.description = "FLAIR"; o.value = 9;
        o.position = "0\\0\\0";
        QVERIFY(write(dir.path() + "/c.dcm", dicom(o)));
        Backend backend;
        backend.openPath(dir.path());
        QTRY_VERIFY(backend.loaded());
        QCOMPARE(backend.seriesIndex(), 0);

        // Another series of the study, as the second scan.
        backend.chooseSecondSeries(1);
        QTRY_VERIFY(backend.secondLoaded());
        QCOMPARE(backend.secondName(), QString("FLAIR"));
        QCOMPARE(backend.secondSeriesIndex(), 1);
        QCOMPARE(backend.seriesIndex(), 0);

        // Another first scan, even another series of the same study, takes
        // the second with it: it was lined up with the one that went.
        QSignalSpy seconds(&backend, &Backend::secondChanged);
        backend.chooseSeries(1);
        QTRY_COMPARE(backend.seriesIndex(), 1);
        QVERIFY(!backend.secondLoaded());
        QCOMPARE(backend.secondSeriesIndex(), -1);
        QCOMPARE(seconds.size(), 1);

        // So does one still being read when the first is replaced.
        backend.chooseSecondSeries(0);
        backend.openPath(dir.path());
        QTRY_VERIFY(!backend.loading() && !backend.secondLoading());
        QVERIFY(!backend.secondLoaded());

        // One asked for while the first is still being read waits for it,
        // and is compared with that.
        backend.chooseSeries(1);
        QVERIFY(backend.loading());
        backend.openSecondPath(dir.path(), "1.1");
        QVERIFY(backend.secondLoading());
        QTRY_VERIFY(backend.secondLoaded());
        QCOMPARE(backend.seriesIndex(), 1);
        QCOMPARE(backend.secondSeriesIndex(), 0);
        QCOMPARE(backend.secondName(), QString("T1"));
    }

    void backendSaysHowTwoScansLineUp() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/t1.nii", placedNifti(1, 2, 3, {0, 0, 0}, "T1")));
        // No sform or qform: it doesn't say where it lies.
        QVERIFY(write(dir.path() + "/bare.nii", nifti(false)));
        QVERIFY(write(dir.path() + "/far.nii", placedNifti(1, 2, 3, {500, 0, 0}, "Elsewhere")));
        Backend backend;
        backend.openPath(dir.path() + "/t1.nii");
        QTRY_VERIFY(backend.loaded());

        backend.openSecondPath(dir.path() + "/bare.nii");
        QTRY_VERIFY(backend.secondLoaded());
        QVERIFY(backend.linedUpByCenters());
        QCOMPARE(backend.secondName(), QString("T1 phantom"));

        // Two scans that lie apart show nothing together, which is said; the
        // second already open stays.
        backend.openSecondPath(dir.path() + "/far.nii");
        QTRY_VERIFY(!backend.secondLoading());
        QCOMPARE(backend.error(), QString("apart"));
        QVERIFY(backend.secondLoaded());
        QCOMPARE(backend.secondName(), QString("T1 phantom"));
        backend.closeSecond();
        backend.openSecondPath(dir.path() + "/far.nii");
        QTRY_VERIFY(!backend.secondLoading());
        QCOMPARE(backend.error(), QString("apart"));
        QVERIFY(!backend.secondLoaded());
        // One that can't be read is said the way a first is.
        backend.openSecondPath(dir.path() + "/missing.nii");
        QTRY_VERIFY(!backend.secondLoading());
        QCOMPARE(backend.error(), QString("missing"));
        backend.openSecondPath(dir.path() + "/t1.nii");
        QTRY_VERIFY(backend.secondLoaded());
        QCOMPARE(backend.error(), QString());
        QVERIFY(!backend.linedUpByCenters());
    }

    void backendCyclesHowThePairShows() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/t1.nii", placedNifti(1, 2, 3, {0, 0, 0}, "T1")));
        QVERIFY(write(dir.path() + "/flair.nii", placedNifti(1, 2, 3, {0, 0, 0}, "FLAIR")));
        Backend backend;
        backend.openPath(dir.path() + "/t1.nii");
        QTRY_VERIFY(backend.loaded());
        // Without a second scan there is nothing to cycle.
        backend.cycleCompare();
        QCOMPARE(backend.compareMode(), int(Backend::SideBySide));
        backend.openSecondPath(dir.path() + "/flair.nii");
        QTRY_VERIFY(backend.secondLoaded());

        // One plane: side by side, overlay, the second alone, the first alone.
        QSignalSpy changed(&backend, &Backend::compareChanged);
        QList<int> modes;
        for (int i = 0; i < 5; ++i) {
            backend.cycleCompare();
            modes << backend.compareMode();
        }
        QCOMPARE(modes, QList<int>({1, 2, 3, 0, 1}));
        QCOMPARE(changed.size(), 5);

        // The grid has no room side by side: it overlays them instead, and
        // cycling passes side by side over.
        backend.setCompareMode(Backend::SideBySide);
        backend.setLayout(1);
        QCOMPARE(backend.compareMode(), int(Backend::Overlay));
        modes.clear();
        for (int i = 0; i < 4; ++i) {
            backend.cycleCompare();
            modes << backend.compareMode();
        }
        QCOMPARE(modes, QList<int>({2, 3, 1, 2}));
        backend.setCompareMode(Backend::SideBySide);
        QCOMPARE(backend.compareMode(), int(Backend::Overlay));
        backend.setLayout(0);
        QCOMPARE(backend.compareMode(), int(Backend::Overlay));

        // A second scan opened in the grid starts overlaid, and one opened in
        // place of another keeps how the pair was showing.
        backend.closeSecond();
        backend.setLayout(1);
        backend.openSecondPath(dir.path() + "/flair.nii");
        QTRY_VERIFY(backend.secondLoaded());
        QCOMPARE(backend.compareMode(), int(Backend::Overlay));
        backend.cycleCompare();
        backend.openSecondPath(dir.path() + "/t1.nii");
        QTRY_COMPARE(backend.secondName(), QString("T1"));
        QCOMPARE(backend.compareMode(), int(Backend::SecondAlone));
    }

    void overlayBlendsTheSecondScan() {
        // The first is all one gray; the second's axial slice 1 holds 100 to
        // 123, seen through a window from 110 to 130.
        Volume first = grid(4, 3, 2, 1, 1, 1);
        first.voxels.fill(50);
        Volume top = grid(4, 3, 2, 1, 1, 1);
        const QImage base = scan::renderSlice(first, 0, 1, 0, 50, 100);
        const int g = qGray(base.pixel(0, 0));
        QCOMPARE(g, 127);
        auto blended = [&](double opacity, bool colored, int plane = 0) {
            return scan::overlay(base, top, plane, 1, 120, 20, opacity, colored);
        };

        // At 0% the first shows alone.
        for (bool colored : {true, false}) {
            const QImage none = blended(0, colored);
            for (int y = 0; y < 3; ++y)
                for (int x = 0; x < 4; ++x)
                    QCOMPARE(none.pixel(x, y), qRgb(g, g, g));
        }

        // In colour at 100%: see-through at and below the window's low end,
        // and from black through red, yellow and white above it.
        const QImage full = blended(1, true);
        QCOMPARE(full.pixel(0, 0), qRgb(g, g, g));
        QCOMPARE(full.pixel(0, 1), qRgb(g, g, g));
        QCOMPARE(full.pixel(1, 1), hotColor(0.05));
        QCOMPARE(full.pixel(3, 2), hotColor(0.65));
        QCOMPARE(hotColor(0.65), qRgb(255, 242, 0));
        // Halfway, each channel is halfway between the two.
        const QImage half = blended(0.5, true);
        QCOMPARE(half.pixel(3, 2), qRgb(qRound(g + (255 - g) * 0.5), qRound(g + (242 - g) * 0.5), qRound(g * 0.5)));
        QCOMPARE(half.pixel(0, 0), qRgb(g, g, g));

        // In gray at 100%, the second as it shows alone; halfway, the mean.
        const QImage alone = scan::renderSlice(top, 0, 1, 0, 120, 20);
        const QImage gray = blended(1, false);
        const QImage grayHalf = blended(0.5, false);
        for (int y = 0; y < 3; ++y) {
            for (int x = 0; x < 4; ++x) {
                const int a = qGray(alone.pixel(x, y));
                QCOMPARE(gray.pixel(x, y), qRgb(a, a, a));
                const int m = qRound(g + (a - g) * 0.5);
                QCOMPARE(grayHalf.pixel(x, y), qRgb(m, m, m));
            }
        }

        // The planes are laid out as renderSlice lays them: on the coronal
        // slice 1, the top row is the last z, so (3, 0) holds 113.
        QCOMPARE(scan::overlay(scan::renderSlice(first, 1, 1, 0, 50, 100), top, 1, 1, 120, 20, 1, true).pixel(3, 0),
                 hotColor(0.15));
    }

    void backendShowsThePairAsItsModeSays() {
        QTemporaryDir dir;
        const QString t1 = dir.path() + "/t1.nii";
        QVERIFY(write(t1, placedNifti(1, 2, 3, {0, 0, 0}, "T1")));
        QVERIFY(write(dir.path() + "/flair.nii", placedNifti(2, 2, 3, {1, 0, 0}, "FLAIR")));
        Backend backend;
        backend.openPath(t1);
        QTRY_VERIFY(backend.loaded());
        backend.openSecondPath(dir.path() + "/flair.nii");
        QTRY_VERIFY(backend.secondLoaded());
        const LoadResult read = loadScan(t1);
        const Volume &first = *read.volume;
        const Volume &second = *backend.second();
        auto firstAlone = [&] {
            return scan::renderSlice(first, 0, backend.slice(), 0, backend.windowLevel(), backend.windowWidth());
        };
        auto secondAlone = [&] {
            return scan::renderSlice(second, 0, backend.slice(), 0, backend.secondWindowLevel(), backend.secondWindowWidth());
        };

        // Side by side, the plane's pane shows the first and the pane beside
        // it the second.
        QCOMPARE(backend.image(), firstAlone());
        QCOMPARE(backend.planeView(0)->secondImage(), secondAlone());
        backend.setCompareMode(Backend::Overlay);
        QCOMPARE(backend.image(), scan::overlay(firstAlone(), second, 0, backend.slice(), backend.secondWindowLevel(),
                                                backend.secondWindowWidth(), 0.5, true));
        backend.setOverlayColored(false);
        backend.setOverlayOpacity(100);
        QCOMPARE(backend.image().convertToFormat(QImage::Format_Grayscale8), secondAlone());
        backend.setOverlayOpacity(0);
        QCOMPARE(backend.image().convertToFormat(QImage::Format_Grayscale8), firstAlone());
        backend.setOverlayColored(true);
        backend.setOverlayOpacity(80);
        backend.setCompareMode(Backend::SecondAlone);
        QCOMPARE(backend.image(), secondAlone());
        backend.setCompareMode(Backend::FirstAlone);
        QCOMPARE(backend.image(), firstAlone());

        // Saved, the slice is what shows, overlay and all.
        backend.setCompareMode(Backend::Overlay);
        QVERIFY(backend.saveSlice(dir.path() + "/overlay.png"));
        QCOMPARE(QImage(dir.path() + "/overlay.png").convertToFormat(QImage::Format_RGB32),
                 scan::squarePixels(first, 0, backend.image()).convertToFormat(QImage::Format_RGB32));
        // Side by side, the pane under the pointer.
        backend.setCompareMode(Backend::SideBySide);
        backend.setHoveredScan(1);
        QVERIFY(backend.saveSlice(dir.path() + "/second.png"));
        QCOMPARE(QImage(dir.path() + "/second.png").convertToFormat(QImage::Format_Grayscale8),
                 scan::squarePixels(first, 0, secondAlone()));
    }

    void backendDrawsOnlyWhatThePairShows() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/t1.nii", placedNifti(1, 2, 3, {0, 0, 0}, "T1")));
        QVERIFY(write(dir.path() + "/flair.nii", placedNifti(1, 2, 3, {0, 0, 0}, "FLAIR")));
        Backend backend;
        backend.openPath(dir.path() + "/t1.nii");
        QTRY_VERIFY(backend.loaded());
        backend.openSecondPath(dir.path() + "/flair.nii");
        QTRY_VERIFY(backend.secondLoaded());
        PlaneView *views[3] = {backend.planeView(0), backend.planeView(1), backend.planeView(2)};
        QList<std::shared_ptr<QSignalSpy>> images, seconds;
        for (PlaneView *view : views) {
            images << std::make_shared<QSignalSpy>(view, &PlaneView::imageChanged);
            seconds << std::make_shared<QSignalSpy>(view, &PlaneView::secondImageChanged);
        }
        auto drawn = [](const QList<std::shared_ptr<QSignalSpy>> &spies) {
            QList<int> counts;
            for (const auto &spy : spies)
                counts << int(spy->size());
            return counts;
        };

        // Side by side, only the active plane is drawn, once for each pane.
        QVERIFY(!views[0]->secondImage().isNull());
        QVERIFY(views[1]->secondImage().isNull());
        QVERIFY(views[1]->image().isNull());
        backend.brighten(0.1, 1);
        QCOMPARE(drawn(images), QList<int>({1, 0, 0}));
        QCOMPARE(drawn(seconds), QList<int>({1, 0, 0}));
        // The overlay's strength and colours change nothing that shows here.
        backend.setOverlayOpacity(30);
        backend.setOverlayColored(false);
        backend.setOverlayColored(true);
        QCOMPARE(drawn(images), QList<int>({1, 0, 0}));
        // Overlaid, one picture per plane, and the second's own isn't drawn.
        backend.setCompareMode(Backend::Overlay);
        backend.setOverlayOpacity(40);
        backend.setOverlayColored(false);
        QCOMPARE(drawn(images), QList<int>({4, 0, 0}));
        QCOMPARE(drawn(seconds), QList<int>({1, 0, 0}));
        // Stepping through the slices draws one picture a slice.
        backend.step(-1);
        QCOMPARE(drawn(images), QList<int>({5, 0, 0}));
        // The grid draws the other two planes once, overlaid.
        backend.setLayout(1);
        QCOMPARE(drawn(images), QList<int>({5, 1, 1}));
        QCOMPARE(drawn(seconds), QList<int>({1, 0, 0}));
        QCOMPARE(views[1]->image().format(), QImage::Format_RGB32);
        backend.setCompareMode(Backend::SideBySide);
        QCOMPARE(drawn(images), QList<int>({5, 1, 1}));
    }

    void windowComparesTwoScans() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        QVERIFY(write(dir.path() + "/t1.nii", placedNifti(1, 2, 3, {0, 0, 0}, "T1")));
        // One voxel further left: the first's voxel x is its x - 1.
        QVERIFY(write(dir.path() + "/flair.nii", placedNifti(1, 2, 3, {1, 0, 0}, "FLAIR")));
        FakePicker picker;
        Backend backend(&picker);
        backend.openPath(dir.path() + "/t1.nii");
        QTRY_VERIFY(backend.loaded());

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QQuickItem *root = window->contentItem();
        auto text = [&](const QString &name) { return plain(item(root, name)->property("text").toString()); };

        auto *first = item(root, "view");
        auto *secondPane = item(root, "second");
        auto *second = item(root, "second.view");
        QVERIFY(first && secondPane && second);
        QVERIFY(!secondPane->isVisible());
        QVERIFY(!item(root, "compare")->isVisible());

        // D says how to open a second scan while there is none.
        QTest::keyClick(window, Qt::Key_D);
        QCOMPARE(text("error"), QString("Shift+O opens a second scan to compare with this one"));

        // Shift+O asks for it with its own dialog, and it opens beside the
        // first, at the same size.
        QTest::keyClick(window, Qt::Key_O, Qt::ShiftModifier);
        QCOMPARE(picker.askedSecond, 1);
        QCOMPARE(picker.asked, 0);
        emit picker.secondSelected(QUrl::fromLocalFile(dir.path() + "/flair.nii"));
        QTRY_VERIFY(backend.secondLoaded());
        QTRY_VERIFY(secondPane->isVisible());
        QCOMPARE(second->size(), first->size());
        QVERIFY(second->mapToScene({0, 0}).x() > first->mapToScene({first->width(), 0}).x());
        // Each pane says its own scan's name and window in its own corner:
        // the first's plate, and the second pane's caption. Two panes side
        // by side say so themselves, and the keys are said for a while.
        const auto windowOf = [](double width, double level) {
            return QString("Window %1 · Level %2").arg(std::lround(width)).arg(std::lround(level));
        };
        QCOMPARE(text("window"), windowOf(backend.windowWidth(), backend.windowLevel()));
        QVERIFY(item(root, "second.caption")->isVisible());
        QCOMPARE(text("second.label"), windowOf(backend.secondWindowWidth(), backend.secondWindowLevel()));
        QVERIFY(!item(root, "secondName")->isVisible());
        QVERIFY(!item(root, "compare")->isVisible());
        QVERIFY(!item(root, "secondWindow")->isVisible());
        QVERIFY(!item(root, "linedUp")->isVisible());
        QVERIFY(!item(root, "fit")->isVisible());
        QCOMPARE(plain(window->property("hint").toString()), QString("D to change · F to fit by the pictures · Shift+D to close"));
        QVERIFY(item(root, "hint")->isVisible());
        QCOMPARE(text("hint").replace('\n', " · "), plain(window->property("hint").toString()));

        // Zoom and pan are shared, from the keys and from either pane.
        auto offset = [](QQuickItem *view) { return view->property("offset").toPointF(); };
        QTest::keyClick(window, Qt::Key_Plus);
        QCOMPARE(second->property("zoom").toDouble(), 1.25);
        QTest::keyClick(window, Qt::Key_Left, Qt::ShiftModifier);
        QVERIFY(!offset(first).isNull());
        QCOMPARE(offset(second), offset(first));
        auto place = [&](QQuickItem *view, double column, double row) {
            QPointF at;
            QMetaObject::invokeMethod(view, "fromImage", Q_RETURN_ARG(QPointF, at), Q_ARG(double, column), Q_ARG(double, row));
            return view->mapToScene(at).toPoint();
        };
        QTest::keyClick(window, Qt::Key_0);
        const QPoint middle = place(second, 2, 1.5);
        QWheelEvent event(middle, window->mapToGlobal(middle), QPoint(), QPoint(0, 120), Qt::NoButton, Qt::ControlModifier,
                          Qt::NoScrollPhase, false);
        QGuiApplication::sendEvent(window, &event);
        QCOMPARE(second->property("zoom").toDouble(), 1.25);
        QCOMPARE(first->property("zoom").toDouble(), 1.25);
        QCOMPARE(offset(first), offset(second));
        QTest::keyClick(window, Qt::Key_0);
        QCOMPARE(second->property("zoom").toDouble(), 1.0);

        // The pointer in one pane is marked at the same place in the other,
        // and reads both scans.
        backend.setSlice(1);
        auto *marker = item(root, "second.marker");
        auto *firstMarker = item(root, "marker");
        QVERIFY(marker && firstMarker && !marker->isVisible());
        QTest::mouseMove(window, place(first, 3.5, 2.5));
        QTRY_VERIFY(marker->isVisible());
        QVERIFY(!firstMarker->isVisible());
        const QPointF ring = marker->mapToScene({marker->width() / 2, marker->height() / 2});
        QVERIFY((ring - QPointF(place(second, 3.5, 2.5))).manhattanLength() <= 2);
        QCOMPARE(text("probe").replace('\n', " · "), QString("Voxel 4, 3, 2 · Value 23, second scan 22"));

        // Brightness and contrast follow the pointer's pane; with Alt they
        // are always the second's.
        QTest::mouseMove(window, place(second, 1.5, 1.5));
        QCOMPARE(backend.hoveredScan(), 1);
        QTRY_VERIFY(firstMarker->isVisible());
        const double level = backend.windowLevel(), secondLevel = backend.secondWindowLevel();
        QTest::keyClick(window, Qt::Key_B);
        QVERIFY(backend.secondWindowLevel() < secondLevel);
        QCOMPARE(backend.windowLevel(), level);
        QTest::keyClick(window, Qt::Key_R);
        QCOMPARE(backend.secondWindowLevel(), secondLevel);
        QTest::mouseMove(window, place(first, 1.5, 1.5));
        QCOMPARE(backend.hoveredScan(), 0);
        QTest::keyClick(window, Qt::Key_B, Qt::AltModifier);
        QVERIFY(backend.secondWindowLevel() < secondLevel);
        QCOMPARE(backend.windowLevel(), level);
        QTest::keyClick(window, Qt::Key_R, Qt::AltModifier);
        QCOMPARE(backend.secondWindowLevel(), secondLevel);

        // D shows them overlaid, the second alone, the first alone, and side
        // by side again; , and . weaken and strengthen the overlay, and
        // Shift+H turns it gray.
        QTest::keyClick(window, Qt::Key_D);
        QCOMPARE(backend.compareMode(), int(Backend::Overlay));
        QVERIFY(!secondPane->isVisible());
        // One over the other, the second is named in the opposite corner,
        // with how the pair shows and its own window.
        QVERIFY(item(root, "secondName")->isVisible() && item(root, "compare")->isVisible());
        QCOMPARE(text("secondName"), QString("FLAIR"));
        QCOMPARE(text("compare"), QString("Overlay 50%"));
        QVERIFY(item(root, "secondWindow")->isVisible());
        QCOMPARE(text("secondWindow"), windowOf(backend.secondWindowWidth(), backend.secondWindowLevel()));
        QTest::keyClick(window, Qt::Key_Comma);
        QCOMPARE(backend.overlayOpacity(), 40);
        QTest::keyClick(window, Qt::Key_Period);
        QTest::keyClick(window, Qt::Key_Period);
        QCOMPARE(backend.overlayOpacity(), 60);
        QTest::keyClick(window, Qt::Key_H, Qt::ShiftModifier);
        QVERIFY(!backend.overlayColored());
        QCOMPARE(text("compare"), QString("Overlay 60% in gray"));
        QTest::keyClick(window, Qt::Key_H, Qt::ShiftModifier);
        QCOMPARE(text("compare"), QString("Overlay 60%"));
        QTest::keyClick(window, Qt::Key_D);
        QCOMPARE(text("compare"), QString("Second scan alone"));
        QTest::keyClick(window, Qt::Key_D);
        QCOMPARE(text("compare"), QString("First scan alone"));
        QTest::keyClick(window, Qt::Key_D);
        QCOMPARE(backend.compareMode(), int(Backend::SideBySide));
        QVERIFY(secondPane->isVisible());

        // The grid overlays them in all three planes, and D passes side by
        // side over there.
        QTest::keyClick(window, Qt::Key_V);
        QCOMPARE(backend.layout(), 1);
        QVERIFY(!secondPane->isVisible());
        QVERIFY(item(root, "compare")->isVisible());
        QCOMPARE(text("compare"), QString("Overlay 60%"));
        QCOMPARE(text("secondName"), QString("FLAIR"));
        QList<int> modes;
        for (int i = 0; i < 3; ++i) {
            QTest::keyClick(window, Qt::Key_D);
            modes << backend.compareMode();
        }
        QCOMPARE(modes, QList<int>({2, 3, 1}));
        for (int plane = 0; plane < 3; ++plane)
            QCOMPARE(backend.planeView(plane)->image().format(), QImage::Format_RGB32);
        QTest::keyClick(window, Qt::Key_V);
        QCOMPARE(backend.compareMode(), int(Backend::Overlay));

        // E saves what shows, overlay and all.
        QTest::keyClick(window, Qt::Key_E);
        emit picker.saveSelected(QUrl::fromLocalFile(dir.path() + "/saved.png"));
        QTRY_VERIFY(QFile::exists(dir.path() + "/saved.png"));
        QCOMPARE(QImage(dir.path() + "/saved.png").convertToFormat(QImage::Format_RGB32),
                 scan::squarePixels(*loadScan(dir.path() + "/t1.nii").volume, 0, backend.image()).convertToFormat(QImage::Format_RGB32));

        // Shift+D closes the second scan.
        QTest::keyClick(window, Qt::Key_D, Qt::ShiftModifier);
        QVERIFY(!backend.secondLoaded());
        QVERIFY(!item(root, "compare")->isVisible());
        QVERIFY(!item(root, "secondName")->isVisible());
        QVERIFY(text("window").startsWith("Window "));

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }

    void exportDrawsASecondScanOver() {
        QTemporaryDir dir;
        const QString t1 = dir.path() + "/t1.nii", flair = dir.path() + "/flair.nii";
        QVERIFY(write(t1, placedNifti(1, 2, 3, {0, 0, 0}, "T1")));
        QVERIFY(write(flair, placedNifti(2, 2, 3, {1, 0, 0}, "FLAIR")));
        QVERIFY(write(dir.path() + "/far.nii", placedNifti(1, 2, 3, {500, 0, 0}, "Elsewhere")));
        QByteArray out, errors;
        QCOMPARE(runOmari({"export", t1, dir.path() + "/plain.png", "--slice", "2"}, &out), 0);
        QCOMPARE(runOmari({"export", t1, dir.path() + "/over.png", "--slice", "2", "--overlay", flair, "--opacity", "70",
                           "--json"}, &out), 0);
        const QJsonObject overlay = QJsonDocument::fromJson(out).object().value("overlay").toObject();
        QCOMPARE(overlay.value("opacity").toInt(), 70);
        QCOMPARE(overlay.value("lined_up_by").toString(), QString("position"));

        // The second, on the first's grid, through its own window, in colour.
        const QImage plain = QImage(dir.path() + "/plain.png").convertToFormat(QImage::Format_RGB32);
        const QImage over = QImage(dir.path() + "/over.png").convertToFormat(QImage::Format_RGB32);
        QVERIFY(plain.size() == over.size() && plain != over);
        const LoadResult readA = loadScan(t1), readB = loadScan(flair);
        const Volume &a = *readA.volume;
        const Volume &b = *readB.volume;
        const QImage expected = scan::overlay(scan::renderSlice(a, 0, 1, 0, (a.high + a.low) / 2.0, a.high - a.low),
                                              *scan::resample(b, a), 0, 1, (b.high + b.low) / 2.0, b.high - b.low, 0.7, true);
        QCOMPARE(over, scan::squarePixels(a, 0, expected).convertToFormat(QImage::Format_RGB32));

        QCOMPARE(runOmari({"export", t1, dir.path() + "/x.png", "--overlay", flair, "--opacity", "150"}, &out, &errors), 1);
        QVERIFY(errors.contains("--opacity"));
        QCOMPARE(runOmari({"export", t1, dir.path() + "/x.png", "--overlay", dir.path() + "/far.nii"}, &out, &errors), 1);
        QVERIFY2(errors.contains("don't overlap"), errors.constData());
        QVERIFY(!QFile::exists(dir.path() + "/x.png"));
    }

    void uncoveredVoxelsHaveNoValue() {
        QTemporaryDir dir;
        const QString t1 = dir.path() + "/t1.nii", flair = dir.path() + "/flair.nii";
        QVERIFY(write(t1, placedNifti(1, 2, 3, {0, 0, 0}, "T1")));
        // One voxel further left, so it doesn't reach the first's column
        // x = 0, and its voxel x is the first's x + 1 elsewhere.
        QVERIFY(write(flair, placedNifti(1, 2, 3, {1, 0, 0}, "FLAIR")));
        Backend backend;
        backend.openPath(t1);
        QTRY_VERIFY(backend.loaded());
        backend.openSecondPath(flair);
        QTRY_VERIFY(backend.secondLoaded());
        const Volume &second = *backend.second();
        for (int z = 0; z < 2; ++z) {
            for (int y = 0; y < 3; ++y) {
                QVERIFY(std::isnan(second.at(0, y, z)));
                QCOMPARE(second.at(1, y, z), float(4 * y + 12 * z));
            }
        }
        // Its range is that of what it covers.
        QCOMPARE(second.min, 0.0f);
        QCOMPARE(second.max, 22.0f);

        // The pointer says the second has nothing there, rather than a number.
        backend.setSlice(1);
        const QVariantMap outside = backend.probe(0.5, 0.5);
        QCOMPARE(outside.value("value").toFloat(), 12.0f);
        QVERIFY(outside.value("outsideSecond").toBool());
        QVERIFY(!outside.contains("second"));
        const QVariantMap inside = backend.probe(1.5, 0.5);
        QCOMPARE(inside.value("second").toFloat(), 12.0f);
        QVERIFY(!inside.contains("outsideSecond"));

        // Alone, it is black there.
        backend.setCompareMode(Backend::SecondAlone);
        for (int row = 0; row < 3; ++row)
            QCOMPARE(qGray(backend.image().pixel(0, row)), 0);

        // Overlaid, the first shows there as it is, in gray as in colour and
        // however strong the overlay; elsewhere they mix.
        const LoadResult read = loadScan(t1);
        const QImage first = scan::renderSlice(*read.volume, 0, 1, 0, backend.windowLevel(), backend.windowWidth());
        const QImage alone = scan::renderSlice(second, 0, 1, 0, backend.secondWindowLevel(), backend.secondWindowWidth());
        backend.setCompareMode(Backend::Overlay);
        backend.setOverlayOpacity(100);
        for (bool colored : {false, true}) {
            backend.setOverlayColored(colored);
            for (int row = 0; row < 3; ++row) {
                const int g = qGray(first.pixel(0, row));
                QCOMPARE(backend.image().pixel(0, row), qRgb(g, g, g));
            }
        }
        backend.setOverlayColored(false);
        for (int row = 0; row < 3; ++row) {
            const int a = qGray(alone.pixel(1, row));
            QCOMPARE(backend.image().pixel(1, row), qRgb(a, a, a));
        }

        // A region across the edge counts in the second only the voxels it
        // reaches: columns 0 and 1 of the first, column 1 of the second.
        Measurements &m = *backend.measurements();
        m.add("region", 0, 1, {QPointF(0, 0), QPointF(2, 3)});
        QCOMPARE(m.current()["count"].toInt(), 6);
        QCOMPARE(m.current()["mean"].toDouble(), 16.5);
        const QVariantMap there = m.current()["second"].toMap();
        QCOMPARE(there["count"].toInt(), 3);
        QCOMPARE(there["mean"].toDouble(), 16.0);
        QCOMPARE(there["min"].toDouble(), 12.0);
        QCOMPARE(there["max"].toDouble(), 20.0);
    }

    void regionsGiveTheNumbersOfBothScans() {
        QTemporaryDir dir;
        const QString t1 = dir.path() + "/t1.nii";
        QVERIFY(write(t1, placedNifti(1, 2, 3, {0, 0, 0}, "T1")));
        // One voxel and two voxels further left: voxel x of the first is x - 1
        // of the one, x - 2 of the other, which doesn't reach x = 1.
        QVERIFY(write(dir.path() + "/flair.nii", placedNifti(1, 2, 3, {1, 0, 0}, "FLAIR")));
        QVERIFY(write(dir.path() + "/far.nii", placedNifti(1, 2, 3, {2, 0, 0}, "Further")));
        Backend backend;
        backend.openPath(t1);
        QTRY_VERIFY(backend.loaded());
        Measurements &m = *backend.measurements();
        m.add("ruler", 0, 1, {QPointF(0, 0), QPointF(3, 2)});
        // Columns 1 and 2 of axial slice 1, all three rows.
        const int region = m.add("region", 0, 1, {QPointF(1, 0), QPointF(3, 3)});
        QCOMPARE(m.current()["count"].toInt(), 6);
        QCOMPARE(m.current()["mean"].toDouble(), 17.5);
        QVERIFY(!m.current().contains("second"));
        const QString alone = m.table();
        QVERIFY(!alone.contains("Second"));

        // Opened, the second's numbers join the first's, for the same voxels.
        QSignalSpy changed(&m, &Measurements::changed);
        backend.openSecondPath(dir.path() + "/flair.nii");
        QTRY_VERIFY(backend.secondLoaded());
        QCOMPARE(changed.size(), 1);
        QVariantMap second = m.current()["second"].toMap();
        QCOMPARE(second["count"].toInt(), 6);
        QCOMPARE(second["mean"].toDouble(), 16.5);
        QCOMPARE(second["min"].toDouble(), 12.0);
        QCOMPARE(second["max"].toDouble(), 21.0);
        QCOMPARE(m.current()["mean"].toDouble(), 17.5);
        // A ruler is the same over either.
        QVERIFY(!m.items().value(0).toMap().contains("second"));

        // The table gains the second's columns: empty for the ruler, the
        // region's numbers in C-locale form.
        const QStringList rows = m.table().split('\n');
        QCOMPARE(rows.value(0), alone.split('\n').value(0)
                                    + "\tSecond scan mean\tSecond scan SD\tSecond scan min\tSecond scan max\tSecond scan voxels");
        QVERIFY2(rows.value(1).endsWith("\t\t\t\t\t"), qPrintable(rows.value(1)));
        QVERIFY2(rows.value(2).endsWith(QString("\t6\t16.5\t%1\t12\t21\t6").arg(QString::number(second["sd"].toDouble(), 'g', 10))),
                 qPrintable(rows.value(2)));

        // Replaced, they follow the new one: half the region lies outside it.
        backend.openSecondPath(dir.path() + "/far.nii");
        QTRY_COMPARE(backend.secondName(), QString("Further"));
        QCOMPARE(changed.size(), 2);
        QCOMPARE(m.selected(), region);
        second = m.current()["second"].toMap();
        QCOMPARE(second["count"].toInt(), 3);
        QCOMPARE(second["mean"].toDouble(), 16.0);
        QCOMPARE(m.current()["count"].toInt(), 6);
        // A region wholly outside it, over columns 0 and 1, has no numbers
        // there.
        m.add("region", 0, 1, {QPointF(0.2, 0), QPointF(1.8, 3)});
        QCOMPARE(m.current()["count"].toInt(), 6);
        QCOMPARE(m.current()["second"].toMap()["count"].toInt(), 0);
        QVERIFY2(m.table().split('\n').value(3).endsWith("\t6\t\t\t\t\t0"), qPrintable(m.table().split('\n').value(3)));

        // Closed, only the first's are left.
        changed.clear();
        backend.closeSecond();
        QCOMPARE(changed.size(), 1);
        QVERIFY(!m.current().contains("second"));
        QVERIFY(!m.table().contains("Second"));
    }

    void anUnfinishedAngleIsDroppedWhenItsSliceGoes() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/grid.nii", niftiOf(grid(8, 6, 4, 1, 2, 3))));
        Backend backend;
        backend.openPath(dir.path() + "/grid.nii");
        QTRY_VERIFY(backend.loaded());
        Measurements &m = *backend.measurements();
        m.add("ruler", 0, 2, {QPointF(0, 0), QPointF(3, 2)});
        auto waiting = [&](int plane) {
            const int angle = m.add("angle", plane, backend.planeView(plane)->slice(), {QPointF(4, 0), QPointF(2, 0)});
            m.setUnfinished(angle);
            return angle;
        };

        // Brightness and contrast leave it waiting; another slice drops it,
        // and only it.
        QCOMPARE(waiting(0), 1);
        backend.brighten(0.1);
        QCOMPARE(m.unfinished(), 1);
        backend.step(1);
        QCOMPARE(m.unfinished(), -1);
        QCOMPARE(m.count(), 1);
        // So does another plane, alone.
        waiting(0);
        backend.setPlane(1);
        QCOMPARE(m.unfinished(), -1);
        QCOMPARE(m.count(), 1);

        // In the grid every plane shows, so another active pane leaves it,
        // and so does a point that keeps its slice; one that moves it drops it.
        backend.setPlane(0);
        backend.setLayout(1);
        waiting(0);
        backend.setPlane(2);
        QCOMPARE(m.unfinished(), 1);
        const int z = backend.pointZ();
        backend.pointAt(1, 1.5, 4 - 1 - z + 0.5);
        QCOMPARE(backend.pointZ(), z);
        QCOMPARE(m.unfinished(), 1);
        backend.pointAt(1, 1.5, 4 - 1 - (z - 1) + 0.5);
        QCOMPARE(m.unfinished(), -1);
        QCOMPARE(m.count(), 1);
        // The layout changing drops it too.
        waiting(0);
        backend.setLayout(0);
        QCOMPARE(m.unfinished(), -1);
        QCOMPARE(m.count(), 1);
    }

    void windowMeasuresOnBothScans() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        QVERIFY(write(dir.path() + "/t1.nii", placedNifti(1, 2, 3, {0, 0, 0}, "T1")));
        // One voxel further left: the first's voxel x is its x - 1, and it
        // doesn't reach the first's column x = 0.
        QVERIFY(write(dir.path() + "/flair.nii", placedNifti(1, 2, 3, {1, 0, 0}, "FLAIR")));
        FakePicker picker;
        Backend backend(&picker);
        backend.openPath(dir.path() + "/t1.nii");
        QTRY_VERIFY(backend.loaded());
        backend.openSecondPath(dir.path() + "/flair.nii");
        QTRY_VERIFY(backend.secondLoaded());
        backend.setSlice(1);

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QQuickItem *root = window->contentItem();
        Measurements &m = *backend.measurements();
        auto *first = item(root, "view");
        auto *second = item(root, "second.view");
        QTRY_VERIFY(first && second && second->isVisible());

        auto place = [&](QQuickItem *view, double column, double row) {
            QPointF at;
            QMetaObject::invokeMethod(view, "fromImage", Q_RETURN_ARG(QPointF, at), Q_ARG(double, column), Q_ARG(double, row));
            return view->mapToScene(at).toPoint();
        };
        auto drag = [&](QPoint from, QPoint to) {
            QTest::mouseMove(window, from);
            QTest::mousePress(window, Qt::LeftButton, {}, from);
            QTest::mouseMove(window, (from + to) / 2);
            QTest::mouseMove(window, to);
            QTest::mouseRelease(window, Qt::LeftButton, {}, to);
        };
        // The first line of the label of each measurement a pane draws.
        auto labels = [&](QQuickItem *view) {
            QStringList list;
            for (const QVariant &drawn : view->property("annotations").toList())
                list << plain(drawn.toMap().value("label").toStringList().value(0));
            return list;
        };
        auto text = [&](const QString &name) {
            QQuickItem *line = item(root, name);
            return line && line->isVisible() ? plain(line->property("text").toString()) : QString();
        };

        // A region drawn in the second's pane is drawn in both, over columns
        // 1 and 2 of the slice, and each pane's label gives its own scan's
        // numbers.
        QTest::keyClick(window, Qt::Key_G);
        drag(place(second, 1, 0), place(second, 3, 3));
        QCOMPARE(m.count(), 1);
        QCOMPARE(m.current()["plane"].toInt(), 0);
        QCOMPARE(m.current()["slice"].toInt(), 1);
        QCOMPARE(labels(first), QStringList({"Mean 17.5 · SD 3.62"}));
        QCOMPARE(labels(second), QStringList({"Mean 16.5 · SD 3.62"}));
        // The lines beside them give both, naming each.
        QVERIFY2(text("selection0").startsWith("Region · "), qPrintable(text("selection0")));
        // A line too long for its corner breaks at its dots, which go.
        auto whole = [&](const QString &name) { return text(name).replace('\n', " · "); };
        QCOMPARE(whole("selection1"), QString("First scan: mean 17.5 · SD 3.62 · Range 13–22 · 6 voxels"));
        QCOMPARE(whole("selection2"), QString("Second scan: mean 16.5 · SD 3.62 · Range 12–21 · 6 voxels"));
        // In a narrow window the panes' labels say it, and the lines make way
        // for the slice.
        const QSize size = window->size();
        window->resize(720, 600);
        QTRY_COMPARE(text("selection0"), QString());
        window->resize(size);
        QTRY_VERIFY(text("selection0").startsWith("Region · "));

        // Its corner is dragged in the first's pane, and both follow: only
        // column 1 is left.
        // Just inside the slice's bottom edge, which is the pane's.
        drag(place(first, 3, 2.98), place(first, 2, 2.98));
        QCOMPARE(m.count(), 1);
        QCOMPARE(labels(first), QStringList({"Mean 17 · SD 4"}));
        QCOMPARE(labels(second), QStringList({"Mean 16 · SD 4"}));

        // Overlaid or the first alone, the picture's label is the first's;
        // the second alone, the second's.
        QTest::keyClick(window, Qt::Key_D);
        QCOMPARE(backend.compareMode(), int(Backend::Overlay));
        QCOMPARE(labels(first), QStringList({"Mean 17 · SD 4"}));
        QTest::keyClick(window, Qt::Key_D);
        QCOMPARE(backend.compareMode(), int(Backend::SecondAlone));
        QCOMPARE(labels(first), QStringList({"Mean 16 · SD 4"}));
        QCOMPARE(text("measured"), QString());
        // A region over column 0 alone, which the second doesn't reach,
        // says so, and has no numbers there.
        m.add("region", 0, 1, {QPointF(0, 0), QPointF(1, 3)});
        QCOMPARE(m.current()["count"].toInt(), 3);
        QCOMPARE(text("selection2"), QString("Second scan: doesn't reach the region"));
        QCOMPARE(labels(first), QStringList({"Mean 16 · SD 4", "4.7 mm² · 0 voxels"}));
        QTest::keyClick(window, Qt::Key_D);
        QTest::keyClick(window, Qt::Key_D);
        QCOMPARE(backend.compareMode(), int(Backend::SideBySide));

        // The pointer says where the second has no value.
        QTest::mouseMove(window, place(first, 0.5, 0.5));
        QTRY_COMPARE(whole("probe"), QString("Voxel 1, 1, 2 · Value 12, outside the second scan"));
        QTest::mouseMove(window, place(second, 1.5, 0.5));
        QTRY_COMPARE(whole("probe"), QString("Voxel 2, 1, 2 · Value 13, second scan 12"));

        // An angle's first arm drawn in the second's pane; its second arm
        // follows the pointer there, and is dropped when the slice changes.
        QTest::keyClick(window, Qt::Key_A);
        drag(place(second, 3.5, 0.5), place(second, 1.5, 0.5));
        QCOMPARE(m.count(), 3);
        QCOMPARE(m.unfinished(), 2);
        QTest::mouseMove(window, place(second, 1.5, 2.5));
        QVERIFY(m.current()["points"].toList().value(2).toPointF().y() > 2);
        QTest::keyClick(window, Qt::Key_Down);
        QCOMPARE(m.unfinished(), -1);
        QCOMPARE(m.count(), 2);
        QTest::keyClick(window, Qt::Key_Up);
        QCOMPARE(backend.slice(), 1);

        // Copied, the table has the second's columns.
        QTest::keyClick(window, Qt::Key_C, Qt::ControlModifier);
        QCOMPARE(text("error"), QString("Copied 2 measurements"));
        QVERIFY(QGuiApplication::clipboard()->text().startsWith(m.table().split('\n').value(0)));
        QVERIFY(QGuiApplication::clipboard()->text().contains("Second scan mean"));

        // Closed, the lines are the first's alone again.
        m.select(0);
        QTest::keyClick(window, Qt::Key_D, Qt::ShiftModifier);
        QCOMPARE(text("selection0"), QString("Range 13–21"));
        QVERIFY(!item(root, "second")->isVisible());
        QCOMPARE(labels(first).value(0), QString("Mean 17 · SD 4"));
        // What the pointer read is read again, of the first alone.
        QVERIFY2(!text("probe").contains("second"), qPrintable(text("probe")));

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }

    // In every layout, at the smallest size Omari asks for, smaller ones a
    // tiling window manager may give it anyway, and larger ones, in three
    // languages, with as much to say as there can be: two long-named scans,
    // a region selected, a tool chosen and a voxel under the pointer.
    // Nothing that says something overlaps anything else that does, and all
    // of it is inside the window. OMARI_GRAB_DIR, when set, is where a
    // picture of each is saved, and OMARI_LANGUAGES ("fr,ta") is which
    // languages are tried in place of the three.
    void windowFitsEverySize() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "en\n"));
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        QVERIFY(write(dir.path() + "/t1.nii", headNifti(96, 90, {0, 0, 0}, "sub-01_ses-baseline_acq-mprage_rec-norm_run-1_T1w")));
        QVERIFY(write(dir.path() + "/flair.nii", headNifti(80, 76, {6, 8, 5}, "sub-01_ses-followup_acq-space_rec-norm_run-2_FLAIR")));
        FakePicker picker;
        Backend backend(&picker);
        backend.openPath(dir.path() + "/t1.nii");
        QTRY_VERIFY(backend.loaded());

        QQmlApplicationEngine engine;
        connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QQuickItem *root = window->contentItem();
        Measurements &m = *backend.measurements();
        const QString grabs = qEnvironmentVariable("OMARI_GRAB_DIR");

        // A ruler, an angle and a region on the axial slice that shows, the
        // region near the top right of the slice, under where the lines
        // beside the picture go, and selected.
        backend.setPlane(0);
        const int slice = backend.slice();
        m.add("ruler", 0, slice, {QPointF(14, 20), QPointF(40, 30)});
        m.add("angle", 0, slice, {QPointF(20, 70), QPointF(35, 80), QPointF(50, 70)});
        const int region = m.add("region", 0, slice, {QPointF(56, 8), QPointF(84, 28)});
        m.add("region", 2, backend.planeView(2)->slice(), {QPointF(30, 20), QPointF(60, 40)});
        m.select(region);

        // A tiling window manager gives a window less than its minimum when
        // it shares the screen, as Hyprland does at 561 by 583.
        window->setMinimumSize(QSize(0, 0));
        const QList<QSize> sizes = {{561, 583}, {720, 600}, {900, 700}, {1134, 583}, {1400, 900}};
        const QString others = qEnvironmentVariable("OMARI_LANGUAGES");
        const QStringList languages = others.isEmpty() ? QStringList{"en", "de", "ar"} : others.split(',');
        // Each layout: whether a second scan is open, the layout, and how the
        // pair shows.
        struct Layout {
            const char *name;
            bool second;
            int layout;
            int compare;
        };
        const QList<Layout> layouts = {{"single", false, 0, 0},
                                       {"grid", false, 1, 0},
                                       {"sidebyside", true, 0, 0},
                                       {"overlay", true, 0, 1},
                                       {"gridsecond", true, 1, 1}};
        for (const Layout &layout : layouts) {
            if (layout.second && !backend.secondLoaded()) {
                backend.openSecondPath(dir.path() + "/flair.nii");
                QTRY_VERIFY(backend.secondLoaded());
            }
            backend.setLayout(layout.layout);
            backend.setCompareMode(layout.compare);
            backend.setPlane(0);
            for (const QString &language : languages) {
                QVERIFY(write(dir.path() + "/language", language.toUtf8() + "\n"));
                QTRY_COMPARE(translator.language(), language);
                for (const QSize &size : sizes) {
                    window->resize(size);
                    QTRY_COMPARE(window->size(), size);
                    QTRY_COMPARE(root->width(), double(size.width()));
                    QTest::qWait(30);
                    window->setProperty("probed", QVariantMap());
                    // The region tool, and the pointer on the axial slice.
                    if (window->property("tool").toString() != "region")
                        QTest::keyClick(window, Qt::Key_G);
                    QQuickItem *view = item(root, layout.layout == 1 ? "pane0.view" : "view");
                    QVERIFY(view);
                    QPointF at;
                    QMetaObject::invokeMethod(view, "fromImage", Q_RETURN_ARG(QPointF, at), Q_ARG(double, 48), Q_ARG(double, 60));
                    // From beside it: a pointer already there, from the case
                    // before, would not have moved.
                    // And again if the picture was still finding its place
                    // in a window just resized: a pointer that then lies
                    // still says nothing more.
                    auto pointed = [&] {
                        QMetaObject::invokeMethod(view, "fromImage", Q_RETURN_ARG(QPointF, at), Q_ARG(double, 48), Q_ARG(double, 60));
                        QTest::mouseMove(window, view->mapToScene(at).toPoint() + QPoint(6, 6));
                        QTest::mouseMove(window, view->mapToScene(at).toPoint());
                        QTest::qWait(20);
                        return window->property("probed").toMap().contains("value");
                    };
                    QTRY_VERIFY2(pointed(), qPrintable(QString("%1-%2-%3x%4 at %5,%6").arg(layout.name, language).arg(size.width()).arg(size.height()).arg(view->mapToScene(at).x()).arg(view->mapToScene(at).y())));
                    QTest::qWait(50);
                    const QString what = QString("%1-%2-%3x%4").arg(layout.name, language).arg(size.width()).arg(size.height());
                    const QString where = what + ": ";
                    const bool roomy = size.width() >= 720 && size.height() >= 583;
                    auto scene = [](QQuickItem *it) { return it->mapRectToScene(QRectF(0, 0, it->width(), it->height())); };
                    auto shown = [&](const QString &name) {
                        QQuickItem *it = item(root, name);
                        return it && it->isVisible() && it->width() > 0 ? it : nullptr;
                    };
                    const QRectF stage = scene(item(root, "stage"));
                    // Everything that says something, by name, in the scene's pixels.
                    QList<std::pair<QString, QRectF>> said;
                    QStringList panes = layout.layout == 1 ? QStringList{"pane0.", "pane1.", "pane2."} : QStringList{""};
                    if (shown("second"))
                        panes << "second.";
                    for (const QString &pane : std::as_const(panes)) {
                        QQuickItem *paneItem = pane.isEmpty() ? item(root, "view")->parentItem() : shown(pane.chopped(1));
                        QVERIFY2(paneItem, qPrintable(where + pane));
                        const QRectF bounds = scene(paneItem);
                        QVERIFY2(stage.adjusted(-0.5, -0.5, 0.5, 0.5).contains(bounds), qPrintable(where + pane + " leaves the stage"));
                        for (const char *part : {"caption", "edgeLeft", "edgeRight", "edgeTop", "edgeBottom"})
                            if (QQuickItem *it = shown(pane + part)) {
                                QVERIFY2(bounds.adjusted(-0.5, -0.5, 0.5, 0.5).contains(scene(it)), qPrintable(where + pane + part + " leaves its pane"));
                                said << std::pair{pane + part, scene(it)};
                            }
                        // The measurements' labels stay inside their pane.
                        QQuickItem *view = item(root, pane + "view");
                        QVariantList plates;
                        QMetaObject::invokeMethod(view, "labelPlates", Q_RETURN_ARG(QVariantList, plates));
                        if (pane == (layout.layout == 1 ? "pane0." : ""))
                            QVERIFY2(plates.size() >= 3, qPrintable(where + pane + "labels missing"));
                        for (int i = 0; i < plates.size(); ++i) {
                            const QRectF label = view->mapRectToScene(plates[i].toRectF());
                            QVERIFY2(bounds.adjusted(-0.5, -0.5, 0.5, 0.5).contains(label), qPrintable(where + pane + "label leaves its pane"));
                            said << std::pair{pane + "label" + QString::number(i), label};
                        }
                    }
                    // The three planes share the stage and none covers another.
                    if (layout.layout == 1)
                        for (int i = 0; i < 3; ++i)
                            for (int j = i + 1; j < 3; ++j) {
                                const QRectF both = scene(shown(QString("pane%1").arg(i))).intersected(scene(shown(QString("pane%1").arg(j))));
                                QVERIFY2(both.width() < 0.5 || both.height() < 0.5, qPrintable(where + "panes overlap"));
                            }
                    // The plates in the corners of the picture, over the
                    // single pane or the large one of the three, are inside
                    // the stage, and at 720 by 583 and over hold all they
                    // say without scrolling.
                    const QStringList boxes = QStringList{"aboutPlate", "showingPlate"};
                    for (const QString &box : boxes) {
                        QQuickItem *it = shown(box);
                        QVERIFY2(it, qPrintable(where + box));
                        QVERIFY2(stage.adjusted(-0.5, -0.5, 0.5, 0.5).contains(scene(it)), qPrintable(where + box + " leaves the stage"));
                        said << std::pair{box, scene(it)};
                    }
                    for (const QString &name : QStringList{"aboutView", "showingView"}) {
                        QQuickItem *flick = item(root, name);
                        const double over = flick->property("contentHeight").toDouble() - flick->height();
                        if (roomy)
                            QVERIFY2(over <= 0.5, qPrintable(where + name + " scrolls by " + QString::number(over)));
                    }
                    // Nothing that says something covers anything else that does.
                    for (qsizetype i = 0; i < said.size(); ++i)
                        for (qsizetype j = i + 1; j < said.size(); ++j) {
                            const QRectF both = said[i].second.intersected(said[j].second);
                            QVERIFY2(both.width() < 0.5 || both.height() < 0.5,
                                     qPrintable(where + said[i].first + " covers " + said[j].first));
                        }
                    // The lines that say how to use the tool, and what is
                    // measured, are said in full.
                    for (const char *name : {"measuring", "hint", "measured", "probe", "compare", "window", "secondWindow", "fit"})
                        if (QQuickItem *line = shown(name))
                            QVERIFY2(!line->property("truncated").toBool(), qPrintable(where + name + " is cut short"));
                    if (!grabs.isEmpty())
                        window->grabWindow().save(grabs + "/" + what + ".png");
                }
            }
        }
        QVERIFY(write(dir.path() + "/language", "en\n"));
        QTRY_COMPARE(translator.language(), QString("en"));

        // The angle's hint is said in full too, in the narrowest window.
        window->resize(561, 583);
        backend.setLayout(0);
        backend.setCompareMode(0);
        QTest::keyClick(window, Qt::Key_A);
        QTRY_VERIFY(item(root, "measuring")->isVisible());
        QCOMPARE(plain(item(root, "measuring")->property("text").toString()), QString("Angle"));
        QVERIFY(item(root, "hint")->isVisible());
        QVERIFY(plain(item(root, "hint")->property("text").toString()).startsWith("Angle: "));
        QVERIFY(!item(root, "hint")->property("truncated").toBool());

        // On a dark theme, what a popup dims behind it stays dark: the bar
        // below the picture turns darker, not paler.
        QVERIFY(!theme.light());
        window->resize(720, 600);
        QTRY_COMPARE(window->size(), QSize(720, 600));
        const QPoint bar(4, 600 - 4);
        auto lightness = [&] { return window->grabWindow().pixelColor(bar).lightness(); };
        const int plain = lightness();
        for (const char *name : {"details", "help"}) {
            auto *popup = window->findChild<QObject *>(name);
            QVERIFY(popup);
            QMetaObject::invokeMethod(popup, "open");
            QTRY_VERIFY(popup->property("opened").toBool());
            QVERIFY2(lightness() < plain, name);
            QMetaObject::invokeMethod(popup, "close");
            QTRY_VERIFY(!popup->property("visible").toBool());
        }

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }

    void shortcutsFitTheSmallestWindow() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "en\n"));
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        QVERIFY(write(dir.path() + "/scan.nii", nifti(true)));
        FakePicker picker;
        Backend backend(&picker);
        backend.openPath(dir.path() + "/scan.nii");
        QTRY_VERIFY(backend.loaded());

        QQmlApplicationEngine engine;
        connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        window->resize(720, 600);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QTRY_COMPARE(window->size(), QSize(720, 600));

        auto *help = window->findChild<QObject *>("help");
        QVERIFY(help);
        auto *content = help->property("contentItem").value<QQuickItem *>();
        auto *view = item(content, "helpView");
        QVERIFY(view);
        auto open = [&] {
            openHelp(window);
            QTRY_VERIFY(help->property("opened").toBool());
        };
        auto close = [&] {
            QTest::keyClick(window, Qt::Key_Escape);
            QTRY_VERIFY(!help->property("visible").toBool());
        };
        // The whole popup is inside the window, and nothing in it scrolls.
        auto fits = [&] {
            const QRectF popup(help->property("x").toDouble(), help->property("y").toDouble(),
                               help->property("width").toDouble(), help->property("height").toDouble());
            return QRectF(0, 0, 720, 600).contains(popup) && help->property("twoColumns").toBool()
                   && view->property("contentHeight").toDouble() <= view->height() + 0.5;
        };
        // An item in the popup showing this text.
        std::function<QQuickItem *(QQuickItem *, const QString &)> showing = [&](QQuickItem *from, const QString &text) -> QQuickItem * {
            for (auto *child : from->childItems()) {
                if (child->isVisible() && plain(child->property("text").toString()) == text)
                    return child;
                if (auto *found = showing(child, text))
                    return found;
            }
            return nullptr;
        };
        auto section = [&](int index) { return item(content, QString("helpSection%1").arg(index)); };

        // Two columns, the sections in order down the first and on down the
        // second, and every row true of the layout that shows: a plain drag
        // changes brightness and contrast in one plane, and X is only there
        // with three.
        open();
        QTRY_VERIFY(fits());
        QVERIFY(section(0)->x() < section(5)->x());
        QVERIFY(showing(content, "Drag"));
        QVERIFY(!showing(content, "Hide or show the crosshair"));
        QVERIFY(showing(content, "Side by side, overlaid, or either scan alone"));
        close();
        QTest::keyClick(window, Qt::Key_V);
        open();
        QTRY_VERIFY(fits());
        QVERIFY(showing(content, "Shift+drag"));
        QVERIFY(!showing(content, "Drag"));
        QVERIFY(showing(content, "Hide or show the crosshair"));
        QVERIFY(showing(content, "Overlaid, or either scan alone"));
        // Escape closes it as well as ?.
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());

        // In Danish, whose words are longer, and in Arabic, mirrored.
        QVERIFY(write(dir.path() + "/language", "da\n"));
        QTRY_COMPARE(translator.language(), QString("da"));
        open();
        QTRY_VERIFY(fits());
        QVERIFY(showing(content, "Næste plan"));
        close();
        // Arabic's lines are half as tall again, so there it takes a larger
        // window, and one column scrolls in the smallest.
        QVERIFY(write(dir.path() + "/language", "ar\n"));
        QTRY_COMPARE(translator.language(), QString("ar"));
        open();
        QTRY_VERIFY(!help->property("twoColumns").toBool());
        QCOMPARE(section(0)->x(), section(5)->x());
        QVERIFY(view->property("contentHeight").toDouble() > view->height());
        close();
        window->resize(1000, 900);
        QTRY_COMPARE(window->size(), QSize(1000, 900));
        open();
        QTRY_VERIFY(help->property("twoColumns").toBool());
        QTRY_VERIFY(view->property("contentHeight").toDouble() <= view->height() + 0.5);
        QVERIFY(section(0)->x() > section(5)->x());
        close();
        window->resize(720, 600);
        QTRY_COMPARE(window->size(), QSize(720, 600));
        QVERIFY(write(dir.path() + "/language", "en\n"));
        QTRY_COMPARE(translator.language(), QString("en"));

        // With text too large for two columns, one column scrolls, and the
        // keys that walk the scan walk it instead.
        QFont large = window->property("font").value<QFont>();
        large.setPixelSize(24);
        window->setProperty("font", large);
        const int slice = backend.slice();
        open();
        QTRY_VERIFY(!help->property("twoColumns").toBool());
        QVERIFY(view->property("contentHeight").toDouble() > view->height());
        QCOMPARE(section(0)->x(), section(5)->x());
        QCOMPARE(view->property("contentY").toDouble(), 0.0);
        QTest::keyClick(window, Qt::Key_Down);
        QCOMPARE(view->property("contentY").toDouble(), 40.0);
        QTest::keyClick(window, Qt::Key_PageDown);
        QVERIFY(view->property("contentY").toDouble() > 40);
        QTest::keyClick(window, Qt::Key_End);
        QCOMPARE(view->property("contentY").toDouble(), view->property("contentHeight").toDouble() - view->height());
        QTest::keyClick(window, Qt::Key_Up);
        QTest::keyClick(window, Qt::Key_PageUp);
        QTest::keyClick(window, Qt::Key_Home);
        QCOMPARE(view->property("contentY").toDouble(), 0.0);
        QCOMPARE(backend.slice(), slice);
        close();
        // Opened again, it starts at the top.
        open();
        QTest::keyClick(window, Qt::Key_End);
        close();
        open();
        QCOMPARE(view->property("contentY").toDouble(), 0.0);
        close();

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }

    void fitFindsHowTheHeadMoved() {
        // The first scan: 2 mm voxels over the whole head, as a T1.
        const Rigid still;
        const Volume fixed = headScan(80, 96, 84, 2, 2, 2, nullptr, {0, 0, 0}, still);
        const Volume noisyFixed = headScan(80, 96, 84, 2, 2, 2, nullptr, {0, 0, 0}, still, 0, 0.08, 7);
        // Tilted 14 degrees about x and 8 about z, as an oblique slab is.
        double oblique[3][3];
        const double tilt[3] = {14, 0, 8};
        turnBy(tilt, oblique);
        double obliqueAxes[3][3];
        for (int a = 0; a < 3; ++a)
            for (int b = 0; b < 3; ++b)
                obliqueAxes[a][b] = oblique[b][a];
        struct Case {
            const char *name;
            Volume moving;
            Rigid truth;
            const Volume *fixed;
        };
        std::vector<Case> cases;
        auto add = [&](const char *name, std::array<double, 3> degrees, std::array<double, 3> mm, auto make,
                       const Volume *against) {
            const Rigid truth = movement(degrees, mm);
            cases.push_back({name, make(truth), truth, against});
        };
        add("shift", {0, 0, 0}, {7, -5, 9},
            [&](const Rigid &m) { return headScan(80, 96, 84, 2, 2, 2, nullptr, {0, 0, 0}, m); }, &fixed);
        add("rotation", {6, -5, 8}, {0, 0, 0},
            [&](const Rigid &m) { return headScan(80, 96, 84, 2, 2, 2, nullptr, {0, 0, 0}, m); }, &fixed);
        // Its grid centred elsewhere, as a second session's is.
        add("both", {-7, 4, 6}, {-6, 8, -5},
            [&](const Rigid &m) { return headScan(80, 96, 84, 2, 2, 2, nullptr, {10, -6, 4}, m); }, &fixed);
        add("oblique", {4, -3, 5}, {5, 4, -6},
            [&](const Rigid &m) { return headScan(80, 96, 84, 2, 2, 2, obliqueAxes, {0, 0, 0}, m); }, &fixed);
        add("anisotropic", {5, 3, -4}, {-4, 6, 3},
            [&](const Rigid &m) { return headScan(107, 128, 40, 1.5, 1.5, 4, nullptr, {0, 0, 0}, m); }, &fixed);
        add("inverted contrast", {-5, 6, 3}, {6, -4, 7},
            [&](const Rigid &m) { return headScan(80, 96, 84, 2, 2, 2, nullptr, {0, 0, 0}, m, 1); }, &fixed);
        add("noise", {4, -6, 5}, {-5, -7, 4},
            [&](const Rigid &m) { return headScan(80, 96, 84, 2, 2, 2, nullptr, {0, 0, 0}, m, 0, 0.08, 11); },
            &noisyFixed);
        // A slab of 56 mm across the middle of the head.
        add("partial coverage", {5, -4, 3}, {4, 5, -6},
            [&](const Rigid &m) { return headScan(80, 96, 28, 2, 2, 2, nullptr, {0, 0, 10}, m); }, &fixed);

        // Within 1 mm everywhere in the brain: half the 2 mm voxels of the
        // finest level and of these scans, which is as close as one can be
        // told from the other by eye, and well inside what an overlay needs
        // to read a region the same in both.
        const double tolerance = 1.0;
        QStringList problems;
        for (const Case &c : cases) {
            const scan::Fit fit = scan::fitRigid(c.moving, *c.fixed);
            const double error = worstError(fit.moved, c.truth);
            qInfo("%-18s error %.2f mm (was %.2f), score %.3f -> %.3f, overlap %.2f, %d evaluations, %.2f s", c.name,
                  error, worstError(Rigid(), c.truth), fit.before, fit.after, fit.overlap, fit.evaluations,
                  fit.seconds);
            if (!fit.fitted())
                problems << QString(c.name) + ": " + fit.failure;
            else if (!(error < tolerance))
                problems << QString("%1 is %2 mm off").arg(c.name).arg(error);
            else if (!(fit.after > fit.before))
                problems << QString(c.name) + " scored no better";
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));

        // Scans that don't say where they lie start from their centres.
        Volume first = fixed, second = cases[0].moving;
        first.located = second.located = false;
        const scan::Fit fit = scan::fitRigid(second, first);
        qInfo("%-18s error %.2f mm", "unlocated", worstError(fit.moved, cases[0].truth));
        QVERIFY2(fit.fitted(), qPrintable(fit.failure));
        QVERIFY(worstError(fit.moved, cases[0].truth) < tolerance);
        // What it reports is the movement itself.
        QVERIFY(std::abs(fit.distance - std::sqrt(49.0 + 25 + 81)) < 1);
        QVERIFY(std::abs(fit.angle) < 1);
    }

    void fitSaysWhenItCannot() {
        const Rigid still;
        const Volume fixed = headScan(44, 52, 44, 4, 4, 4, nullptr, {0, 0, 0}, still);
        auto unmoved = [](const scan::Fit &fit) {
            Rigid none;
            return worstError(fit.moved, none) == 0 && fit.distance == 0 && fit.angle == 0;
        };
        // A blank scan has nothing to fit by.
        Volume blank = fixed;
        blank.voxels.fill(0);
        scan::measureRange(blank);
        scan::Fit fit = scan::fitRigid(blank, fixed);
        QCOMPARE(fit.failure, QString("flat"));
        QVERIFY(unmoved(fit));
        QCOMPARE(scan::fitRigid(fixed, blank).failure, QString("flat"));

        // Noise shares nothing with a head, wherever it is put.
        Volume noise = fixed;
        std::mt19937 random(3);
        std::uniform_real_distribution<float> uniform(0, 1);
        for (float &v : noise.voxels)
            v = uniform(random);
        scan::measureRange(noise);
        fit = scan::fitRigid(noise, fixed);
        qInfo("noise: %s, score %.4f -> %.4f", qPrintable(fit.failure), fit.before, fit.after);
        QVERIFY(!fit.fitted());
        QVERIFY(unmoved(fit));
        fit = scan::fitRigid(fixed, noise);
        QVERIFY(!fit.fitted());

        // A head that lies mostly beside the first leaves too little to judge.
        const Volume aside = headScan(44, 52, 44, 4, 4, 4, nullptr, {170, 0, 0}, movement({0, 0, 0}, {170, 0, 0}));
        fit = scan::fitRigid(aside, fixed);
        QCOMPARE(fit.failure, QString("overlap"));
        QVERIFY(unmoved(fit));

        // Scans already lined up have nothing better to fit to, which is said
        // rather than passed off as a fit.
        fit = scan::fitRigid(fixed, fixed);
        QCOMPARE(fit.failure, QString("no-gain"));
        QVERIFY(unmoved(fit));
    }

    void fitStopsWhenCancelled() {
        const Rigid still;
        const Volume fixed = headScan(88, 104, 88, 2, 2, 2, nullptr, {0, 0, 0}, still);
        const Volume moving = headScan(88, 104, 88, 2, 2, 2, nullptr, {0, 0, 0}, movement({5, 0, 0}, {6, 0, 0}));
        std::atomic_bool cancel = true;
        scan::Fit fit = scan::fitRigid(moving, fixed, &cancel);
        QCOMPARE(fit.failure, QString("cancelled"));
        QVERIFY(fit.evaluations <= 1);

        // Asked to stop partway, it stops at once, moving nothing.
        cancel = false;
        QElapsedTimer clock;
        clock.start();
        QFuture<scan::Fit> running = QtConcurrent::run([&] { return scan::fitRigid(moving, fixed, &cancel); });
        QTest::qWait(100);
        QVERIFY(!running.isFinished());
        cancel = true;
        const qint64 asked = clock.elapsed();
        running.waitForFinished();
        const qint64 stopped = clock.elapsed() - asked;
        fit = running.result();
        QCOMPARE(fit.failure, QString("cancelled"));
        QVERIFY(worstError(fit.moved, Rigid()) == 0);
        QVERIFY2(stopped < 250, qPrintable(QString("took %1 ms to stop").arg(stopped)));
    }

    void backendFitsTheSecondScanWhenAsked() {
        QTemporaryDir dir;
        const Rigid still, truth = movement({5, -3, 4}, {6, -4, 5});
        const Volume first = headScan(44, 52, 44, 4, 4, 4, nullptr, {0, 0, 0}, still);
        Volume blank = first;
        blank.voxels.fill(0);
        const QString t1 = dir.path() + "/t1.nii", t2 = dir.path() + "/t2.nii", empty = dir.path() + "/blank.nii";
        QVERIFY(write(t1, placedNiftiOf(first)));
        QVERIFY(write(t2, placedNiftiOf(headScan(44, 52, 44, 4, 4, 4, nullptr, {0, 0, 0}, truth, 1))));
        QVERIFY(write(empty, placedNiftiOf(blank)));
        Backend backend;
        // Nothing to fit yet.
        backend.toggleFit();
        QVERIFY(!backend.fitting());
        backend.openPath(t1);
        QTRY_VERIFY(backend.loaded());
        backend.toggleFit();
        QVERIFY(!backend.fitting());
        backend.openSecondPath(t2);
        QTRY_VERIFY(backend.secondLoaded());
        // Placed by position until asked, never fitted on its own.
        QVERIFY(!backend.fitted() && !backend.fitting());
        QCOMPARE(backend.fitShift(), 0.0);

        // A region in the second, whose numbers follow it when it moves.
        Measurements *measurements = backend.measurements();
        measurements->add("region", 0, 24, {QPointF(14, 16), QPointF(30, 36)});
        auto regionInSecond = [&] { return measurements->list().constFirst().second; };
        const double placedMean = regionInSecond().mean;
        const Volume *placed = backend.second();

        QSignalSpy seconds(&backend, &Backend::secondChanged);
        QSignalSpy changed(measurements, &Measurements::changed);
        backend.toggleFit();
        QVERIFY(backend.fitting());
        QVERIFY(!backend.fitted());
        QTRY_VERIFY_WITH_TIMEOUT(!backend.fitting(), 20000);
        QVERIFY(backend.fitted());
        QCOMPARE(backend.error(), QString());
        QCOMPARE(seconds.size(), 1);
        QVERIFY(changed.size() >= 1);
        QVERIFY(backend.second() != placed);
        // Within 2 mm, half a voxel of these 4 mm scans.
        QVERIFY2(worstError(backend.fit().moved, truth) < 2,
                 qPrintable(QString::number(worstError(backend.fit().moved, truth))));
        QVERIFY(std::abs(backend.fitShift() - std::sqrt(36.0 + 16 + 25)) < 2);
        QVERIFY(backend.fitAngle() > 4 && backend.fitAngle() < 10);
        const scan::RegionStats moved = regionInSecond();
        QVERIFY(moved.mean != placedMean);
        const scan::RegionStats expected = scan::ellipseStats(*backend.second(), 0, 24, 0, 22, 26, 8, 10);
        QCOMPARE(moved.mean, expected.mean);
        QCOMPARE(moved.count, expected.count);

        // F again goes back to where the files place it, and again to the
        // fit, at once, without fitting again.
        backend.toggleFit();
        QVERIFY(!backend.fitting() && !backend.fitted());
        QCOMPARE(backend.second(), placed);
        QCOMPARE(regionInSecond().mean, placedMean);
        QCOMPARE(backend.fitShift(), 0.0);
        backend.toggleFit();
        QVERIFY(!backend.fitting() && backend.fitted());
        QCOMPARE(seconds.size(), 3);

        // Pressed while it runs, F stops it, and nothing moves.
        backend.openSecondPath(t2);
        QTRY_VERIFY(!backend.secondLoading());
        QVERIFY(!backend.fitted());
        const Volume *again = backend.second();
        backend.toggleFit();
        QVERIFY(backend.fitting());
        backend.toggleFit();
        QVERIFY(!backend.fitting());
        // Whatever it found is in by now, if it were to be used.
        QThreadPool::globalInstance()->waitForDone();
        QCoreApplication::processEvents();
        QVERIFY(!backend.fitted());
        QCOMPARE(backend.second(), again);

        // A fit of a scan that has since closed, or been replaced, is dropped.
        backend.toggleFit();
        backend.closeSecond();
        QVERIFY(!backend.fitting());
        // Whatever it found is in by now, if it were to be used.
        QThreadPool::globalInstance()->waitForDone();
        QCoreApplication::processEvents();
        QVERIFY(!backend.fitted() && !backend.secondLoaded());
        backend.openSecondPath(t2);
        QTRY_VERIFY(backend.secondLoaded());
        backend.toggleFit();
        backend.openPath(t1);
        QTRY_VERIFY(!backend.loading());
        QVERIFY(!backend.fitting() && !backend.secondLoaded());
        // Whatever it found is in by now, if it were to be used.
        QThreadPool::globalInstance()->waitForDone();
        QCoreApplication::processEvents();
        QVERIFY(!backend.fitted());

        // One that can't be found says why, and leaves the second placed.
        backend.openSecondPath(empty);
        QTRY_VERIFY(backend.secondLoaded());
        const Volume *blankPlaced = backend.second();
        backend.toggleFit();
        QTRY_VERIFY_WITH_TIMEOUT(!backend.fitting(), 20000);
        QCOMPARE(backend.error(), QString("fit-flat"));
        QVERIFY(!backend.fitted());
        QCOMPARE(backend.second(), blankPlaced);
        // Asked again, it tries again; closed, the reason goes with it.
        backend.toggleFit();
        QCOMPARE(backend.error(), QString());
        QTRY_VERIFY_WITH_TIMEOUT(!backend.fitting(), 20000);
        QCOMPARE(backend.error(), QString("fit-flat"));
        backend.closeSecond();
        QCOMPARE(backend.error(), QString());

        // Quitting while a fit runs stops it rather than waiting for it.
        auto *leaving = new Backend;
        leaving->openPath(t1);
        QTRY_VERIFY(leaving->loaded());
        leaving->openSecondPath(t2);
        QTRY_VERIFY(leaving->secondLoaded());
        leaving->toggleFit();
        QElapsedTimer clock;
        clock.start();
        delete leaving;
        QVERIFY2(clock.elapsed() < 500, qPrintable(QString::number(clock.elapsed())));
    }

    void windowFitsTheSecondScan() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "en\n"));
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        const Rigid still;
        QVERIFY(write(dir.path() + "/t1.nii", placedNiftiOf(headScan(44, 52, 44, 4, 4, 4, nullptr, {0, 0, 0}, still))));
        QVERIFY(write(dir.path() + "/t2.nii", placedNiftiOf(headScan(44, 52, 44, 4, 4, 4, nullptr, {0, 0, 0},
                                                                      movement({4, 0, -5}, {5, 6, 0}), 1))));
        FakePicker picker;
        Backend backend(&picker);
        backend.openPath(dir.path() + "/t1.nii");
        QTRY_VERIFY(backend.loaded());

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QQuickItem *root = window->contentItem();
        auto text = [&](const QString &name) { return plain(item(root, name)->property("text").toString()); };

        // F says how to open a second scan while there is none.
        QVERIFY(!item(root, "fit")->isVisible());
        QTest::keyClick(window, Qt::Key_F);
        QCOMPARE(text("error"), QString("Shift+O opens a second scan to compare with this one"));
        QVERIFY(!backend.fitting());

        backend.openSecondPath(dir.path() + "/t2.nii");
        QTRY_VERIFY(backend.secondLoaded());
        // That it is where the files place it goes without saying; that F
        // fits it is said for a while as it opens.
        QVERIFY(!item(root, "fit")->isVisible());
        QVERIFY(plain(window->property("hint").toString()).contains("F to fit by the pictures"));

        // F fits it, saying so while it works, and then how far it moved.
        QTest::keyClick(window, Qt::Key_F);
        QVERIFY(backend.fitting());
        QVERIFY(item(root, "fit")->isVisible());
        QCOMPARE(text("fit"), QString("Fitting to the first by the pictures"));
        QTRY_VERIFY_WITH_TIMEOUT(backend.fitted(), 20000);
        const QString fitted = QString("Fitted by the pictures: moved %1 mm, turned %2°")
                                   .arg(backend.fitShift(), 0, 'f', 1)
                                   .arg(backend.fitAngle(), 0, 'f', 1);
        QVERIFY(item(root, "fit")->isVisible());
        QCOMPARE(text("fit"), fitted);
        QVERIFY(backend.fitShift() > 6 && backend.fitAngle() > 4);
        // Over the large one of the three planes it says the same.
        QTest::keyClick(window, Qt::Key_V);
        QTRY_VERIFY(item(root, "fit")->isVisible());
        QCOMPARE(text("fit"), fitted);
        QTest::keyClick(window, Qt::Key_V);

        // F again places it by position, and the line says so.
        QTest::keyClick(window, Qt::Key_F);
        QVERIFY(!backend.fitted());
        QVERIFY(!item(root, "fit")->isVisible());

        // A scan that doesn't say where it lies is lined up by its centre
        // until fitted.
        Volume unplaced = headScan(44, 52, 44, 4, 4, 4, nullptr, {0, 0, 0}, movement({0, 0, 0}, {4, 0, 0}));
        QVERIFY(write(dir.path() + "/plain.nii", niftiOf(unplaced)));
        backend.openSecondPath(dir.path() + "/plain.nii");
        QTRY_VERIFY(item(root, "linedUp")->isVisible());
        QVERIFY(!item(root, "fit")->isVisible());
        QTest::keyClick(window, Qt::Key_F);
        QTRY_VERIFY_WITH_TIMEOUT(backend.fitted(), 20000);
        QVERIFY(!item(root, "linedUp")->isVisible());
        QVERIFY(text("fit").startsWith("Fitted by the pictures: moved "));

        // The shortcuts list it.
        openHelp(window);
        auto *help = window->findChild<QObject *>("help");
        QTRY_VERIFY(help->property("opened").toBool());
        std::function<bool(QQuickItem *)> lists = [&](QQuickItem *from) {
            for (auto *child : from->childItems())
                if (plain(child->property("text").toString()) == "Fit the second scan by the pictures, or place it by position"
                    || lists(child))
                    return true;
            return false;
        };
        QVERIFY(lists(help->property("contentItem").value<QQuickItem *>()));
        QTest::keyClick(window, Qt::Key_Escape);

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }

    void registerFromTheTerminal() {
        QTemporaryDir dir;
        const Rigid still;
        const Volume first = headScan(44, 52, 44, 4, 4, 4, nullptr, {0, 0, 0}, still);
        Volume blank = first;
        blank.voxels.fill(0);
        const QString t1 = dir.path() + "/t1.nii", t2 = dir.path() + "/t2.nii", empty = dir.path() + "/blank.nii";
        QVERIFY(write(t1, placedNiftiOf(first)));
        QVERIFY(write(t2, placedNiftiOf(headScan(44, 52, 44, 4, 4, 4, nullptr, {0, 0, 0},
                                                  movement({3, -4, 5}, {-5, 4, 6}), 1))));
        QVERIFY(write(empty, placedNiftiOf(blank)));
        QByteArray out, errors;

        QCOMPARE(runOmari({"register", t1, t2, "--json"}, &out, &errors), 0);
        const QJsonObject fit = QJsonDocument::fromJson(out).object();
        QVERIFY(fit.value("fitted").toBool());
        QVERIFY(!fit.contains("reason"));
        QCOMPARE(fit.value("started_from").toString(), QString("position"));
        QVERIFY(std::abs(fit.value("distance_mm").toDouble() - std::sqrt(25.0 + 16 + 36)) < 2);
        QVERIFY(fit.value("angle_degrees").toDouble() > 5);
        QCOMPARE(fit.value("shift_mm").toArray().size(), 3);
        QCOMPARE(fit.value("rotation_degrees").toArray().size(), 3);
        QCOMPARE(fit.value("matrix").toArray().size(), 4);
        const QJsonObject score = fit.value("score").toObject();
        QVERIFY(score.value("after").toDouble() > score.value("before").toDouble());
        // The matrix takes the first's centre to where the second has it.
        const QJsonArray matrix = fit.value("matrix").toArray();
        for (int r = 0; r < 3; ++r) {
            const QJsonArray row = matrix[r].toArray();
            QVERIFY(std::abs(row[3].toDouble() - fit.value("shift_mm").toArray()[r].toDouble()) < 1e-6);
        }
        QCOMPARE(runOmari({"register", t1, t2}, &out), 0);
        QVERIFY2(out.startsWith("Fitted: moved "), out.constData());

        // One that can't be fitted fails, saying why.
        QCOMPARE(runOmari({"register", t1, empty, "--json"}, &out, &errors), 1);
        QCOMPARE(QJsonDocument::fromJson(out).object().value("reason").toString(), QString("flat"));
        QVERIFY2(errors.contains("Couldn't fit") && errors.contains("blank"), errors.constData());
        QCOMPARE(runOmari({"register", t1}, &out, &errors), 1);

        // export draws the overlay fitted, and writes nothing when it can't
        // be, unless it already lines up as well as it can.
        QCOMPARE(runOmari({"export", t1, dir.path() + "/fitted.png", "--overlay", t2, "--register", "--json"}, &out), 0);
        QJsonObject overlay = QJsonDocument::fromJson(out).object().value("overlay").toObject();
        QCOMPARE(overlay.value("lined_up_by").toString(), QString("fit"));
        QVERIFY(overlay.value("fit").toObject().value("fitted").toBool());
        QCOMPARE(runOmari({"export", t1, dir.path() + "/placed.png", "--overlay", t2, "--json"}, &out), 0);
        QVERIFY(QImage(dir.path() + "/fitted.png") != QImage(dir.path() + "/placed.png"));
        QCOMPARE(runOmari({"export", t1, dir.path() + "/blank.png", "--overlay", empty, "--register", "--json"}, &out,
                          &errors), 1);
        QVERIFY2(errors.contains("Couldn't fit"), errors.constData());
        QVERIFY(!QFile::exists(dir.path() + "/blank.png"));
        QCOMPARE(runOmari({"export", t1, dir.path() + "/same.png", "--overlay", t1, "--register", "--json"}, &out), 0);
        overlay = QJsonDocument::fromJson(out).object().value("overlay").toObject();
        QCOMPARE(overlay.value("lined_up_by").toString(), QString("position"));
        QCOMPARE(overlay.value("fit").toObject().value("reason").toString(), QString("no-gain"));
    }

    void savedMeasurementsAreReadWithCare() {
        const sidecar::Grid g{8, 6, 4, 1, 2, 3};
        QList<sidecar::Entry> list{{0, 0, 1, {QPointF(0.5, 0.5), QPointF(3.5, 2.5)}},
                                   {1, 2, 3, {QPointF(1, 1), QPointF(2, 2), QPointF(3, 1)}},
                                   {2, 1, 0, {QPointF(0.1 + 0.2, 1.0 / 3), QPointF(7.9, 3.25)}}};
        const QByteArray bytes = sidecar::format(list, g);
        sidecar::Read read = sidecar::parse(bytes, g);
        QCOMPARE(read.error, QString());
        // Every point comes back exactly, so what was saved compares equal.
        QCOMPARE(read.entries, list);
        const QJsonObject object = QJsonDocument::fromJson(bytes).object();
        QCOMPARE(object.keys(), QStringList({"grid", "measurements", "omari", "version"}));
        QCOMPARE(object["version"].toInt(), 1);
        QCOMPARE(object["measurements"].toArray()[0].toObject().keys(), QStringList({"kind", "plane", "points", "slice"}));
        QCOMPARE(object["measurements"].toArray()[0].toObject()["slice"].toInt(), 2);

        // Of another grid, damaged, or of a later version: nothing is read.
        QCOMPARE(sidecar::parse(bytes, {8, 6, 5, 1, 2, 3}).error, QString("grid"));
        QCOMPARE(sidecar::parse(bytes, {8, 6, 4, 1, 2, 3.1}).error, QString("grid"));
        QCOMPARE(sidecar::parse(bytes, {8, 6, 4, 1, 2, 3.0000001}).error, QString());
        QCOMPARE(sidecar::parse(bytes.left(bytes.size() / 2), g).error, QString("json"));
        QCOMPARE(sidecar::parse("[]", g).error, QString("json"));
        QCOMPARE(sidecar::parse("{\"omari\":\"measurements\",\"version\":1}", g).error, QString("json"));
        QJsonObject edited = object;
        edited["version"] = sidecar::version + 1;
        QCOMPARE(sidecar::parse(QJsonDocument(edited).toJson(), g).error, QString("version"));
        edited["version"] = "1";
        QCOMPARE(sidecar::parse(QJsonDocument(edited).toJson(), g).error, QString("json"));
        edited = object;
        edited["grid"] = QJsonObject{{"size", QJsonArray{8, 6, 4}}, {"voxel_mm", QJsonArray{1, 2, -3}}};
        QCOMPARE(sidecar::parse(QJsonDocument(edited).toJson(), g).error, QString("json"));
        QCOMPARE(sidecar::parse(QByteArray(sidecar::maxBytes + 1, ' '), g).error, QString("too-large"));
        edited = object;
        QJsonArray many;
        for (int i = 0; i <= sidecar::maxMeasurements; ++i)
            many << object["measurements"].toArray()[0];
        edited["measurements"] = many;
        QCOMPARE(sidecar::parse(QJsonDocument(edited).toJson(), g).error, QString("too-large"));

        // A measurement that doesn't fit the scan is left out, and said to be.
        auto with = [&](const QJsonObject &bad) {
            QJsonObject file = object;
            QJsonArray measurements = object["measurements"].toArray();
            measurements.insert(1, bad);
            file["measurements"] = measurements;
            return sidecar::parse(QJsonDocument(file).toJson(), g);
        };
        const QJsonArray two{QJsonArray{1, 1}, QJsonArray{2, 2}};
        const QList<QJsonObject> misfits{
            {{"kind", "freehand"}, {"plane", "axial"}, {"slice", 1}, {"points", two}},
            {{"kind", "ruler"}, {"plane", "oblique"}, {"slice", 1}, {"points", two}},
            {{"kind", "ruler"}, {"plane", "axial"}, {"slice", 0}, {"points", two}},
            {{"kind", "ruler"}, {"plane", "axial"}, {"slice", 5}, {"points", two}},
            {{"kind", "ruler"}, {"plane", "sagittal"}, {"slice", 9}, {"points", two}},
            {{"kind", "ruler"}, {"plane", "axial"}, {"slice", 1.5}, {"points", two}},
            {{"kind", "ruler"}, {"plane", "axial"}, {"slice", "1"}, {"points", two}},
            {{"kind", "angle"}, {"plane", "axial"}, {"slice", 1}, {"points", two}},
            {{"kind", "ruler"}, {"plane", "axial"}, {"slice", 1}, {"points", QJsonArray{QJsonArray{1, 1}, QJsonArray{"nan", 2}}}},
            {{"kind", "ruler"}, {"plane", "axial"}, {"slice", 1}, {"points", QJsonArray{QJsonArray{1, 1}, QJsonArray{1e300, 2}}}},
            {{"kind", "ruler"}, {"plane", "axial"}, {"slice", 1}, {"points", QJsonArray{QJsonArray{-8.5, 1}, QJsonArray{2, 2}}}},
            {{"kind", "ruler"}, {"plane", "coronal"}, {"slice", 1}, {"points", QJsonArray{QJsonArray{1, 1}, QJsonArray{2, 8.5}}}},
            {{"kind", "ruler"}, {"plane", "axial"}, {"slice", 1}, {"points", QJsonArray{QJsonArray{1, 1, 1}, QJsonArray{2, 2}}}},
        };
        for (const QJsonObject &bad : misfits) {
            read = with(bad);
            QVERIFY2(read.error == "partial", QJsonDocument(bad).toJson(QJsonDocument::Compact).constData());
            QCOMPARE(read.skipped, 1);
            QCOMPARE(read.entries, list);
        }
        // As far off the slice as a drag can go is kept.
        read = with({{"kind", "ruler"}, {"plane", "axial"}, {"slice", 4}, {"points", QJsonArray{QJsonArray{-8, -6}, QJsonArray{16, 12}}}});
        QCOMPARE(read.error, QString());
        QCOMPARE(read.entries.size(), 4);

        // Where they are kept: beside a NIfTI file, and for DICOM, a file per
        // series in its folder, named without the series id.
        QCOMPARE(sidecar::pathFor("/scans/head.nii.gz", {}, {}), QString("/scans/head.nii.gz.omari.json"));
        const QString first = sidecar::pathFor("/scans/study", "/scans/study/MR1", "1.2.840.1");
        const QString second = sidecar::pathFor("/scans/study", "/scans/study/MR1", "1.2.840.2");
        QVERIFY(first != second);
        QVERIFY(first.startsWith("/scans/study/MR1/series-"));
        QVERIFY(!first.contains("1.2.840"));
        QVERIFY(sidecar::isSidecar(first) && sidecar::isSidecar("/a/head.nii.omari.json"));
        QVERIFY(!sidecar::isSidecar("/a/head.nii") && !sidecar::isSidecar("/a/IM0001"));

        QTemporaryDir dir;
        read = sidecar::read(dir.path() + "/none.omari.json", g);
        QVERIFY(!read.exists);
        QCOMPARE(read.error, QString());
        QCOMPARE(sidecar::read(dir.path(), g).error, QString("unreadable"));
    }

    void measurementsAreSavedBesideTheScan() {
        QTemporaryDir dir;
        const QString path = dir.path() + "/grid.nii";
        const QByteArray scanBytes = niftiOf(grid(8, 6, 4, 1, 2, 3));
        QVERIFY(write(path, scanBytes));
        auto contents = [](const QString &name) {
            QFile file(name);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        };
        Backend backend;
        Measurements &m = *backend.measurements();
        QSignalSpy opened(&m, &Measurements::opened);
        backend.openPath(path);
        QTRY_COMPARE(opened.count(), 1);
        const QString file = path + ".omari.json";
        QCOMPARE(m.file(), file);
        QCOMPARE(opened[0][0].toInt(), 0);
        QVERIFY(!m.unsaved() && !m.guarded());

        // Nothing is written until asked to be.
        m.add("ruler", 0, 2, {QPointF(0.5, 0.5), QPointF(3.5, 2.5)});
        m.add("region", 1, 1, {QPointF(1.4, 0.4), QPointF(3.6, 2.6)});
        m.add("angle", 2, 3, {QPointF(1, 1), QPointF(2, 2), QPointF(3, 1)});
        QVERIFY(m.unsaved());
        QVERIFY(!QFile::exists(file));
        // An angle still being drawn isn't one yet.
        m.setUnfinished(m.add("angle", 0, 2, {QPointF(1, 1)}));
        QCOMPARE(m.save(), QString("saved"));
        QVERIFY(!m.unsaved());
        m.cancel();
        QVERIFY(!m.unsaved());
        QCOMPARE(contents(path), scanBytes);
        const QJsonObject saved = QJsonDocument::fromJson(contents(file)).object();
        QCOMPARE(saved["measurements"].toArray().size(), 3);
        QCOMPARE(saved["grid"].toObject()["size"].toArray(), QJsonArray({8, 6, 4}));
        QVERIFY(!saved["measurements"].toArray()[0].toObject().contains("length"));

        // Unsaved is a difference from what was saved: moved back, it is none.
        m.movePoint(0, 1, QPointF(4.5, 2.5));
        QVERIFY(m.unsaved());
        m.movePoint(0, 1, QPointF(3.5, 2.5));
        QVERIFY(!m.unsaved());

        // Opened again, they are there, their numbers worked out from the
        // scan rather than taken from the file.
        const double length = m.list()[0].length;
        const scan::RegionStats stats = m.list()[1].stats;
        QJsonObject tampered = saved;
        QJsonArray list = saved["measurements"].toArray();
        QJsonObject ruler = list[0].toObject();
        ruler["length"] = 999;
        list[0] = ruler;
        tampered["measurements"] = list;
        QVERIFY(write(file, QJsonDocument(tampered).toJson()));
        m.add("ruler", 0, 0, {QPointF(1, 1), QPointF(2, 2)});
        backend.openPath(path);
        QTRY_COMPARE(opened.count(), 2);
        QCOMPARE(opened[1][0].toInt(), 3);
        QCOMPARE(m.count(), 3);
        QVERIFY(!m.unsaved());
        QCOMPARE(m.list()[0].length, length);
        QCOMPARE(m.list()[1].stats.count, stats.count);
        QCOMPARE(m.list()[1].stats.mean, stats.mean);
        QCOMPARE(m.list()[2].kind, Measurements::Kind::Angle);
        QCOMPARE(m.list()[2].plane, 2);
        QCOMPARE(m.list()[2].slice, 3);

        // All removed and saved, the file goes.
        m.clear();
        QVERIFY(m.unsaved());
        QCOMPARE(m.save(), QString("removed"));
        QVERIFY(!QFile::exists(file));
        QVERIFY(!m.unsaved());
        QCOMPARE(m.save(), QString("nothing"));
        QCOMPARE(contents(path), scanBytes);
    }

    void measurementsThatWouldBeLostOnReopeningAreNotSaved() {
        QTemporaryDir dir;
        const QString path = dir.filePath("grid.nii");
        const Volume scan = grid(8, 6, 4, 1, 2, 3);
        QVERIFY(write(path, niftiOf(scan)));
        const sidecar::Entry ruler{0, 0, 2, {{1, 1}, {2, 2}}};
        const QList<sidecar::Entry> full(sidecar::maxMeasurements, ruler);
        const QByteArray original = sidecar::format(full, sidecar::gridOf(scan));
        QVERIFY(write(path + ".omari.json", original));
        Backend backend;
        Measurements &m = *backend.measurements();
        backend.openPath(path);
        QTRY_VERIFY(backend.loaded());
        QCOMPARE(m.count(), sidecar::maxMeasurements);
        QVERIFY(!m.guarded());

        // One too many makes the whole file unreadable.
        m.add("ruler", 0, 2, {QPointF(2, 2), QPointF(3, 3)});
        QCOMPARE(m.save(), QString("failed"));
        QCOMPARE(backend.error(), QString("save-measurements"));
        QVERIFY(m.unsaved());
        QCOMPARE(m.count(), sidecar::maxMeasurements + 1);
        QFile file(m.file());
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), original);
        file.close();
        m.undo();
        QVERIFY(!m.unsaved());
        QCOMPARE(m.save(), QString("saved"));
        QVERIFY(backend.error().isEmpty());
    }

    void longDragsOnThinSlicesKeepEveryMeasurementSavable() {
        QTemporaryDir dir;
        const QString path = dir.filePath("thin.nii");
        QVERIFY(write(path, niftiOf(grid(32, 10, 2, 1, 2, 3))));
        Backend backend;
        backend.openPath(path);
        QTRY_VERIFY(backend.loaded());
        Measurements &m = *backend.measurements();

        // A thin coronal slice leaves plenty of room above and below it
        // to start or finish a drag. Its height is the scan's depth.
        const int ruler = m.add("ruler", 1, 3, {QPointF(4.5, -80)});
        QCOMPARE(ruler, 0);
        m.movePoint(ruler, 1, QPointF(100, 80));
        QCOMPARE(m.list()[ruler].points, QList<QPointF>({{4.5, -2}, {64, 4}}));
        m.settle();
        QSignalSpy changed(&m, &Measurements::changed);
        m.movePoint(ruler, 1, QPointF(110, 90));
        m.movePoint(ruler, 1, QPointF(qQNaN(), 1));
        QCOMPARE(changed.size(), 0);

        const int angle = m.add("angle", 0, 1, {QPointF(-90, 1), QPointF(1, 2), QPointF(3, 90)});
        QCOMPARE(angle, 1);
        QCOMPARE(m.list()[angle].points, QList<QPointF>({{-32, 1}, {1, 2}, {3, 20}}));
        m.movePoint(angle, 2, QPointF(2, -80));
        QCOMPARE(m.list()[angle].points.last(), QPointF(2, -10));
        QCOMPARE(m.add("region", 0, 1, {QPointF(0, qQNaN())}), -1);

        // The sagittal slice has 10 columns of 2 mm and two rows of 3 mm.
        // Shift keeps the circle 9 mm across when it reaches the drag limit.
        const int region = m.add("region", 2, 4, {QPointF(1.5, 1)});
        QCOMPARE(region, 2);
        m.movePoint(region, 2, QPointF(100, 5), true);
        QCOMPARE(m.list()[region].points.last(), QPointF(6, 4));
        m.settle();
        m.movePoint(region, 1, QPointF(80, -70));
        QCOMPARE(m.list()[region].points, QList<QPointF>({{1.5, -2}, {20, 4}}));
        m.undo();
        QCOMPARE(m.list()[region].points.last(), QPointF(6, 4));

        const auto drawn = m.list();
        QCOMPARE(m.save(), QString("saved"));
        QSignalSpy reopened(&m, &Measurements::opened);
        backend.openPath(path);
        QTRY_COMPARE(reopened.count(), 1);
        QVERIFY(!m.guarded());
        QVERIFY(!m.unsaved());
        QCOMPARE(m.count(), drawn.size());
        for (int i = 0; i < m.count(); ++i)
            QCOMPARE(m.list()[i].points, drawn[i].points);
    }

    void savingMeasurementsDoesNotFollowALinkToTheScan() {
        QTemporaryDir dir;
        const QString path = dir.filePath("grid.nii");
        const QByteArray bytes = niftiOf(grid(8, 6, 4, 1, 2, 3));
        QVERIFY(write(path, bytes));
        Backend backend;
        Measurements &m = *backend.measurements();
        backend.openPath(path);
        QTRY_VERIFY(backend.loaded());
        m.add("ruler", 0, 2, {QPointF(1, 1), QPointF(2, 2)});
        QVERIFY(QFile::link(path, m.file()));
        QCOMPARE(m.save(), QString("failed"));
        QVERIFY(m.unsaved());
        QVERIFY(QFileInfo(m.file()).isSymLink());
        QFile scan(path);
        QVERIFY(scan.open(QIODevice::ReadOnly));
        QCOMPARE(scan.readAll(), bytes);
    }

    void aFileThatCantBeReadIsNeverReplacedUnasked() {
        QTemporaryDir dir;
        const QString path = dir.path() + "/grid.nii";
        QVERIFY(write(path, niftiOf(grid(8, 6, 4, 1, 2, 3))));
        const QString file = path + ".omari.json";
        auto contents = [&] {
            QFile f(file);
            return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
        };
        Backend backend;
        Measurements &m = *backend.measurements();
        QSignalSpy opened(&m, &Measurements::opened);

        // Damaged: nothing shows, and saving leaves it alone unless told.
        QVERIFY(write(file, "{ \"omari\": \"measurements\", "));
        backend.openPath(path);
        QTRY_COMPARE(opened.count(), 1);
        QCOMPARE(opened[0][1].toString(), QString("json"));
        QCOMPARE(m.problem(), QString("json"));
        QVERIFY(m.guarded());
        QCOMPARE(m.count(), 0);
        QVERIFY(!m.unsaved());
        m.add("ruler", 0, 2, {QPointF(0.5, 0.5), QPointF(3.5, 2.5)});
        QCOMPARE(m.save(), QString("guarded"));
        QCOMPARE(contents(), QByteArray("{ \"omari\": \"measurements\", "));
        QVERIFY(m.unsaved());
        QCOMPARE(m.save(true), QString("saved"));
        QCOMPARE(m.problem(), QString());
        QVERIFY(!m.guarded() && !m.unsaved());
        QCOMPARE(sidecar::parse(contents(), sidecar::gridOf(*loadScan(path).volume)).entries.size(), 1);

        // In part: what fits shows, and the file is kept until replaced on purpose.
        QJsonObject object = QJsonDocument::fromJson(contents()).object();
        QJsonArray list = object["measurements"].toArray();
        list << QJsonObject{{"kind", "ruler"}, {"plane", "axial"}, {"slice", 99}, {"points", list[0].toObject()["points"]}};
        object["measurements"] = list;
        QVERIFY(write(file, QJsonDocument(object).toJson()));
        backend.openPath(path);
        QTRY_COMPARE(opened.count(), 2);
        QCOMPARE(m.problem(), QString("partial"));
        QCOMPARE(m.skipped(), 1);
        QCOMPARE(m.count(), 1);
        QVERIFY(!m.unsaved());
        QCOMPARE(m.save(), QString("guarded"));

        // Of a scan with another grid.
        QVERIFY(write(path, niftiOf(grid(8, 6, 5, 1, 2, 3))));
        backend.openPath(path);
        QTRY_COMPARE(opened.count(), 3);
        QCOMPARE(m.problem(), QString("grid"));
        QCOMPARE(m.count(), 0);
    }

    void aFolderThatCantBeWrittenLosesNothing() {
        QTemporaryDir dir;
        const QString folder = dir.path() + "/scans";
        QVERIFY(QDir().mkpath(folder));
        const QString path = folder + "/grid.nii";
        QVERIFY(write(path, niftiOf(grid(8, 6, 4, 1, 2, 3))));
        Backend backend;
        Measurements &m = *backend.measurements();
        QSignalSpy opened(&m, &Measurements::opened);
        backend.openPath(path);
        QTRY_COMPARE(opened.count(), 1);
        m.add("ruler", 0, 2, {QPointF(0.5, 0.5), QPointF(3.5, 2.5)});

        // The folder gone: the save fails and says where, and nothing is lost.
        QVERIFY(QDir(folder).removeRecursively());
        QCOMPARE(m.save(), QString("failed"));
        QCOMPARE(backend.error(), QString("save-measurements"));
        QCOMPARE(backend.errorDetail(), folder);
        QVERIFY(m.unsaved());
        QCOMPARE(m.count(), 1);
        // Back, it saves, and the error goes.
        QVERIFY(QDir().mkpath(folder));
        QCOMPARE(m.save(), QString("saved"));
        QCOMPARE(backend.error(), QString());
        const QString file = m.file();
        QFile before(file);
        QVERIFY(before.open(QIODevice::ReadOnly));
        const QByteArray old = before.readAll();
        before.close();

        // A folder that can't be written in, though the file in it can: there
        // is nowhere for the new file to be written whole, so it fails rather
        // than write over the old one in place. Only checked where
        // permissions stop the user, which they don't for root; the folder
        // that's gone above fails for everyone.
        m.movePoint(0, 1, QPointF(5.5, 2.5));
        QVERIFY(QFile::setPermissions(folder, QFile::ReadOwner | QFile::ExeOwner));
        QFile probe(folder + "/probe");
        const bool enforced = !probe.open(QIODevice::WriteOnly);
        if (!enforced)
            probe.remove();
        if (enforced) {
            QCOMPARE(m.save(), QString("failed"));
            QCOMPARE(backend.error(), QString("save-measurements"));
            QVERIFY(m.unsaved());
            QFile after(file);
            QVERIFY(after.open(QIODevice::ReadOnly));
            QCOMPARE(after.readAll(), old);
        }
        QVERIFY(QFile::setPermissions(folder, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QCOMPARE(m.save(), QString("saved"));
        QVERIFY(!m.unsaved());
    }

    void dicomSeriesKeepTheirOwnMeasurements() {
        QTemporaryDir dir;
        const QString study = dir.path() + "/study";
        QVERIFY(QDir().mkpath(study + "/MR"));
        DicomOptions o;
        o.series = "1.1"; o.seriesNumber = 1; o.description = "T1"; o.value = 5;
        QVERIFY(write(study + "/MR/a.dcm", dicom(o)));
        QVERIFY(write(study + "/MR/b.dcm", [&] { o.position = "0\\0\\4"; return dicom(o); }()));
        o.series = "2.2"; o.seriesNumber = 2; o.description = "FLAIR"; o.value = 9;
        QVERIFY(write(study + "/MR/c.dcm", dicom(o)));

        Backend backend;
        Measurements &m = *backend.measurements();
        QSignalSpy opened(&m, &Measurements::opened);
        backend.openPath(study);
        QTRY_COMPARE(opened.count(), 1);
        QCOMPARE(backend.seriesIndex(), 0);
        const QString first = m.file();
        QVERIFY2(first.startsWith(study + "/MR/series-") && first.endsWith(".omari.json"), qPrintable(first));
        m.add("ruler", 0, 1, {QPointF(0.5, 0.5), QPointF(3.5, 2.5)});
        QCOMPARE(m.save(), QString("saved"));

        // The reader passes over it: the series are as they were.
        LoadResult result = loadScan(study);
        QCOMPARE(result.series.size(), 2);
        QCOMPARE(result.series[0].images, 2);
        QCOMPARE(result.series[1].images, 1);
        QCOMPARE(result.seriesFolder, study + "/MR");
        QCOMPARE(loadScan(study + "/MR/c.dcm").series.size(), 2);

        // The other series has its own, in the same folder.
        backend.chooseSeries(1);
        QTRY_COMPARE(opened.count(), 2);
        QCOMPARE(m.count(), 0);
        QVERIFY(m.file() != first);
        m.add("region", 0, 0, {QPointF(0.5, 0.5), QPointF(2.5, 1.5)});
        QCOMPARE(m.save(), QString("saved"));
        QCOMPARE(QDir(study + "/MR").entryList({"*.omari.json"}).size(), 2);
        backend.chooseSeries(0);
        QTRY_COMPARE(opened.count(), 3);
        QCOMPARE(m.count(), 1);
        QCOMPARE(m.list()[0].kind, Measurements::Kind::Ruler);
        // A file of the series opens the same measurements.
        backend.openPath(study + "/MR/b.dcm");
        QTRY_COMPARE(opened.count(), 4);
        QCOMPARE(m.file(), first);
        QCOMPARE(m.count(), 1);
        // Nothing about the patient or the study is written.
        QFile file(first);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray bytes = file.readAll();
        QVERIFY(!bytes.contains("T1") && !bytes.contains("1.1\""));
    }

    void commandsListSavedMeasurements() {
        QTemporaryDir dir;
        const QString path = dir.path() + "/grid.nii";
        QVERIFY(write(path, niftiOf(grid(8, 6, 4, 1, 2, 3))));
        Backend backend;
        Measurements &m = *backend.measurements();
        QSignalSpy opened(&m, &Measurements::opened);
        backend.openPath(path);
        QTRY_COMPARE(opened.count(), 1);

        QByteArray out, errors;
        QCOMPARE(runOmari({"measurements", path, "--json"}, &out), 0);
        QJsonObject listed = QJsonDocument::fromJson(out).object();
        QVERIFY(!listed["exists"].toBool());
        QCOMPARE(listed["file"].toString(), path + ".omari.json");
        QVERIFY(listed["measurements"].toArray().isEmpty());

        m.add("ruler", 0, 2, {QPointF(0.5, 0.5), QPointF(3.5, 2.5)});
        m.add("region", 0, 2, {QPointF(1.4, 0.4), QPointF(3.6, 2.6)});
        m.add("angle", 0, 1, {QPointF(6.5, 1.5), QPointF(3.5, 1.5), QPointF(3.5, 4.5)});
        QCOMPARE(m.save(), QString("saved"));
        QCOMPARE(runOmari({"measurements", path, "--json"}, &out), 0);
        listed = QJsonDocument::fromJson(out).object();
        const QJsonArray items = listed["measurements"].toArray();
        QCOMPARE(items.size(), 3);
        QCOMPARE(items[0].toObject()["kind"].toString(), QString("ruler"));
        QCOMPARE(items[0].toObject()["slice"].toInt(), 3);
        QCOMPARE(items[0].toObject()["length_mm"].toDouble(), m.list()[0].length);
        QCOMPARE(items[1].toObject()["count"].toInt(), 5);
        QCOMPARE(items[1].toObject()["mean"].toDouble(), 212.0);
        QCOMPARE(items[2].toObject()["degrees"].toDouble(), m.list()[2].degrees);
        QCOMPARE(runOmari({"measurements", path}, &out), 0);
        QVERIFY2(out.contains("ruler on axial slice 3: ") && out.contains("region on axial slice 3: 5 voxels"), out.constData());
        QCOMPARE(runOmari({"info", path, "--json"}, &out), 0);
        const QJsonObject info = QJsonDocument::fromJson(out).object()["measurements"].toObject();
        QCOMPARE(info["count"].toInt(), 3);
        QCOMPARE(info["file"].toString(), path + ".omari.json");
        QVERIFY(info["error"].isNull());
        QCOMPARE(runOmari({"info", path}, &out), 0);
        QVERIFY2(out.contains("3 saved measurements in "), out.constData());

        // A damaged file is an error for the list, and a note for info.
        QVERIFY(write(path + ".omari.json", "{"));
        QCOMPARE(runOmari({"measurements", path, "--json"}, &out, &errors), 1);
        QVERIFY2(errors.contains("is damaged"), errors.constData());
        QCOMPARE(runOmari({"info", path, "--json"}, &out), 0);
        QCOMPARE(QJsonDocument::fromJson(out).object()["measurements"].toObject()["error"].toString(), QString("json"));
    }

    void editsWhileOpeningAScanNeedTheirOwnDecision() {
        Shown shown(nifti(true));
        QVERIFY(shown.ready());
        Backend &backend = shown.backend;
        auto &m = *backend.measurements();
        auto *question = shown.window->findChild<QObject *>("unsavedQuestion");
        QVERIFY(question);
        const QString next = shown.dir.filePath("next.nii");
        QVERIFY(write(next, nifti(false)));

        // The portal has not replied yet. Escape keeps the current scan.
        QTest::keyClick(shown.window, Qt::Key_O);
        m.add("ruler", 0, 0, {QPointF(0, 0), QPointF(2, 1)});
        emit shown.picker.openSelected(QUrl::fromLocalFile(next));
        QTRY_VERIFY(question->property("opened").toBool());
        QTest::keyClick(shown.window, Qt::Key_Escape);
        QTRY_VERIFY(!question->property("visible").toBool());
        QCOMPARE(backend.fileName(), QString("scan.nii"));
        QVERIFY(m.unsaved());
        QCOMPARE(m.count(), 1);

        // Change the same ruler after the worker starts but before its
        // result can be delivered. Saving must keep the new endpoint.
        backend.openPath(next);
        backend.openSecondPath(shown.dir.filePath("scan.nii"));
        m.movePoint(0, 1, QPointF(3, 2));
        QTRY_VERIFY(question->property("opened").toBool());
        const QString file = m.file();
        const auto grid = sidecar::gridOf(*backend.scan());
        QTest::keyClick(shown.window, Qt::Key_Return);
        QTRY_COMPARE(backend.fileName(), QString("next.nii"));
        QTRY_VERIFY(backend.secondLoaded());
        const auto saved = sidecar::read(file, grid);
        QCOMPARE(saved.entries.size(), 1);
        QCOMPARE(saved.entries.first().points.last(), QPointF(3, 2));
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void aFinishedLoadCannotChangeTheQuitQuestion() {
        const bool quits = QGuiApplication::quitOnLastWindowClosed();
        QGuiApplication::setQuitOnLastWindowClosed(false);
        const auto restore = qScopeGuard([quits] { QGuiApplication::setQuitOnLastWindowClosed(quits); });
        Shown shown(nifti(true));
        QVERIFY(shown.ready());
        auto *question = shown.window->findChild<QObject *>("unsavedQuestion");
        QVERIFY(question);
        const QString next = shown.dir.filePath("next.nii");
        QVERIFY(write(next, nifti(false)));
        QSignalSpy confirm(&shown.backend, &Backend::confirmOpen);
        shown.backend.openPath(next);
        shown.backend.measurements()->add("ruler", 0, 0, {QPointF(0, 0), QPointF(2, 1)});
        // Close before the worker's result is delivered to the window.
        shown.window->close();
        QVERIFY(question->property("visible").toBool());
        QTRY_COMPARE(confirm.size(), 1);
        QTRY_VERIFY(question->property("opened").toBool());
        auto *discard = item(question->property("contentItem").value<QQuickItem *>(), "questionOther");
        QVERIFY(discard && discard->isVisible());
        QTest::mouseClick(shown.window, Qt::LeftButton, {}, discard->mapToScene(discard->boundingRect().center()).toPoint());
        QTRY_VERIFY(!shown.window->isVisible());
        QCOMPARE(shown.backend.fileName(), QString("scan.nii"));
        QVERIFY(!shown.backend.loading());
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void aScanLetGoDuringAQuestionIsMentionedAfterIt() {
        Shown shown(nifti(true));
        QVERIFY(shown.ready());
        auto *question = shown.window->findChild<QObject *>("unsavedQuestion");
        QVERIFY(question);
        const QString next = shown.dir.filePath("next.nii");
        QVERIFY(write(next, nifti(false)));
        QSignalSpy confirm(&shown.backend, &Backend::confirmOpen);
        const QString mention = "The other scan wasn't opened. Open it again when you're ready.";
        shown.backend.openPath(next);
        shown.backend.measurements()->add("ruler", 0, 0, {QPointF(0, 0), QPointF(2, 1)});
        shown.window->close();
        QTRY_COMPARE(confirm.size(), 1);
        QTRY_VERIFY(question->property("opened").toBool());
        // Not behind the question, where it would be gone before it is read.
        QVERIFY(shown.text("error") != mention);
        QTest::keyClick(shown.window, Qt::Key_Escape);
        QTRY_COMPARE(shown.text("error"), mention);
        QCOMPARE(shown.backend.fileName(), QString("scan.nii"));
        QCOMPARE(shown.backend.measurements()->count(), 1);

        // It is said once: the next question put away brings no word of it.
        QVERIFY(QMetaObject::invokeMethod(shown.window, "tell", Q_ARG(QVariant, QString("Something else"))));
        shown.window->close();
        QTRY_VERIFY(question->property("opened").toBool());
        QTest::keyClick(shown.window, Qt::Key_Escape);
        QTRY_VERIFY(!question->property("visible").toBool());
        QCOMPARE(shown.text("error"), QString("Something else"));
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void windowAsksBeforeMeasurementsAreLost() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "en\n"));
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        const QString path = dir.path() + "/grid.nii";
        QVERIFY(write(path, niftiOf(grid(8, 6, 4, 1, 2, 3))));
        const QString file = path + ".omari.json";
        // A study of two series, to switch between.
        QVERIFY(QDir().mkpath(dir.path() + "/study"));
        DicomOptions o;
        o.series = "1.1"; o.seriesNumber = 1; o.description = "T1";
        QVERIFY(write(dir.path() + "/study/a.dcm", dicom(o)));
        QVERIFY(write(dir.path() + "/study/b.dcm", [&] { o.position = "0\\0\\4"; return dicom(o); }()));
        o.series = "2.2"; o.seriesNumber = 2; o.description = "FLAIR";
        QVERIFY(write(dir.path() + "/study/c.dcm", dicom(o)));

        FakePicker picker;
        Backend backend(&picker);
        Measurements &m = *backend.measurements();
        QSignalSpy opened(&m, &Measurements::opened);
        backend.openPath(path);
        QTRY_COMPARE(opened.count(), 1);

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        // Closing the window here mustn't end the tests.
        const bool quits = QGuiApplication::quitOnLastWindowClosed();
        QGuiApplication::setQuitOnLastWindowClosed(false);
        QQuickItem *root = window->contentItem();
        auto text = [&](const QString &name) {
            QQuickItem *line = item(root, name);
            return line && line->isVisible() ? plain(line->property("text").toString()) : QString();
        };
        auto *unsavedQuestion = window->findChild<QObject *>("unsavedQuestion");
        auto *replaceQuestion = window->findChild<QObject *>("replaceQuestion");
        QVERIFY(unsavedQuestion && replaceQuestion);
        auto press = [&](QObject *popup, const QString &name) {
            auto *button = item(popup->property("contentItem").value<QQuickItem *>(), name);
            QVERIFY(button && button->isVisible());
            QTest::mouseClick(window, Qt::LeftButton, {}, button->mapToScene(QPointF(button->width() / 2, button->height() / 2)).toPoint());
        };
        auto shut = [&](QObject *popup) {
            QTest::keyClick(window, Qt::Key_Escape);
            QTRY_VERIFY(!popup->property("visible").toBool());
        };

        // Nothing drawn, nothing asked: O goes straight to the dialog.
        QCOMPARE(text("unsaved"), QString());
        QTest::keyClick(window, Qt::Key_O);
        QCOMPARE(picker.asked, 1);

        // Drawn, the window says they aren't saved, and Ctrl+S saves them.
        m.add("ruler", 0, 2, {QPointF(0.5, 0.5), QPointF(3.5, 2.5)});
        m.add("region", 0, 2, {QPointF(1.4, 0.4), QPointF(3.6, 2.6)});
        QCOMPARE(text("unsaved"), QString("Measurements not saved"));
        QTest::keyClick(window, Qt::Key_S, Qt::ControlModifier);
        QVERIFY(QFile::exists(file));
        QCOMPARE(text("unsaved"), QString());
        QCOMPARE(text("error"), QString("Saved 2 measurements in grid.nii.omari.json"));

        // Another scan asked for with some unsaved: the question first, and
        // Escape keeps everything.
        m.add("ruler", 0, 2, {QPointF(1, 1), QPointF(2, 2)});
        QTest::keyClick(window, Qt::Key_O);
        QTRY_VERIFY(unsavedQuestion->property("opened").toBool());
        QCOMPARE(picker.asked, 1);
        shut(unsavedQuestion);
        QCOMPARE(picker.asked, 1);
        QCOMPARE(m.count(), 3);
        QVERIFY(m.unsaved());
        // Return saves, then goes on.
        QTest::keyClick(window, Qt::Key_O);
        QTRY_VERIFY(unsavedQuestion->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(!unsavedQuestion->property("visible").toBool());
        QCOMPARE(picker.asked, 2);
        QVERIFY(!m.unsaved());
        QCOMPARE(sidecar::read(file, sidecar::gridOf(*loadScan(path).volume)).entries.size(), 3);

        // Opened again, they are there, and the window says so.
        emit picker.openSelected(QUrl::fromLocalFile(path));
        QTRY_COMPARE(opened.count(), 2);
        QCOMPARE(m.count(), 3);
        QCOMPARE(text("error"), QString("Showing 3 saved measurements"));
        QCOMPARE(text("unsaved"), QString());

        // Removed and saved, the file goes.
        QTest::keyClick(window, Qt::Key_Delete, Qt::ShiftModifier);
        QCOMPARE(text("unsaved"), QString("Measurements not saved"));
        QTest::keyClick(window, Qt::Key_S, Qt::ControlModifier);
        QVERIFY(!QFile::exists(file));
        QCOMPARE(text("error"), QString("Removed the saved measurements"));
        QTest::keyClick(window, Qt::Key_S, Qt::ControlModifier);
        QCOMPARE(text("error"), QString("No measurements to save"));

        // A file that couldn't be read says so, and is replaced only once
        // the user says to.
        QVERIFY(write(file, "not json"));
        emit picker.openSelected(QUrl::fromLocalFile(path));
        QTRY_COMPARE(opened.count(), 3);
        QCOMPARE(text("fileProblem"), QString("The saved measurements file is damaged."));
        m.add("ruler", 0, 2, {QPointF(0.5, 0.5), QPointF(3.5, 2.5)});
        QTest::keyClick(window, Qt::Key_S, Qt::ControlModifier);
        QTRY_VERIFY(replaceQuestion->property("opened").toBool());
        QCOMPARE(replaceQuestion->property("body").toString(),
                 QString("The saved measurements file is damaged. Saving replaces grid.nii.omari.json with the measurements shown now."));
        shut(replaceQuestion);
        QFile damaged(file);
        QVERIFY(damaged.open(QIODevice::ReadOnly));
        QCOMPARE(damaged.readAll(), QByteArray("not json"));
        damaged.close();
        QVERIFY(m.unsaved());
        QTest::keyClick(window, Qt::Key_S, Qt::ControlModifier);
        QTRY_VERIFY(replaceQuestion->property("opened").toBool());
        press(replaceQuestion, "questionAccept");
        QTRY_VERIFY(!replaceQuestion->property("visible").toBool());
        QVERIFY(!m.unsaved());
        QCOMPARE(text("fileProblem"), QString());
        QCOMPARE(sidecar::read(file, sidecar::gridOf(*loadScan(path).volume)).entries.size(), 1);

        // A folder that can't be written: said in the window, and nothing is lost.
        const QString folder = dir.path() + "/gone";
        QVERIFY(QDir().mkpath(folder));
        QVERIFY(write(folder + "/grid.nii", niftiOf(grid(8, 6, 4, 1, 2, 3))));
        emit picker.openSelected(QUrl::fromLocalFile(folder + "/grid.nii"));
        QTRY_COMPARE(opened.count(), 4);
        m.add("ruler", 0, 2, {QPointF(0.5, 0.5), QPointF(3.5, 2.5)});
        QVERIFY(QDir(folder).removeRecursively());
        QTest::keyClick(window, Qt::Key_S, Qt::ControlModifier);
        QCOMPARE(text("error"), QString("Couldn't save the measurements in %1. They are still here.").arg(folder));
        QCOMPARE(m.count(), 1);
        QCOMPARE(text("unsaved"), QString("Measurements not saved"));
        // Asked to save on the way to another scan, it stays when it can't.
        QTest::keyClick(window, Qt::Key_O);
        QTRY_VERIFY(unsavedQuestion->property("opened").toBool());
        press(unsavedQuestion, "questionAccept");
        QTRY_VERIFY(!unsavedQuestion->property("visible").toBool());
        QCOMPARE(picker.asked, 2);
        QCOMPARE(m.count(), 1);

        // Another series of the study replaces them too, so it asks; Don't
        // save goes on without.
        backend.openPath(dir.path() + "/study");
        QTRY_COMPARE(opened.count(), 5);
        m.add("ruler", 0, 0, {QPointF(0.5, 0.5), QPointF(3.5, 2.5)});
        auto *seriesList = window->findChild<QObject *>("seriesList");
        QTest::keyClick(window, Qt::Key_S);
        QTRY_VERIFY(seriesList->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Down);
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(unsavedQuestion->property("opened").toBool());
        shut(unsavedQuestion);
        QCOMPARE(backend.seriesIndex(), 0);
        QCOMPARE(m.count(), 1);
        QTest::keyClick(window, Qt::Key_S);
        QTRY_VERIFY(seriesList->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Down);
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(unsavedQuestion->property("opened").toBool());
        press(unsavedQuestion, "questionOther");
        QTRY_VERIFY(!unsavedQuestion->property("visible").toBool());
        QTRY_COMPARE(backend.seriesIndex(), 1);
        QTRY_COMPARE(opened.count(), 6);
        QCOMPARE(m.count(), 0);
        QVERIFY(QDir(dir.path() + "/study").entryList({"*.omari.json"}).isEmpty());

        // Q, and the window closed by the desktop, ask too; Escape stays.
        m.add("ruler", 0, 0, {QPointF(0.5, 0.5), QPointF(3.5, 2.5)});
        QTest::keyClick(window, Qt::Key_Q);
        QTRY_VERIFY(unsavedQuestion->property("opened").toBool());
        shut(unsavedQuestion);
        QVERIFY(window->isVisible());
        window->close();
        QTRY_VERIFY(unsavedQuestion->property("opened").toBool());
        QVERIFY(window->isVisible());
        shut(unsavedQuestion);
        QVERIFY(window->isVisible());
        QCOMPARE(m.count(), 1);
        QTest::keyClick(window, Qt::Key_Q);
        QTRY_VERIFY(unsavedQuestion->property("opened").toBool());
        press(unsavedQuestion, "questionOther");
        QTRY_VERIFY(!window->isVisible());
        QVERIFY(QDir(dir.path() + "/study").entryList({"*.omari.json"}).isEmpty());

        QGuiApplication::setQuitOnLastWindowClosed(quits);
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }

    void niftiLengthsAreInTheUnitItNames_data() {
        QTest::addColumn<int>("unit");
        QTest::addColumn<float>("written");
        QTest::addColumn<double>("millimeters");
        QTest::newRow("no unit") << 0 << 0.5f << 0.5;
        QTest::newRow("millimeters") << 2 << 0.5f << 0.5;
        QTest::newRow("meters") << 1 << 0.0005f << 0.5;
        QTest::newRow("microns") << 3 << 100.0f << 0.1;
        // Millimeters by the look of them, whatever the header says.
        QTest::newRow("meters by mistake") << 1 << 0.5f << 0.5;
    }
    void niftiLengthsAreInTheUnitItNames() {
        QFETCH(int, unit);
        QFETCH(float, written);
        QFETCH(double, millimeters);
        QTemporaryDir dir;
        QByteArray bytes = nifti(false);
        // The unit of time beside it, seconds, is no part of the length's.
        bytes[123] = char(unit | 8);
        for (int axis = 0; axis < 3; ++axis)
            putFloat(bytes, 80 + axis * 4, written);
        const float rows[3][4] = {{written, 0, 0, 10 * written}, {0, written, 0, 0}, {0, 0, written, 20 * written}};
        put<qint16>(bytes, 254, 1);
        putSform(bytes, rows);
        QVERIFY(write(dir.path() + "/scan.nii", bytes));
        const LoadResult result = loadScan(dir.path() + "/scan.nii");
        QVERIFY2(result.volume, qPrintable(result.error));
        const Volume &v = *result.volume;
        for (const double size : {v.sx, v.sy, v.sz})
            QVERIFY2(std::abs(size - millimeters) < 1e-6, qPrintable(QString::number(size)));
        QVERIFY(v.located);
        QVERIFY2(std::abs(v.origin[2] - 20 * millimeters) < 1e-5, qPrintable(QString::number(v.origin[2])));
        QVERIFY(std::abs(scan::distance(v, 0, {0, 0}, {0, 2}) - 2 * millimeters) < 1e-6);
    }

    void measurementsSavedInTheWrongUnitAreStillRead() {
        // 0.4.0 took 100 microns for 100 mm, and wrote that beside the scan.
        const sidecar::Grid was{4, 3, 2, 100, 100, 200}, now{4, 3, 2, 0.1, 0.1, 0.2};
        QTemporaryDir dir;
        const QString path = dir.path() + "/scan.nii.omari.json";
        const QList<sidecar::Entry> entries{{0, 0, 1, {{0, 0}, {2, 1}}}};
        QVERIFY(write(path, sidecar::format(entries, was)));
        const sidecar::Read read = sidecar::read(path, now);
        QCOMPARE(read.error, QString());
        QVERIFY(read.entries == entries);
        // Any other size is still another scan's.
        QCOMPARE(sidecar::read(path, {4, 3, 2, 0.1, 0.1, 200}).error, QString("grid"));
        QCOMPARE(sidecar::read(path, {4, 3, 2, 10, 10, 20}).error, QString("grid"));
    }

    void aVoxelWithNoSizeIsMeasuredInPixels() {
        QTemporaryDir dir;
        // Without a size of its own, a voxel takes the sform's.
        QByteArray bytes = nifti(true);
        for (int axis = 0; axis < 3; ++axis)
            putFloat(bytes, 80 + axis * 4, 0);
        QVERIFY(write(dir.path() + "/placed.nii", bytes));
        LoadResult result = loadScan(dir.path() + "/placed.nii");
        QVERIFY(result.volume);
        QCOMPARE(QList<double>({result.volume->sx, result.volume->sy, result.volume->sz}), QList<double>({1, 2, 3}));
        QVERIFY(result.volume->sized[0] && result.volume->sized[1] && result.volume->sized[2]);
        // With neither, nobody knows, and it isn't called a millimeter.
        bytes = nifti(false);
        for (int axis = 0; axis < 3; ++axis)
            putFloat(bytes, 80 + axis * 4, 0);
        QVERIFY(write(dir.path() + "/bare.nii", bytes));
        result = loadScan(dir.path() + "/bare.nii");
        QVERIFY(result.volume);
        for (int plane = 0; plane < 3; ++plane)
            QVERIFY(!scan::inMillimeters(*result.volume, plane));

        // A DICOM image with no pixel spacing, but a slice thickness.
        DicomOptions o;
        o.spacing.clear();
        QVERIFY(write(dir.path() + "/plain.dcm", dicom(o)));
        result = loadScan(dir.path() + "/plain.dcm");
        QVERIFY(result.volume);
        const Volume &v = *result.volume;
        QCOMPARE(QList<bool>({v.sized[0], v.sized[1], v.sized[2]}), QList<bool>({false, false, true}));
        // Where it lies can't be told either, nor so where a second scan goes.
        QVERIFY(!v.located);
        QCOMPARE(scan::distance(v, 0, {0, 0}, {3, 0}), 3.0);
        // One side in millimeters and the other not makes a length in pixels
        // of both, never a mixture.
        QVERIFY(!scan::inMillimeters(v, 1));
        QCOMPARE(scan::distance(v, 1, {0, 0}, {0, 1}), 1.0);
        QCOMPARE(scan::ellipseStats(v, 0, 0, 0, 1.5, 1, 1, 1).area, M_PI);

        Backend backend;
        backend.openPath(dir.path() + "/plain.dcm");
        QTRY_VERIFY(backend.loaded());
        QCOMPARE(backend.sized(), QVariantList({false, false, true}));
        Measurements *measurements = backend.measurements();
        measurements->add("ruler", 0, 0, {QPointF(0, 0), QPointF(3, 0)});
        measurements->add("region", 0, 0, {QPointF(0.5, 0), QPointF(2.5, 2)});
        QCOMPARE(measurements->items().first().toMap()["millimeters"].toBool(), false);
        const QStringList rows = measurements->table().trimmed().split('\n');
        const QStringList header = rows[0].split('\t');
        QVERIFY(header.contains("Length (px)") && header.contains("Area (px²)"));
        for (const QString &row : rows)
            QCOMPARE(row.count('\t'), rows[0].count('\t'));
        const QStringList ruler = rows[1].split('\t'), region = rows[2].split('\t');
        QCOMPARE(ruler[header.indexOf("Length (px)")], QString("3.00"));
        QCOMPARE(ruler[header.indexOf("Length (mm)")], QString());
        QCOMPARE(region[header.indexOf("Area (px²)")], QString("3.14"));
        QCOMPARE(region[header.indexOf("Area (mm²)")], QString());

        QByteArray out;
        QCOMPARE(runOmari({"info", dir.path() + "/plain.dcm", "--json"}, &out), 0);
        const QJsonArray voxel = QJsonDocument::fromJson(out).object()["voxel_mm"].toArray();
        QVERIFY(voxel[0].isNull() && voxel[1].isNull());
        QCOMPARE(voxel[2].toDouble(), 4.0);
        QCOMPARE(runOmari({"stats", dir.path() + "/plain.dcm", "--center", "1.5,1", "--radius", "1", "--json"}, &out), 0);
        const QJsonObject stats = QJsonDocument::fromJson(out).object();
        QVERIFY(stats["area_mm2"].isNull());
        QVERIFY(std::abs(stats["area_px2"].toDouble() - M_PI) < 1e-9);
    }

    void windowSaysWhenLengthsAreInPixels() {
        DicomOptions o;
        o.spacing.clear();
        Shown shown(dicom(o), "plain.dcm");
        QVERIFY(shown.ready());
        QTRY_VERIFY(shown.text("unsized").contains("pixels"));
        shown.backend.measurements()->add("ruler", 0, 0, {QPointF(0, 0), QPointF(3, 0)});
        QVariant labels;
        QVERIFY(QMetaObject::invokeMethod(shown.window, "annotationsOn", Q_RETURN_ARG(QVariant, labels), Q_ARG(QVariant, 0),
                                          Q_ARG(QVariant, 0), Q_ARG(QVariant, 0)));
        QCOMPARE(plain(labels.toList().first().toMap()["brief"].toString()), QString("3.0 px"));
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void aScanStoredWhiteFirstKeepsItsValues() {
        QTemporaryDir dir;
        DicomOptions o;
        o.photometric = "MONOCHROME1";
        for (int i = 0; i < 3; ++i) {
            o.instance = i + 1;
            o.position = "0\\0\\" + QByteArray::number(i * 4);
            o.value = quint16(100 * i);
            QVERIFY(write(dir.path() + QString("/%1.dcm").arg(i), dicom(o)));
        }
        const LoadResult result = loadScan(dir.path());
        QVERIFY(result.volume);
        const Volume &v = *result.volume;
        QVERIFY(v.inverted);
        // The file's values, through its rescale of 2x + 10.
        QCOMPARE(QList<float>({v.at(0, 0, 0), v.at(0, 0, 1), v.at(0, 0, 2)}), QList<float>({10, 210, 410}));
        // The lowest shows white and the highest black.
        const auto gray = [&](int slice) { return qGray(scan::renderSlice(v, 0, slice, 0, 210, 400).pixel(0, 0)); };
        QCOMPARE(gray(0), 255);
        QCOMPARE(gray(2), 0);
        QVERIFY(gray(1) > 120 && gray(1) < 135);
        // On another scan's grid it is still shown so, and laid over one in
        // color, what shows brightest alone is what glows.
        const auto same = scan::resample(v, v, 0, nullptr);
        QVERIFY(same && same->inverted);

        Backend backend;
        backend.openPath(dir.path());
        QTRY_VERIFY(backend.loaded());
        backend.setPlane(0);
        backend.setSlice(1);
        const int before = qGray(backend.image().pixel(0, 0));
        backend.brighten(0.1);
        QVERIFY(qGray(backend.image().pixel(0, 0)) > before);
    }

    void dicomTextIsReadInItsCharacterSet_data() {
        QTest::addColumn<QByteArray>("charset");
        QTest::addColumn<QByteArray>("raw");
        QTest::addColumn<QString>("text");
        QTest::newRow("none, ASCII") << QByteArray() << QByteArray("T1 ax ") << QString("T1 ax");
        QTest::newRow("none, UTF-8") << QByteArray() << QByteArray("Sch\xc3\xa4""del") << QString("Schädel");
        QTest::newRow("none, Latin-1") << QByteArray() << QByteArray("Sch\xe4""del") << QString("Schädel");
        QTest::newRow("Latin-1") << QByteArray("ISO_IR 100") << QByteArray("Sch\xe4""del") << QString("Schädel");
        QTest::newRow("Latin-2") << QByteArray("ISO_IR 101") << QByteArray("G\xb3owa") << QString("Głowa");
        QTest::newRow("Cyrillic") << QByteArray("ISO_IR 144") << QByteArray("\xbc\xde\xd7\xd3") << QString("Мозг");
        QTest::newRow("Greek") << QByteArray("ISO_IR 126") << QByteArray("\xca\xe5\xf6\xe1\xeb\xde") << QString("Κεφαλή");
        QTest::newRow("Arabic") << QByteArray("ISO_IR 127") << QByteArray("\xd1\xc3\xd3") << QString("رأس");
        QTest::newRow("Hebrew") << QByteArray("ISO_IR 138") << QByteArray("\xf8\xe0\xf9") << QString("ראש");
        QTest::newRow("Thai") << QByteArray("ISO_IR 166") << QByteArray("\xca\xc1\xcd\xa7") << QString("สมอง");
        QTest::newRow("UTF-8") << QByteArray("ISO_IR 192") << QByteArray("\xe8\x84\x91") << QString("脑");
        QTest::newRow("Chinese") << QByteArray("GB18030") << QByteArray("\xc4\xd4") << QString("脑");
        QTest::newRow("Katakana") << QByteArray("ISO_IR 13") << QByteArray("\xd4\xcf\xc0\xde") << QString("ﾔﾏﾀﾞ");
        // The examples of the DICOM standard, PS3.5 H.3 and I.2.
        QTest::newRow("Japanese") << QByteArray("\\ISO 2022 IR 87")
                                  << QByteArray("Yamada^Tarou=\x1b$B;3ED\x1b(B^\x1b$BB@O:\x1b(B=\x1b$B$d$^$@\x1b(B^\x1b$B$?$m$&\x1b(B")
                                  << QString("Yamada^Tarou=山田^太郎=やまだ^たろう");
        QTest::newRow("Katakana and kanji") << QByteArray("ISO 2022 IR 13\\ISO 2022 IR 87")
                                            << QByteArray("\xd4\xcf\xc0\xde^\xc0\xdb\xb3=\x1b$B;3ED\x1b(J^\x1b$BB@O:\x1b(J")
                                            << QString("ﾔﾏﾀﾞ^ﾀﾛｳ=山田^太郎");
        QTest::newRow("Korean") << QByteArray("\\ISO 2022 IR 149")
                                << QByteArray("Hong^Gildong=\x1b$)C\xfb\xf3^\x1b$)C\xd1\xce\xd4\xd7=\x1b$)C\xc8\xab^\x1b$)C\xb1\xe6\xb5\xbf")
                                << QString("Hong^Gildong=洪^吉洞=홍^길동");
        // A set no one knows, and bytes that aren't in the one named.
        QTest::newRow("unknown") << QByteArray("ISO_IR 999") << QByteArray("Sch\xe4""del") << QString("Schädel");
        QTest::newRow("not what it says") << QByteArray("ISO_IR 192") << QByteArray("Sch\xe4""del") << QString("Schädel");
    }
    void dicomTextIsReadInItsCharacterSet() {
        QFETCH(QByteArray, charset);
        QFETCH(QByteArray, raw);
        QFETCH(QString, text);
        QCOMPARE(decodeDicomText(raw, charset), text);
    }

    void dicomNamesReadInTheirCharacterSet() {
        QTemporaryDir dir;
        DicomOptions o;
        o.charset = "ISO_IR 100";
        o.description = "T1 Sch\xe4""del";
        o.extra << DicomOptions::Extra{0x0010, 0x0010, "PN", "M\xfcller^J\xf6rg"};
        QVERIFY(write(dir.path() + "/scan.dcm", dicom(o)));
        const LoadResult result = loadScan(dir.path() + "/scan.dcm");
        QVERIFY(result.volume);
        QCOMPARE(result.volume->description, QString("T1 Schädel"));
        QCOMPARE(result.series.first().description, QString("T1 Schädel"));
        QCOMPARE(detailMap(*result.volume)["series-description"], QString("T1 Schädel"));
        QCOMPARE(detailMap(*result.volume)["patient-name"], QString("Müller, Jörg"));
    }

    void aHeaderClaimingAHugeImageIsReportedNotAllocated() {
        QTemporaryDir dir;
        // Few bytes, claiming 65535 by 65535 pixels.
        QByteArray bytes = dicom(DicomOptions());
        const QByteArray rows = element(0x0028, 0x0010, "US", word(3)), columns = element(0x0028, 0x0011, "US", word(4));
        QCOMPARE(bytes.count(rows), 1);
        bytes.replace(rows, element(0x0028, 0x0010, "US", word(65535)));
        bytes.replace(columns, element(0x0028, 0x0011, "US", word(65535)));
        QVERIFY(write(dir.path() + "/huge.dcm", bytes));
        const LoadResult result = loadScan(dir.path() + "/huge.dcm");
        QVERIFY(!result.volume);
        QCOMPARE(result.error, QString("truncated"));
        QCOMPARE(result.detail, QString("huge.dcm"));
        QByteArray out, errors;
        QCOMPARE(runOmari({"info", dir.path() + "/huge.dcm"}, &out, &errors), 1);
        QVERIFY2(errors.contains("huge.dcm"), errors.constData());
        // No computer holds a petabyte, and every one holds a slice.
        QVERIFY(!scan::fitsInMemory(qint64(1) << 48));
        QVERIFY(scan::fitsInMemory(512 * 512));
    }

    void compressedImagesDecodeTogetherAsTheyDoAlone_data() {
        QTest::addColumn<QByteArray>("syntax");
        QTest::addColumn<QStringList>("codec");
        QTest::newRow("JPEG-LS") << QByteArray("1.2.840.10008.1.2.4.80") << QStringList{"-c:v", "jpegls"};
        QTest::newRow("JPEG 2000") << QByteArray("1.2.840.10008.1.2.4.90") << QStringList{"-c:v", "jpeg2000", "-format", "j2k", "-pred", "1"};
    }
    void compressedImagesDecodeTogetherAsTheyDoAlone() {
        QFETCH(QByteArray, syntax);
        QFETCH(QStringList, codec);
        // More than one run of ffmpeg takes, each image unlike the others.
        constexpr int images = 37, damaged = 20;
        QTemporaryDir dir;
        DicomOptions o;
        o.syntax = syntax;
        o.columns = o.rows = 16;
        for (int i = 0; i < images; ++i) {
            o.instance = i + 1;
            o.position = "0\\0\\" + QByteArray::number(i * 4);
            o.packed = encoded(codec, 1000 + i * 50);
            QVERIFY(!o.packed.isEmpty());
            QVERIFY(write(dir.path() + QString("/%1.dcm").arg(i, 2, 10, QChar('0')), dicom(o)));
        }
        LoadResult result = loadScan(dir.path());
        QVERIFY2(result.volume, qPrintable(result.error + " " + result.detail));
        QCOMPARE(result.volume->nz, images);
        for (int i = 0; i < images; ++i) {
            QCOMPARE(result.volume->at(0, 0, i), float((1000 + i * 50) * 2 + 10));
            QCOMPARE(result.volume->at(15, 15, i), float((1000 + i * 50 + 255 * 7) * 2 + 10));
        }
        // One that can't be decoded is named, and isn't filled from the rest.
        o.instance = damaged + 1;
        o.position = "0\\0\\" + QByteArray::number(damaged * 4);
        o.packed = QByteArray(200, 'x');
        QVERIFY(write(dir.path() + QString("/%1.dcm").arg(damaged), dicom(o)));
        result = loadScan(dir.path());
        QVERIFY(!result.volume);
        QCOMPARE(result.error, QString("truncated"));
        QCOMPARE(result.detail, QString("%1.dcm").arg(damaged));
    }

    void aScanOpensWithOneThreadToSpare() {
        // On a single processor, the pool the parts of the work go to has one
        // thread, which the work itself mustn't take.
        QThreadPool *pool = QThreadPool::globalInstance();
        const int threads = pool->maxThreadCount();
        pool->setMaxThreadCount(1);
        const auto restore = qScopeGuard([&] { pool->setMaxThreadCount(threads); });
        QTemporaryDir dir;
        DicomOptions o;
        o.syntax = "1.2.840.10008.1.2.4.80";
        o.columns = o.rows = 16;
        o.packed = encoded({"-c:v", "jpegls"});
        QVERIFY(write(dir.path() + "/scan.dcm", dicom(o)));
        QVERIFY(write(dir.path() + "/other.nii", nifti(true)));
        Backend backend;
        backend.openPath(dir.path() + "/scan.dcm");
        QTRY_VERIFY(backend.loaded());
        backend.openPath(dir.path() + "/other.nii");
        QTRY_COMPARE(backend.fileName(), QString("other.nii"));
        backend.openSecondPath(dir.path() + "/other.nii");
        QTRY_VERIFY(backend.secondLoaded());
    }

    void wheelStepsOnceANotch() {
        Volume v = grid(16, 16, 40, 1, 1, 1);
        Shown shown(niftiOf(v));
        QVERIFY(shown.ready());
        Backend &backend = shown.backend;
        backend.setPlane(0);
        backend.setSlice(20);
        // A touchpad sends a notch in many small parts.
        for (int i = 0; i < 24; ++i)
            shown.turn({0, 5});
        QCOMPARE(backend.slice(), 21);
        shown.turn({0, 120});
        QCOMPARE(backend.slice(), 22);
        // A fast flick can be several at once.
        shown.turn({0, -360});
        QCOMPARE(backend.slice(), 19);
        // Sideways is no turn.
        for (int i = 0; i < 10; ++i)
            shown.turn({40, 0});
        QCOMPARE(backend.slice(), 19);
        // Turning back starts over, rather than finishing what was begun.
        shown.turn({0, 100});
        shown.turn({0, -100});
        QCOMPARE(backend.slice(), 19);
        shown.turn({0, -20});
        QCOMPARE(backend.slice(), 18);
        // Zooming by parts comes to the same as by the notch.
        auto *view = shown.find("view");
        QVERIFY(view);
        const double zoom = view->property("zoom").toDouble();
        for (int i = 0; i < 12; ++i)
            shown.turn({0, 10}, Qt::ControlModifier);
        QVERIFY(std::abs(view->property("zoom").toDouble() - zoom * 1.25) < 1e-6);
        QCOMPARE(backend.slice(), 18);
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void measurementChangesAreTakenBack() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/scan.nii", nifti(true)));
        Backend backend;
        backend.openPath(dir.path() + "/scan.nii");
        QTRY_VERIFY(backend.loaded());
        Measurements *m = backend.measurements();
        const auto points = [&](int index) { return m->items()[index].toMap()["points"].toList(); };
        QVERIFY(!m->canUndo() && !m->canRedo());

        // Adding a ruler and drawing it out is one change.
        const int ruler = m->add("ruler", 0, 0, {QPointF(0, 0)});
        m->movePoint(ruler, 1, QPointF(1, 0));
        m->movePoint(ruler, 1, QPointF(3, 0));
        m->settle();
        const QVariantList drawn = points(0);
        const QVariant length = m->items()[0].toMap()["length"];
        // Dragging an end about is another.
        m->movePoint(ruler, 1, QPointF(2, 1));
        m->movePoint(ruler, 1, QPointF(1, 1));
        m->settle();
        m->undo();
        QCOMPARE(points(0), drawn);
        QCOMPARE(m->items()[0].toMap()["length"], length);
        QCOMPARE(m->selected(), 0);
        m->undo();
        QCOMPARE(m->count(), 0);
        QVERIFY(!m->canUndo());
        m->undo();
        m->redo();
        m->redo();
        QCOMPARE(m->count(), 1);
        QCOMPARE(points(0).last().toPointF(), QPointF(1, 1));
        QVERIFY(!m->canRedo());

        // One removed, and all of them cleared.
        m->add("region", 0, 0, {QPointF(0, 0), QPointF(2, 2)});
        m->settle();
        m->remove(0);
        QCOMPARE(m->count(), 1);
        m->clear();
        QCOMPARE(m->count(), 0);
        m->undo();
        QCOMPARE(m->items()[0].toMap()["kind"].toString(), QString("region"));
        m->undo();
        QCOMPARE(m->count(), 2);
        // A new change leaves nothing to do again.
        QVERIFY(m->canRedo());
        m->remove(1);
        QVERIFY(!m->canRedo());

        // An angle dropped halfway leaves nothing to take back, and undoing
        // while one is drawn drops it.
        const int angle = m->add("angle", 0, 0, {QPointF(0, 0)});
        m->setUnfinished(angle);
        m->settle();
        m->undo();
        QCOMPARE(m->count(), 1);
        QVERIFY(!m->canRedo());
        m->undo();
        QCOMPARE(m->count(), 2);
        // A whole angle, both arms, is one change.
        const int whole = m->add("angle", 0, 0, {QPointF(1, 1)});
        m->movePoint(whole, 1, QPointF(2, 1));
        m->setUnfinished(whole);
        m->settle();
        m->movePoint(whole, 2, QPointF(1, 2));
        m->setUnfinished(-1);
        QCOMPARE(m->count(), 3);
        m->undo();
        QCOMPARE(m->count(), 2);

        // Another scan has none of this one's changes.
        QVERIFY(write(dir.path() + "/other.nii", nifti(false)));
        backend.openPath(dir.path() + "/other.nii");
        QTRY_COMPARE(backend.fileName(), QString("other.nii"));
        QVERIFY(!m->canUndo() && !m->canRedo());
    }

    void windowTakesBackAMeasurement() {
        Shown shown(nifti(true));
        QVERIFY(shown.ready());
        Measurements *m = shown.backend.measurements();
        const QPoint middle(shown.window->width() / 2, shown.window->height() / 2);
        QTest::keyClick(shown.window, Qt::Key_M);
        QTest::mousePress(shown.window, Qt::LeftButton, {}, middle);
        for (int i = 1; i <= 5; ++i)
            QTest::mouseMove(shown.window, middle + QPoint(i * 12, i * 4));
        QTest::mouseRelease(shown.window, Qt::LeftButton, {}, middle + QPoint(60, 20));
        QCOMPARE(m->count(), 1);
        QTest::keyClick(shown.window, Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(m->count(), 0);
        QTest::keyClick(shown.window, Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
        QCOMPARE(m->count(), 1);
        // Clearing them all says how to have them back.
        QTest::keyClick(shown.window, Qt::Key_Delete, Qt::ShiftModifier);
        QCOMPARE(m->count(), 0);
        QTRY_VERIFY(shown.window->property("notice").toString().contains("Ctrl+Z"));
        QTest::keyClick(shown.window, Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(m->count(), 1);
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void aFileCanAskForItsOwnWindow() {
        QTemporaryDir dir;
        QByteArray bytes = nifti(true);
        putFloat(bytes, 124, 20);
        putFloat(bytes, 128, 4);
        QVERIFY(write(dir.path() + "/scan.nii", bytes));
        LoadResult result = loadScan(dir.path() + "/scan.nii");
        QVERIFY(result.volume);
        QCOMPARE(result.volume->windows.size(), 1);
        QCOMPARE(result.volume->windows[0].width, 16.0);
        QCOMPARE(result.volume->windows[0].level, 12.0);

        DicomOptions o;
        o.extra << DicomOptions::Extra{0x0028, 0x1050, "DS", "40\\600\\40\\50"}
                << DicomOptions::Extra{0x0028, 0x1051, "DS", "80\\2800\\80\\0"}
                << DicomOptions::Extra{0x0028, 0x1055, "LO", "BRAIN\\WINDOW2"};
        QVERIFY(write(dir.path() + "/scan.dcm", dicom(o)));
        result = loadScan(dir.path() + "/scan.dcm");
        QVERIFY(result.volume);
        // The same one twice counts once, one of no width not at all, and a
        // name that is only a number is no name.
        QCOMPARE(result.volume->windows.size(), 2);
        QCOMPARE(result.volume->windows[0].name, QString("BRAIN"));
        QCOMPARE(result.volume->windows[1].name, QString());
        QCOMPARE(result.volume->windows[1].width, 2800.0);
        QByteArray out;
        QCOMPARE(runOmari({"info", dir.path() + "/scan.dcm", "--json"}, &out), 0);
        const QJsonArray windows = QJsonDocument::fromJson(out).object()["file_windows"].toArray();
        QCOMPARE(windows.size(), 2);
        QCOMPARE(windows[0].toObject(), QJsonObject({{"name", "BRAIN"}, {"width", 80}, {"level", 40}}));

        // They are taken in turn, from the one that shows most of the scan
        // and back to it.
        Backend backend;
        QVERIFY(backend.nextWindow().isEmpty());
        backend.openPath(dir.path() + "/scan.dcm");
        QTRY_VERIFY(backend.loaded());
        const double width = backend.windowWidth(), level = backend.windowLevel();
        QCOMPARE(backend.nextWindow(), QVariantMap({{"file", true}, {"name", "BRAIN"}}));
        QCOMPARE(QList<double>({backend.windowWidth(), backend.windowLevel()}), QList<double>({80, 40}));
        QCOMPARE(backend.nextWindow()["name"].toString(), QString());
        QCOMPARE(backend.windowWidth(), 2800.0);
        QCOMPARE(backend.nextWindow()["file"].toBool(), false);
        QCOMPARE(QList<double>({backend.windowWidth(), backend.windowLevel()}), QList<double>({width, level}));
    }

    void windowTakesTheFilesOwnWindow() {
        QByteArray bytes = nifti(true);
        putFloat(bytes, 124, 20);
        putFloat(bytes, 128, 4);
        Shown shown(bytes);
        QVERIFY(shown.ready());
        QTest::keyClick(shown.window, Qt::Key_W);
        QCOMPARE(shown.backend.windowWidth(), 16.0);
        QTRY_COMPARE(shown.window->property("notice").toString(), QString("The file's own brightness and contrast"));
        QTest::keyClick(shown.window, Qt::Key_R);
        QVERIFY(shown.backend.windowWidth() != 16.0);
        QVERIFY(write(shown.dir.path() + "/bare.nii", nifti(true)));
        shown.backend.openPath(shown.dir.path() + "/bare.nii");
        QTRY_COMPARE(shown.backend.fileName(), QString("bare.nii"));
        QTest::keyClick(shown.window, Qt::Key_W);
        QTRY_VERIFY(shown.window->property("notice").toString().contains("no brightness"));
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void aPictureCanCarryItsMeasurements() {
        Shown shown(niftiOf(grid(40, 30, 6, 1, 1, 1)));
        QVERIFY(shown.ready());
        Backend &backend = shown.backend;
        backend.setPlane(0);
        backend.measurements()->add("ruler", 0, backend.slice(), {QPointF(5, 15), QPointF(35, 15)});
        // The plain picture stays the slice and nothing else.
        QTest::keyClick(shown.window, Qt::Key_E);
        QVERIFY(shown.picker.offered.fileName().endsWith(".png"));
        QVERIFY(!shown.picker.offered.fileName().contains("measured"));
        emit shown.picker.saveSelected(QUrl::fromLocalFile(shown.dir.path() + "/plain.png"));
        QTRY_VERIFY(QFile::exists(shown.dir.path() + "/plain.png"));
        QCOMPARE(QImage(shown.dir.path() + "/plain.png").size(), QSize(40, 30));

        QTest::keyClick(shown.window, Qt::Key_E, Qt::ShiftModifier);
        QVERIFY(shown.picker.offered.fileName().endsWith("-measured.png"));
        // It is of the moment it was asked for.
        backend.measurements()->clear();
        emit shown.picker.saveSelected(QUrl::fromLocalFile(shown.dir.path() + "/measured.png"));
        QTRY_VERIFY(QFile::exists(shown.dir.path() + "/measured.png"));
        const QImage picture(shown.dir.path() + "/measured.png");
        QVERIFY(picture.width() >= 1024);
        // The slice is gray, so whatever is in color is the measurement.
        int colored = 0;
        for (int y = 0; y < picture.height(); ++y)
            for (int x = 0; x < picture.width(); ++x)
                colored += picture.pixelColor(x, y).hsvSaturation() > 80;
        QVERIFY2(colored > 500, qPrintable(QString::number(colored)));
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));

        // From the terminal, with what is saved beside the scan.
        const Volume v = *loadScan(shown.dir.path() + "/scan.nii").volume;
        QVERIFY(write(sidecar::pathFor(shown.dir.path() + "/scan.nii", {}, {}),
                      sidecar::format({{0, 0, 2, {{5, 15}, {35, 15}}}, {0, 0, 3, {{5, 15}, {35, 15}}}}, sidecar::gridOf(v))));
        QByteArray out, errors;
        const QString file = shown.dir.path() + "/terminal.png";
        QVERIFY2(runOmari({"export", shown.dir.path() + "/scan.nii", file, "--slice", "3", "--annotate", "--json"}, &out, &errors) == 0,
                 errors.constData());
        QCOMPARE(QJsonDocument::fromJson(out).object()["measurements"].toInt(), 1);
        QVERIFY(QImage(file).width() >= 1024);
        QCOMPARE(runOmari({"export", shown.dir.path() + "/scan.nii", file, "--slice", "3"}, &out, &errors), 0);
        QCOMPARE(QImage(file).size(), QSize(40, 30));
    }

    void numbersAreWrittenAsOmarchyWritesThem() {
        // Omarchy writes Arabic with Western digits, where Qt's own Arabic
        // has others: counts and measures must agree.
        QTemporaryDir omarchy;
        QVERIFY(QDir(omarchy.path()).mkpath("default/i18n"));
        QVERIFY(write(omarchy.path() + "/default/i18n/locales.json", "{\"ar\": {\"formatLocale\": \"ar_AE\"}}"));
        const QByteArray before = qgetenv("OMARCHY_PATH");
        const bool wasSet = qEnvironmentVariableIsSet("OMARCHY_PATH");
        const auto restore = qScopeGuard([&] {
            wasSet ? qputenv("OMARCHY_PATH", before) : qunsetenv("OMARCHY_PATH");
            QLocale::setDefault(QLocale("en_US"));
        });
        qputenv("OMARCHY_PATH", omarchy.path().toUtf8());
        Shown shown(nifti(true));
        QVERIFY(shown.ready());
        QVERIFY(write(shown.dir.path() + "/language", "ar\n"));
        QTRY_COMPARE(shown.translator.language(), QString("ar"));
        QTRY_VERIFY2(shown.text("position").contains('2'), qPrintable(shown.text("position")));
        QTRY_VERIFY2(shown.text("window").contains(QRegularExpression("[0-9]")), qPrintable(shown.text("window")));
        QVERIFY2(!shown.text("window").contains(QRegularExpression("[\u0660-\u0669]")), qPrintable(shown.text("window")));
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void linesKeepNumbersWithTheirUnits() {
        Shown shown(nifti(true));
        QVERIFY(shown.ready());
        auto raw = [&](const char *name) { return shown.find(name)->property("text").toString(); };
        QVERIFY2(raw("window").contains(QString("Level\u00a0")), qPrintable(raw("window")));
        // Right to left, every item is isolated, or the unit of one number
        // is drawn beside the next; and the line says which way it runs.
        QVERIFY(write(shown.dir.path() + "/language", "ar\n"));
        QTRY_COMPARE(shown.translator.language(), QString("ar"));
        QTRY_VERIFY2(raw("window").startsWith(QString("\u200f\u2068")), qPrintable(raw("window")));
        QCOMPARE(raw("window").count(QChar(0x2068)), 2);
        QCOMPARE(raw("window").count(QChar(0x2069)), 2);
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void theShortcutsArePointedToUntilAScanIsOpen() {
        // With no scan open a click on the hint shows them. Once one is, the
        // bar is left to the scan. F1 shows and hides them in either, and
        // ? does nothing.
        Shown empty(QByteArray("not a scan"));
        QVERIFY(empty.window && QTest::qWaitForWindowExposed(empty.window));
        QQuickItem *hint = empty.find("emptyShortcutsHint");
        QTRY_VERIFY(hint->isVisible());
        QVERIFY(rested(empty.window));
        auto *help = empty.window->findChild<QObject *>("help");
        QVERIFY(help && !help->property("opened").toBool());
        QTest::keyClick(empty.window, Qt::Key_Question);
        QTest::qWait(100);
        QVERIFY(!help->property("visible").toBool());
        QTest::mouseClick(empty.window, Qt::LeftButton, {}, hint->mapToScene(QPointF(hint->width() / 2, hint->height() / 2)).toPoint());
        QTRY_VERIFY(help->property("opened").toBool());
        Shown shown(nifti(true));
        QVERIFY(shown.ready());
        QTRY_VERIFY(!shown.find("emptyShortcutsHint")->isVisible());
        QVERIFY(!shown.find("shortcutsHint"));
        help = shown.window->findChild<QObject *>("help");
        QVERIFY(help && !help->property("opened").toBool());
        QTest::keyClick(shown.window, Qt::Key_Question);
        QTest::qWait(100);
        QVERIFY(!help->property("visible").toBool());
        // F1 puts them away too, with something typed as without.
        for (const bool typed : {false, true}) {
            openHelp(shown.window);
            QTRY_VERIFY(help->property("opened").toBool());
            if (typed)
                QTest::keyClick(shown.window, 'q');
            QTest::keyClick(shown.window, Qt::Key_F1);
            QTRY_VERIFY(!help->property("visible").toBool());
        }
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void theStageLiftsATooDarkAccent() {
        Shown shown(nifti(true));
        QVERIFY(shown.ready());
        auto drawn = [&] { return shown.find("view")->property("annotationColor").value<QColor>(); };
        QCOMPARE(drawn(), shown.theme.accent());
        QVERIFY(QDir(shown.dir.path()).mkpath("theme"));
        QVERIFY(write(shown.dir.path() + "/theme/colors.toml",
                      "mode = \"light\"\naccent = \"#24407a\"\nbackground = \"#ffffff\"\nforeground = \"#000000\"\n"));
        QTRY_COMPARE(shown.theme.accent(), QColor("#24407a"));
        QTRY_VERIFY2(drawn().lightnessF() > 0.55, qPrintable(drawn().name()));
        // Still the theme's own hue.
        QVERIFY(std::abs(drawn().hslHueF() - QColor("#24407a").hslHueF()) < 0.02);
        // A gray would be lost on the gray slice, so it goes lighter.
        QVERIFY(write(shown.dir.path() + "/theme/colors.toml",
                      "mode = \"light\"\naccent = \"#6e6e6e\"\nbackground = \"#ffffff\"\nforeground = \"#000000\"\n"));
        QTRY_COMPARE(shown.theme.accent(), QColor("#6e6e6e"));
        QTRY_VERIFY2(drawn().lightnessF() > 0.75, qPrintable(drawn().name()));
    }

    void aNoticeKeepsToTheLargePane() {
        // With the three planes it is at the foot of the large one, over no
        // line between panes and no small pane, whichever plane is large
        // and wherever the small ones go.
        Shown shown(nifti(true));
        QVERIFY(shown.ready());
        shown.window->resize(1100, 760);
        shown.backend.setLayout(1);
        QTRY_VERIFY(shown.find("pane0") && shown.find("pane0")->isVisible());
        shown.window->setProperty("notice", QString("Copied 2 measurements"));
        auto *plate = shown.find("noticePlate");
        QTRY_VERIFY(plate->isVisible());
        auto scene = [](QQuickItem *it) { return it->mapRectToScene(QRectF(0, 0, it->width(), it->height())); };
        for (const QSize size : {QSize(1100, 760), QSize(760, 1000)}) {
            shown.window->resize(size);
            QTRY_COMPARE(shown.window->size(), size);
            for (int plane = 0; plane < 3; ++plane) {
                shown.backend.setPlane(plane);
                QQuickItem *large = shown.find(QString("pane%1").arg(plane));
                QTRY_VERIFY(scene(large).contains(scene(plate)));
                QVERIFY(std::abs(scene(plate).center().x() - scene(large).center().x()) < 1);
                QVERIFY(scene(plate).bottom() > scene(large).bottom() - 60);
            }
        }
        shown.backend.setPlane(0);
        shown.window->resize(1100, 760);
        shown.window->setProperty("notice", QString());
        QTRY_VERIFY(!plate->isVisible());
        // In one plane it is in the middle, as before.
        shown.backend.setLayout(0);
        shown.window->setProperty("notice", QString("Copied 2 measurements"));
        QTRY_VERIFY(std::abs(scene(plate).center().x() - shown.window->width() / 2.0) < 1);
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void contentIsWhereTheScanIsBright() {
        // Air around a block: 6 to 25 of 40 across, 8 to 19 of 32 down and
        // 5 to 12 of 20 through.
        const Volume block = airAround(40, 32, 20, {6, 25}, {8, 19}, {5, 12});
        // The block and a little room round it: a voxel, here.
        QCOMPARE(block.content[0][0], 5);
        QCOMPARE(block.content[0][1], 26);
        QCOMPARE(block.content[1][0], 7);
        QCOMPARE(block.content[1][1], 20);
        QCOMPARE(block.content[2][0], 4);
        QCOMPARE(block.content[2][1], 13);

        // A few bright voxels out in the air are noise, not the scan.
        Volume noisy = block;
        for (int z = 6; z < 9; ++z)
            noisy.voxels[(qsizetype(z) * 32 + 10) * 40 + 0] = 100;
        scan::measureRange(noisy);
        QCOMPARE(noisy.content[0][0], 5);
        QCOMPARE(noisy.content[0][1], 26);

        // The whole volume when there is nothing to tell apart: a picture
        // shown white on black the other way round, one with no brighter
        // part, and one too small to crop.
        auto whole = [](const Volume &v) {
            return v.content[0][0] == 0 && v.content[0][1] == v.nx - 1 && v.content[1][0] == 0 && v.content[1][1] == v.ny - 1
                   && v.content[2][0] == 0 && v.content[2][1] == v.nz - 1;
        };
        Volume inverted = block;
        inverted.inverted = true;
        scan::measureRange(inverted);
        QVERIFY(whole(inverted));
        Volume flat = block;
        flat.voxels.fill(7);
        scan::measureRange(flat);
        QVERIFY(whole(flat));
        QVERIFY(whole(grid(8, 6, 4, 1, 2, 3)));
        // A block that reaches the edges stays within them.
        QVERIFY(whole(airAround(40, 32, 20, {0, 39}, {0, 31}, {0, 19})));

        // Each plane's picture has it as a part of itself, z running up.
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/block.nii", niftiOf(block)));
        FakePicker picker;
        Backend backend(&picker);
        QCOMPARE(backend.planeView(0)->content(), QRectF(0, 0, 1, 1));
        backend.openPath(dir.path() + "/block.nii");
        QTRY_VERIFY(backend.loaded());
        auto near = [](const QRectF &a, const QRectF &b) {
            return std::abs(a.left() - b.left()) < 1e-9 && std::abs(a.top() - b.top()) < 1e-9
                   && std::abs(a.right() - b.right()) < 1e-9 && std::abs(a.bottom() - b.bottom()) < 1e-9;
        };
        const QRectF axial = backend.planeView(0)->content(), coronal = backend.planeView(1)->content(),
                     sagittal = backend.planeView(2)->content();
        QVERIFY2(near(axial, QRectF(QPointF(5 / 40.0, 7 / 32.0), QPointF(27 / 40.0, 21 / 32.0))),
                 qPrintable(QString("%1 %2 %3 %4").arg(axial.left()).arg(axial.top()).arg(axial.right()).arg(axial.bottom())));
        QVERIFY2(near(coronal, QRectF(QPointF(5 / 40.0, 6 / 20.0), QPointF(27 / 40.0, 16 / 20.0))),
                 qPrintable(QString("%1 %2 %3 %4").arg(coronal.left()).arg(coronal.top()).arg(coronal.right()).arg(coronal.bottom())));
        QVERIFY2(near(sagittal, QRectF(QPointF(7 / 32.0, 6 / 20.0), QPointF(21 / 32.0, 16 / 20.0))),
                 qPrintable(QString("%1 %2 %3 %4").arg(sagittal.left()).arg(sagittal.top()).arg(sagittal.right()).arg(sagittal.bottom())));
    }

    void aSliceFitsItsContent() {
        SliceItem view;
        view.setSize({400, 400});
        QImage image(100, 100, QImage::Format_Grayscale8);
        image.fill(200);
        view.setImage(image);
        QVERIFY(view.fitted());
        QCOMPARE(view.property("zoom").toDouble(), 1.0);
        auto close = [](QPointF a, QPointF b) { return (a - b).manhattanLength() < 0.01; };

        // Half of the slice each way, off its middle: drawn twice as large,
        // its corners in the view's.
        view.setContent(QRectF(0.1, 0.2, 0.5, 0.5));
        QVERIFY(view.fitted());
        QCOMPARE(view.property("zoom").toDouble(), 2.0);
        QVERIFY(close(view.fromImage(10, 20), QPointF(0, 0)));
        QVERIFY(close(view.fromImage(60, 70), QPointF(400, 400)));

        // In another room it fits again: the content fills the height, and
        // the slice, now only as wide as the view, stays in the middle.
        view.setSize({600, 300});
        QVERIFY(view.fitted());
        QCOMPARE(view.property("zoom").toDouble(), 2.0);
        QCOMPARE(view.fromImage(0, 20).y(), 0.0);
        QCOMPARE(view.fromImage(0, 70).y(), 300.0);
        QVERIFY(close(view.fromImage(0, 20), QPointF(0, 0)));
        QVERIFY(close(view.fromImage(100, 70), QPointF(600, 300)));
        // The room left around it is kept.
        view.setSize({400, 400});
        view.setMargin(40);
        QVERIFY(close(view.fromImage(10, 20), QPointF(40, 40)));
        QVERIFY(close(view.fromImage(60, 70), QPointF(360, 360)));
        view.setMargin(0);
        QVERIFY(close(view.fromImage(10, 20), QPointF(0, 0)));

        // Zoomed by hand it is no longer fitted, and keeps its zoom in
        // another room, until it is reset.
        QSignalSpy fittedChanged(&view, &SliceItem::fittedChanged);
        view.zoomBy(1.25, 200, 200);
        QVERIFY(!view.fitted());
        QCOMPARE(fittedChanged.count(), 1);
        QCOMPARE(view.property("zoom").toDouble(), 2.5);
        view.setSize({600, 300});
        QCOMPARE(view.property("zoom").toDouble(), 2.5);
        view.setSize({400, 400});
        QCOMPARE(view.property("zoom").toDouble(), 2.5);
        view.resetZoom();
        QVERIFY(view.fitted());
        QCOMPARE(fittedChanged.count(), 2);
        QCOMPARE(view.property("zoom").toDouble(), 2.0);
        QVERIFY(close(view.fromImage(10, 20), QPointF(0, 0)));
        // Moved, or set to a view of someone else's, the same.
        view.panBy(10, 0);
        QVERIFY(!view.fitted());
        QVERIFY(close(view.fromImage(10, 20), QPointF(10, 0)));
        view.setSize({500, 500});
        QCOMPARE(view.property("zoom").toDouble(), 2.0);
        view.setSize({400, 400});
        view.resetZoom();
        QVERIFY(view.fitted());
        view.setView(1.5, QPointF(3, 4));
        QVERIFY(!view.fitted());
        QCOMPARE(view.property("zoom").toDouble(), 1.5);
        view.resetZoom();

        // A content that is nearly the whole slice leaves the slice whole,
        // and a speck is not blown up past three times.
        view.setContent(QRectF(0.02, 0.03, 0.95, 0.95));
        QVERIFY(view.fitted());
        QCOMPARE(view.property("zoom").toDouble(), 1.0);
        QVERIFY(close(view.fromImage(0, 0), QPointF(0, 0)));
        view.setContent(QRectF(0.45, 0.45, 0.1, 0.1));
        QCOMPARE(view.property("zoom").toDouble(), 3.0);
        QVERIFY(close(view.fromImage(50, 50), QPointF(200, 200)));
        // A content near a corner doesn't pull the slice's edge into the
        // view: the slice covers it from side to side.
        view.setContent(QRectF(0, 0, 0.5, 0.5));
        QCOMPARE(view.property("zoom").toDouble(), 2.0);
        QVERIFY(close(view.fromImage(0, 0), QPointF(0, 0)));
        // Nothing, or something outside the slice, is the whole slice.
        view.setContent(QRectF());
        QCOMPARE(view.content(), QRectF(0, 0, 1, 1));
        QCOMPARE(view.property("zoom").toDouble(), 1.0);
        view.setContent(QRectF(-0.5, 0.25, 1, 0.5));
        QCOMPARE(view.content(), QRectF(0, 0.25, 0.5, 0.5));
    }

    void windowFitsTheSliceToTheHead() {
        // A block in the middle half of a scan that is mostly air.
        Shown shown(niftiOf(airAround(48, 48, 24, {12, 35}, {12, 35}, {6, 17})));
        QVERIFY(shown.ready());
        shown.window->resize(900, 700);
        QTRY_COMPARE(shown.window->size(), QSize(900, 700));
        QQuickItem *view = shown.find("view");
        auto zoom = [&] { return view->property("zoom").toDouble(); };
        // The block's corners in the view, from the content of the plane.
        auto block = [&] {
            const QRectF content = shown.backend.planeView(0)->content();
            QPointF from, to;
            QMetaObject::invokeMethod(view, "fromImage", Q_RETURN_ARG(QPointF, from), Q_ARG(double, content.left() * 48), Q_ARG(double, content.top() * 48));
            QMetaObject::invokeMethod(view, "fromImage", Q_RETURN_ARG(QPointF, to), Q_ARG(double, content.right() * 48), Q_ARG(double, content.bottom() * 48));
            return QRectF(from, to);
        };
        auto inside = [&] { return QRectF(-0.5, -0.5, view->width() + 1, view->height() + 1).contains(block()); };

        // It opens larger than the whole slice would be, the block all in
        // view and filling most of the height, and the corner doesn't call
        // that a zoom.
        QTRY_VERIFY(zoom() > 1.5);
        // Once the bar below has taken its room.
        QTest::qWait(200);
        QVERIFY(view->property("fitted").toBool());
        QVERIFY(inside());
        QVERIFY2(block().height() > view->height() * 0.75, qPrintable(QString::number(block().height())));
        QVERIFY(!shown.find("zoom")->isVisible());

        // A smaller window fits it again.
        const double before = zoom(), tall = block().height();
        shown.window->resize(720, 600);
        QTRY_COMPARE(shown.window->size(), QSize(720, 600));
        QTRY_VERIFY(block().height() < tall - 20);
        QVERIFY(view->property("fitted").toBool());
        QVERIFY(inside());
        QVERIFY(block().height() > view->height() * 0.75);
        QVERIFY(!shown.find("zoom")->isVisible());
        shown.window->resize(900, 700);
        QTRY_COMPARE(shown.window->size(), QSize(900, 700));
        QTRY_VERIFY(std::abs(block().height() - tall) < 1);
        QCOMPARE(zoom(), before);

        // + zooms from there, and the corner says by how much of the whole
        // slice; the window's size then leaves the zoom alone.
        QTest::keyClick(shown.window, Qt::Key_Plus);
        QVERIFY(!view->property("fitted").toBool());
        QCOMPARE(zoom(), before * 1.25);
        QTRY_VERIFY(shown.find("zoom")->isVisible());
        QCOMPARE(shown.text("zoom"), QString("Zoom %1%").arg(std::lround(before * 125)));
        shown.window->resize(720, 600);
        QTRY_COMPARE(shown.window->size(), QSize(720, 600));
        QTest::qWait(50);
        QCOMPARE(zoom(), before * 1.25);
        QVERIFY(!view->property("fitted").toBool());
        shown.window->resize(900, 700);
        QTRY_COMPARE(shown.window->size(), QSize(900, 700));

        // 0 fits it again.
        QTest::keyClick(shown.window, Qt::Key_0);
        QVERIFY(view->property("fitted").toBool());
        QTRY_COMPARE(zoom(), before);
        QVERIFY(inside());
        QTRY_VERIFY(!shown.find("zoom")->isVisible());

        // Each of the three planes is fitted to its own picture.
        QTest::keyClick(shown.window, Qt::Key_V);
        QVERIFY(rested(shown.window));
        for (int plane = 0; plane < 3; ++plane) {
            QQuickItem *pane = shown.find(QString("pane%1.view").arg(plane));
            QTRY_VERIFY(pane->isVisible() && pane->width() > 0);
            QVERIFY(pane->property("fitted").toBool());
            QVERIFY2(pane->property("zoom").toDouble() > 1.3, qPrintable(QString::number(pane->property("zoom").toDouble())));
        }
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void backendStepsAPlaneOfItsOwn() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/grid.nii", niftiOf(grid(8, 6, 4, 1, 2, 3))));
        FakePicker picker;
        Backend backend(&picker);
        // Nothing to step without a scan.
        backend.stepPlane(1, 1);
        backend.openPath(dir.path() + "/grid.nii");
        QTRY_VERIFY(backend.loaded());
        auto slices = [&] {
            return QList<int>({backend.planeView(0)->slice(), backend.planeView(1)->slice(), backend.planeView(2)->slice()});
        };
        QCOMPARE(backend.plane(), 0);
        QCOMPARE(slices(), QList<int>({2, 3, 4}));

        // A plane that isn't the one the keys act on steps by itself, and
        // the keys' plane stays.
        backend.stepPlane(2, 1);
        QCOMPARE(slices(), QList<int>({2, 3, 5}));
        backend.stepPlane(1, -2);
        QCOMPARE(slices(), QList<int>({2, 1, 5}));
        QCOMPARE(backend.plane(), 0);
        // The keys' own plane, as step does.
        backend.stepPlane(0, 1);
        QCOMPARE(slices(), QList<int>({3, 1, 5}));
        QCOMPARE(backend.slice(), 3);
        // It stops at the ends.
        backend.stepPlane(2, 100);
        QCOMPARE(slices(), QList<int>({3, 1, 7}));
        backend.stepPlane(1, -100);
        QCOMPARE(slices(), QList<int>({3, 0, 7}));
        // The planes are linked through one point, which moved with them.
        QCOMPARE(QList<int>({backend.pointX(), backend.pointY(), backend.pointZ()}), QList<int>({7, 0, 3}));
        // No such plane, nothing happens.
        backend.stepPlane(3, 1);
        backend.stepPlane(-1, 1);
        QCOMPARE(slices(), QList<int>({3, 0, 7}));
    }

    void threePlanesAreOneLargeAndTwoSmall() {
        Shown shown(niftiOf(grid(8, 6, 4, 1, 2, 3)));
        QVERIFY(shown.ready());
        shown.window->setMinimumSize(QSize(0, 0));
        shown.backend.setLayout(1);
        QQuickItem *panes[3];
        for (int plane = 0; plane < 3; ++plane) {
            panes[plane] = shown.find(QString("pane%1").arg(plane));
            QVERIFY(panes[plane]);
            QTRY_VERIFY(panes[plane]->isVisible());
        }
        auto scene = [](QQuickItem *it) { return it->mapRectToScene(QRectF(0, 0, it->width(), it->height())); };
        // Axial, sagittal, coronal: the small ones keep that order.
        const QList<int> order{0, 2, 1};

        struct Case {
            QSize size;
            bool beside;
        };
        for (const Case &c : {Case{{720, 600}, true}, Case{{960, 720}, true}, Case{{760, 1000}, false}}) {
            shown.window->resize(c.size);
            QTRY_COMPARE(shown.window->size(), c.size);
            QTRY_COMPARE(shown.window->contentItem()->size(), QSizeF(c.size));
            QTRY_COMPARE(scene(shown.find("stage")).width(), double(c.size.width()));
            QTest::qWait(50);
            const QRectF stage = scene(shown.find("stage"));
            for (int large = 0; large < 3; ++large) {
                const QString where = QString("%1x%2, plane %3: ").arg(c.size.width()).arg(c.size.height()).arg(large);
                shown.backend.setPlane(large);
                QTRY_VERIFY2(panes[large]->property("large").toBool(), qPrintable(where));
                QVERIFY(rested(shown.window));
                QList<int> small = order;
                small.removeAll(large);
                QTRY_VERIFY2(panes[large]->width() > panes[small[0]]->width() || panes[large]->height() > panes[small[0]]->height(), qPrintable(where));
                const QRectF big = scene(panes[large]), first = scene(panes[small[0]]), second = scene(panes[small[1]]);
                // The large one starts the stage's room for the planes, and
                // has about four times the room of a small one.
                QCOMPARE(panes[large]->position(), QPointF(0, 0));
                for (int plane : small) {
                    QVERIFY2(!panes[plane]->property("large").toBool(), qPrintable(where));
                    const QRectF it = scene(panes[plane]);
                    QVERIFY2(big.width() * big.height() > 3.5 * it.width() * it.height(), qPrintable(where + "the large pane is not large"));
                }
                QVERIFY2(std::abs(first.width() - second.width()) < 1 && std::abs(first.height() - second.height()) < 1, qPrintable(where));
                if (c.beside) {
                    // Beside it, one above the other.
                    QVERIFY2(first.left() > big.right() && second.left() > big.right(), qPrintable(where + "not beside"));
                    QVERIFY2(std::abs(first.top() - big.top()) < 1 && second.top() > first.bottom(), qPrintable(where + "out of order"));
                    QVERIFY2(std::abs(second.bottom() - big.bottom()) < 1, qPrintable(where));
                } else {
                    // Below it, one beside the other, whichever way the
                    // language runs: left and right are the patient's.
                    QVERIFY2(first.top() > big.bottom() && second.top() > big.bottom(), qPrintable(where + "not below"));
                    QVERIFY2(std::abs(first.left() - big.left()) < 1 && second.left() > first.right(), qPrintable(where + "out of order"));
                    QVERIFY2(std::abs(second.right() - big.right()) < 1, qPrintable(where));
                }
                // None covers another, and none leaves the stage.
                const QRectF all[3] = {big, first, second};
                for (int i = 0; i < 3; ++i) {
                    QVERIFY2(stage.adjusted(-0.5, -0.5, 0.5, 0.5).contains(all[i]), qPrintable(where + "a pane leaves the stage"));
                    for (int j = i + 1; j < 3; ++j) {
                        const QRectF both = all[i].intersected(all[j]);
                        QVERIFY2(both.width() < 0.5 || both.height() < 0.5, qPrintable(where + "panes overlap"));
                    }
                }
                // A small pane says which plane it is and where its slice
                // is; the large one is the one the corner lines are about.
                QVERIFY2(!shown.find(QString("pane%1.caption").arg(large))->isVisible(), qPrintable(where));
                for (int plane : small) {
                    QQuickItem *caption = shown.find(QString("pane%1.caption").arg(plane));
                    QVERIFY2(caption->isVisible(), qPrintable(where));
                    QVERIFY2(scene(panes[plane]).adjusted(-0.5, -0.5, 0.5, 0.5).contains(scene(caption)), qPrintable(where + "a caption leaves its pane"));
                    const int at = shown.backend.planeView(plane)->slice() + 1, of = shown.backend.planeView(plane)->sliceCount();
                    const QString label = shown.text(QString("pane%1.label").arg(plane));
                    QVERIFY2(label == QString("Slice %1 of %2").arg(at).arg(of) || label == QString("%1 / %2").arg(at).arg(of), qPrintable(where + label));
                }
                const QRectF about = scene(shown.find("aboutPlate"));
                QVERIFY2(big.adjusted(-0.5, -0.5, 0.5, 0.5).contains(about), qPrintable(where + "the scan's lines leave the large pane"));
            }
        }

        // A click on a small pane's caption makes its plane the large one;
        // a click on its slice only points.
        shown.window->resize(960, 720);
        QTRY_COMPARE(shown.window->size(), QSize(960, 720));
        QTRY_COMPARE(scene(shown.find("stage")).width(), 960.0);
        QTest::qWait(50);
        shown.backend.setPlane(0);
        QTRY_VERIFY(panes[0]->property("large").toBool());
        auto middle = [&](QQuickItem *it) { return scene(it).center().toPoint(); };
        QQuickItem *coronalCaption = shown.find("pane1.captionArea");
        QVERIFY(coronalCaption && coronalCaption->isVisible());
        QTest::mouseClick(shown.window, Qt::LeftButton, {}, middle(panes[2]));
        QCOMPARE(shown.backend.plane(), 0);
        QTest::mouseClick(shown.window, Qt::LeftButton, {}, middle(coronalCaption));
        QCOMPARE(shown.backend.plane(), 1);
        QTRY_VERIFY(panes[1]->property("large").toBool());
        QTRY_COMPARE(panes[1]->position(), QPointF(0, 0));
        QVERIFY(!panes[0]->property("large").toBool());
        QVERIFY(!shown.find("pane1.captionArea")->isVisible());
        // And the keys now walk that plane.
        const int coronal = shown.backend.planeView(1)->slice();
        QTest::keyClick(shown.window, Qt::Key_Up);
        QCOMPARE(shown.backend.planeView(1)->slice(), coronal + 1);

        // The wheel over a small pane steps that pane's plane, and leaves
        // the large one large.
        auto turn = [&](QQuickItem *over, int delta) {
            const QPointF at = scene(over).center();
            QWheelEvent event(at, shown.window->mapToGlobal(at), QPoint(), QPoint(0, delta), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
            QCoreApplication::sendEvent(shown.window, &event);
        };
        auto slices = [&] {
            return QList<int>({shown.backend.planeView(0)->slice(), shown.backend.planeView(1)->slice(), shown.backend.planeView(2)->slice()});
        };
        // From the middle of the scan: x 4, y 3, z 2.
        shown.backend.pointAt(0, 4.5, 3.5);
        shown.backend.stepPlane(0, 2 - shown.backend.planeView(0)->slice());
        QCOMPARE(slices(), QList<int>({2, 3, 4}));
        turn(shown.find("pane2.view"), 120);
        QCOMPARE(slices(), QList<int>({2, 3, 5}));
        turn(shown.find("pane0.view"), -120);
        QCOMPARE(slices(), QList<int>({1, 3, 5}));
        QCOMPARE(shown.backend.plane(), 1);
        QVERIFY(panes[1]->property("large").toBool());
        // Their captions follow.
        const QString sagittal = shown.text("pane2.label");
        QVERIFY2(sagittal == "Slice 6 of 8" || sagittal == "6 / 8", qPrintable(sagittal));
        // Over the large one it steps the large one's.
        turn(shown.find("pane1.view"), 120);
        QCOMPARE(slices(), QList<int>({1, 4, 5}));
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void hintsComeAndGo() {
        // A scan of three volumes says once how to get to the others.
        Shown shown(niftiOf(grid(8, 6, 4, 1, 2, 3, 3)));
        QVERIFY(shown.ready());
        QQuickItem *hint = shown.find("hint");
        QVERIFY(hint);
        auto said = [&] { return plain(shown.window->property("hint").toString()); };
        QTRY_COMPARE(said(), QString("Volume 1 of 3 · [ ] to step"));
        QTRY_VERIFY(hint->isVisible());
        QCOMPARE(shown.text("hint").replace('\n', " · "), said());
        // What stays true stays said, in the scan's own corner.
        QCOMPARE(shown.text("volumeLine"), QString("Volume 1 of 3"));

        // A tool says how it is used, in place of what was said before.
        QTest::keyClick(shown.window, Qt::Key_M);
        QCOMPARE(said(), QString("Ruler: drag from one end to the other"));
        QCOMPARE(shown.text("hint"), said());
        // Put away, its hint goes with it.
        QTest::keyClick(shown.window, Qt::Key_Escape);
        QCOMPARE(said(), QString());
        QVERIFY(!hint->isVisible());
        QCOMPARE(shown.text("measuring"), QString());

        // The first time the three planes show, how to point in them; not
        // every time.
        QTest::keyClick(shown.window, Qt::Key_V);
        QCOMPARE(said(), QString("Click to move the crosshair, Shift and drag for brightness and contrast"));
        QTRY_VERIFY(hint->isVisible());
        QTest::keyClick(shown.window, Qt::Key_V);
        QMetaObject::invokeMethod(shown.window, "suggest", Q_ARG(QVariant, QString()));
        QCOMPARE(said(), QString());
        QTest::keyClick(shown.window, Qt::Key_V);
        QCOMPARE(shown.backend.layout(), 1);
        QCOMPARE(said(), QString());
        QTest::keyClick(shown.window, Qt::Key_V);

        // With nothing else to say, the corner's plate goes with the hint.
        QQuickItem *plate = shown.find("showingPlate");
        QMetaObject::invokeMethod(shown.window, "suggest", Q_ARG(QVariant, QString("Something to know")));
        QCOMPARE(shown.text("hint"), QString("Something to know"));
        QTRY_VERIFY(plate->isVisible());
        QMetaObject::invokeMethod(shown.window, "suggest", Q_ARG(QVariant, QString()));
        QTRY_VERIFY(!plate->isVisible());

        // Another language takes a hint in the old one away.
        QMetaObject::invokeMethod(shown.window, "suggest", Q_ARG(QVariant, QString("Something to know")));
        QVERIFY(write(shown.dir.path() + "/language", "de\n"));
        QTRY_COMPARE(shown.translator.language(), QString("de"));
        QTRY_COMPARE(said(), QString());
        QVERIFY(write(shown.dir.path() + "/language", "en\n"));
        QTRY_COMPARE(shown.translator.language(), QString("en"));

        // A hint goes by itself after a few seconds, and the tool's name
        // stays for as long as the tool is held.
        QTest::keyClick(shown.window, Qt::Key_G);
        QCOMPARE(said(), QString("Region: drag across the ellipse, Shift for a circle"));
        QVERIFY(hint->isVisible());
        QElapsedTimer timer;
        timer.start();
        QTRY_VERIFY_WITH_TIMEOUT(said().isEmpty(), 9000);
        QVERIFY2(timer.elapsed() > 4000, qPrintable(QString::number(timer.elapsed())));
        QVERIFY(!hint->isVisible());
        QCOMPARE(shown.text("measuring"), QString("Region"));
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void theShortcutsAreAMenu() {
        Shown shown(nifti(true));
        QVERIFY(shown.ready());
        auto *help = shown.window->findChild<QObject *>("help");
        auto *details = shown.window->findChild<QObject *>("details");
        QVERIFY(help && details);
        auto *content = help->property("contentItem").value<QQuickItem *>();
        QQuickItem *search = item(content, "helpSearch");
        QQuickItem *searchHint = item(content, "helpSearchHint");
        QVERIFY(search && searchHint);
        auto open = [&] {
            openHelp(shown.window);
            return QTest::qWaitFor([&] { return help->property("opened").toBool(); }, 2000);
        };
        auto closed = [&] { return QTest::qWaitFor([&] { return !help->property("visible").toBool(); }, 2000); };
        auto type = [&](const QString &text) {
            for (const QChar c : text)
                QTest::keyClick(shown.window, c.toLatin1());
        };
        auto found = [&] { return help->property("found").toList(); };
        // The row Enter would do, as its section and its place in it.
        auto chosen = [&] {
            const QVariantMap hit = found().value(help->property("current").toInt()).toMap();
            return QPair<int, int>(hit.value("section", -1).toInt(), hit.value("row", -1).toInt());
        };
        // A row's item, by what it says it does.
        std::function<QQuickItem *(QQuickItem *, const QString &)> saying = [&](QQuickItem *from, const QString &text) -> QQuickItem * {
            for (auto *child : from->childItems()) {
                if (plain(child->property("text").toString()) == text)
                    return child;
                if (auto *hit = saying(child, text))
                    return hit;
            }
            return nullptr;
        };
        auto shows = [&](const QString &text) {
            QQuickItem *row = saying(content, text);
            return row && row->isVisible();
        };

        // It opens ready to type in, saying so, with every row there.
        QVERIFY(open());
        QVERIFY(search->hasActiveFocus());
        QVERIFY(searchHint->isVisible());
        QCOMPARE(plain(searchHint->property("text").toString()), QString("Search"));
        QVERIFY(found().isEmpty());
        QVERIFY(shows("Scan details") && shows("Quit") && shows("Next plane"));

        // What is typed is looked for, not done: these letters are all
        // shortcuts of the window's.
        const int slice = shown.backend.slice();
        type("details");
        QCOMPARE(search->property("text").toString(), QString("details"));
        QVERIFY(!searchHint->isVisible());
        QVERIFY(help->property("opened").toBool());
        QVERIFY(!details->property("visible").toBool());
        QCOMPARE(shown.backend.layout(), 0);
        QCOMPARE(shown.backend.plane(), 0);
        QCOMPARE(shown.backend.slice(), slice);
        QCOMPARE(shown.window->property("tool").toString(), QString());
        // Only what was found is left.
        QCOMPARE(found().size(), 1);
        QCOMPARE(chosen(), (QPair<int, int>(0, 2)));
        QVERIFY(shows("Scan details"));
        QVERIFY(!shows("Quit") && !shows("Next plane"));
        // Enter does it, with the sheet out of the way.
        QTest::keyClick(shown.window, Qt::Key_Return);
        QVERIFY(closed());
        QTRY_VERIFY(details->property("opened").toBool());
        QTest::keyClick(shown.window, Qt::Key_Escape);
        QTRY_VERIFY(!details->property("visible").toBool());

        // It opens empty again, and looks in the keys and the sections' names
        // too; the arrows and Tab go from one found to the next, and round.
        QVERIFY(open());
        QCOMPARE(search->property("text").toString(), QString());
        QVERIFY(shows("Quit"));
        type("measure");
        QVERIFY(found().size() >= 4);
        QVERIFY(shows("Save the measurements beside the scan"));
        QVERIFY(!shows("Quit"));
        const int count = int(found().size());
        const auto first = chosen();
        QCOMPARE(help->property("current").toInt(), 0);
        QTest::keyClick(shown.window, Qt::Key_Down);
        QCOMPARE(help->property("current").toInt(), 1);
        QVERIFY(chosen() != first);
        QTest::keyClick(shown.window, Qt::Key_Tab);
        QCOMPARE(help->property("current").toInt(), 2);
        QTest::keyClick(shown.window, Qt::Key_Up);
        QTest::keyClick(shown.window, Qt::Key_Up);
        QCOMPARE(chosen(), first);
        QTest::keyClick(shown.window, Qt::Key_Up);
        QCOMPARE(help->property("current").toInt(), count - 1);
        QTest::keyClick(shown.window, Qt::Key_Down);
        QCOMPARE(chosen(), first);
        QCOMPARE(shown.backend.slice(), slice);
        // Typing on starts from the nearest again.
        QTest::keyClick(shown.window, Qt::Key_Down);
        type(" a d");
        QCOMPARE(help->property("current").toInt(), 0);
        QCOMPARE(found().size(), 1);
        // Enter takes the ruler up.
        QTest::keyClick(shown.window, Qt::Key_Return);
        QVERIFY(closed());
        QTRY_COMPARE(shown.window->property("tool").toString(), QString("ruler"));
        QTest::keyClick(shown.window, Qt::Key_Escape);
        QCOMPARE(shown.window->property("tool").toString(), QString());

        // A row's own key finds it first, whatever else has the letter.
        QVERIFY(open());
        type("i");
        QVERIFY(found().size() > 1);
        QCOMPARE(chosen(), (QPair<int, int>(0, 2)));
        QVERIFY(shows("Scan details"));
        QTest::keyClick(shown.window, Qt::Key_Backspace);
        QVERIFY(found().isEmpty());
        QVERIFY(shows("Next plane"));

        // A row that can't be done now is found, quieter, and not done:
        // there is no second scan to close.
        type("close the second");
        QVERIFY(shows("Close the second scan"));
        QVERIFY(found().isEmpty());
        QQuickItem *row = saying(content, "Close the second scan");
        while (row && !row->property("able").isValid())
            row = row->parentItem();
        QVERIFY(row && !row->property("able").toBool());
        QVERIFY(row->opacity() < 0.6);
        QTest::keyClick(shown.window, Qt::Key_Return);
        QTest::qWait(100);
        QVERIFY(help->property("opened").toBool());
        QVERIFY(shown.backend.error().isEmpty());
        // Nothing found, nothing done either.
        for (int i = 0; i < 16; ++i)
            QTest::keyClick(shown.window, Qt::Key_Backspace);
        type("zzz");
        QVERIFY(found().isEmpty());
        QVERIFY(!shows("Quit"));
        QTest::keyClick(shown.window, Qt::Key_Return);
        QTest::qWait(100);
        QVERIFY(help->property("opened").toBool());

        // A ? is typed like any other character; Escape closes the sheet.
        QTest::keyClick(shown.window, Qt::Key_Question);
        QCOMPARE(search->property("text").toString(), QString("zzz?"));
        QVERIFY(help->property("opened").toBool());
        QTest::keyClick(shown.window, Qt::Key_Escape);
        QVERIFY(closed());

        // After a search closed with Escape, it opens again, empty: once
        // it has gone, and in a smaller window too.
        QVERIFY(open());
        type("fit");
        QVERIFY(!found().isEmpty());
        QTest::keyClick(shown.window, Qt::Key_Escape);
        QVERIFY(closed());
        shown.window->resize(720, 600);
        QTRY_COMPARE(shown.window->size(), QSize(720, 600));
        QVERIFY(open());
        QCOMPARE(search->property("text").toString(), QString());
        QVERIFY(search->hasActiveFocus());
        QVERIFY(shows("Quit"));
        // Opening it at once, while the sheet is still going, may be lost
        // with it; the next time opens it, empty, all the same.
        type("fit");
        QTest::keyClick(shown.window, Qt::Key_Escape);
        openHelp(shown.window);
        const bool atOnce = QTest::qWaitFor([&] { return help->property("opened").toBool(); }, 1000);
        if (!atOnce) {
            QVERIFY(closed());
            QVERIFY(open());
        }
        QCOMPARE(search->property("text").toString(), QString());
        QVERIFY(shows("Quit"));
        QTest::keyClick(shown.window, Qt::Key_Escape);
        QVERIFY(closed());
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void searchingForAKeyRunsThatShortcut() {
        Shown shown(nifti(true));
        QVERIFY(shown.ready());
        auto *help = shown.window->findChild<QObject *>("help");
        QVERIFY(help);
        auto search = [&](const QString &keys) {
            openHelp(shown.window);
            QTRY_VERIFY(help->property("opened").toBool());
            for (const QChar key : keys)
                QTest::keyClick(shown.window, key.toLatin1());
        };
        auto run = [&](const QString &keys) {
            search(keys);
            QTest::keyClick(shown.window, Qt::Key_Return);
            QTRY_VERIFY(!help->property("visible").toBool());
        };

        // Each key on a shared row does what it would at the window.
        shown.backend.setSlice(0);
        run("end");
        QCOMPARE(shown.backend.slice(), shown.backend.sliceCount() - 1);
        run("shift+e");
        QVERIFY(shown.picker.offered.fileName().endsWith("-measured.png"));
        run("2");
        QCOMPARE(shown.backend.plane(), 1);

        auto *all = shown.backend.measurements();
        all->add("ruler", 0, 0, {QPointF(0, 0), QPointF(3, 0)});
        all->add("ruler", 0, 0, {QPointF(0, 2), QPointF(3, 2)});
        all->select(-1);
        // Del needs a selection. It must never fall through to Shift+Del.
        search("del");
        QVERIFY(help->property("found").toList().isEmpty());
        QTest::keyClick(shown.window, Qt::Key_Return);
        QVERIFY(help->property("opened").toBool());
        QCOMPARE(all->count(), 2);
        QTest::keyClick(shown.window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());

        all->select(0);
        run("shift+del");
        QCOMPARE(all->count(), 0);
        run("ctrl+z");
        QCOMPARE(all->count(), 2);
        run("ctrl+shift+z");
        QCOMPARE(all->count(), 0);
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void themeReadsTheShellsTextSize() {
        QTemporaryDir dir;
        const QString shell = dir.path() + "/shell.toml";
        // Without the file, or without the entry, the desktop's usual size.
        QCOMPARE(Theme::readTextSize(QString()), 12);
        QCOMPARE(Theme::readTextSize(shell), 12);
        QVERIFY(write(shell, "[bar]\nheight = 26\n"));
        QCOMPARE(Theme::readTextSize(shell), 12);
        // The size under [font], quoted or not, whatever else is there.
        QVERIFY(write(shell, "# The shell\n[bar]\nbase-size = 30\nheight = 26\n\n[ font ]\nfamily = \"JetBrainsMono Nerd Font\"\nbase-size = 14 # points\n\n[osd]\nbase-size = 18\n"));
        QCOMPARE(Theme::readTextSize(shell), 14);
        QVERIFY(write(shell, "[font]\nbase-size = \"16\"\n"));
        QCOMPARE(Theme::readTextSize(shell), 16);
        // Only under [font], and no size is absurd.
        QVERIFY(write(shell, "base-size = 15\n[bar]\nbase-size = 17\n"));
        QCOMPARE(Theme::readTextSize(shell), 12);
        QVERIFY(write(shell, "[font]\nbase-size = 4\n"));
        QCOMPARE(Theme::readTextSize(shell), 9);
        QVERIFY(write(shell, "[font]\nbase-size = 72\n"));
        QCOMPARE(Theme::readTextSize(shell), 20);
        QVERIFY(write(shell, "[font]\nbase-size = large\n"));
        QCOMPARE(Theme::readTextSize(shell), 12);

        // A theme directory of a test's own reads no one's shell.toml.
        Theme plain(dir.path());
        QCOMPARE(plain.textSize(), 12);
        // Given one, the theme has its size, and follows it.
        QVERIFY(write(shell, "[font]\nbase-size = 15\n"));
        Theme theme(dir.path(), nullptr, QString(), QString(), shell);
        QCOMPARE(theme.textSize(), 15);
        QCOMPARE(theme.property("textSize").toInt(), 15);
        QSignalSpy changed(&theme, &Theme::changed);
        QVERIFY(write(shell, "[font]\nbase-size = 10\n"));
        QTRY_COMPARE(theme.textSize(), 10);
        QVERIFY(changed.count() >= 1);
    }

    void windowTextFollowsTheDesktops() {
        QTemporaryDir dir;
        const QString shell = dir.path() + "/shell.toml";
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        const auto remove = qScopeGuard([&] { QCoreApplication::removeTranslator(&translator); });
        QVERIFY(write(dir.path() + "/scan.nii", nifti(true)));
        FakePicker picker;
        Backend backend(&picker);
        backend.openPath(dir.path() + "/scan.nii");
        QTRY_VERIFY(backend.loaded());
        // The pixel size of the window's text with this in shell.toml.
        auto sizeWith = [&](const QByteArray &config, int *nameSize = nullptr) {
            QFile::remove(shell);
            if (!config.isNull() && !write(shell, config))
                return -1;
            Theme theme(dir.path(), nullptr, QString(), QString(), shell);
            QQmlApplicationEngine engine;
            engine.rootContext()->setContextProperty("translator", &translator);
            engine.rootContext()->setContextProperty("theme", &theme);
            engine.rootContext()->setContextProperty("backend", &backend);
            engine.load(QUrl("qrc:/Main.qml"));
            auto *window = engine.rootObjects().isEmpty() ? nullptr : qobject_cast<QQuickWindow *>(engine.rootObjects().first());
            if (!window || !QTest::qWaitForWindowExposed(window))
                return -1;
            if (nameSize)
                *nameSize = item(window->contentItem(), "name")->property("font").value<QFont>().pixelSize();
            return window->property("font").value<QFont>().pixelSize();
        };
        // The desktop's usual 12 is the window's 14, and the rest in step.
        int name = 0, largeName = 0;
        QCOMPARE(sizeWith(QByteArray(), &name), 14);
        QCOMPARE(sizeWith("[font]\nbase-size = 12\n"), 14);
        QCOMPARE(sizeWith("[font]\nbase-size = 9\n"), 11);
        QCOMPARE(sizeWith("[font]\nbase-size = 18\n", &largeName), 21);
        QVERIFY2(largeName > name, qPrintable(QString("%1 %2").arg(name).arg(largeName)));

        // An open window follows a change of it.
        QVERIFY(write(shell, "[font]\nbase-size = 12\n"));
        Theme theme(dir.path(), nullptr, QString(), QString(), shell);
        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window && QTest::qWaitForWindowExposed(window));
        auto size = [&] { return window->property("font").value<QFont>().pixelSize(); };
        QQuickItem *line = item(window->contentItem(), "window");
        QVERIFY(line);
        QCOMPARE(size(), 14);
        const double height = line->height();
        QVERIFY(write(shell, "[font]\nbase-size = 16\n"));
        QTRY_COMPARE(size(), 19);
        QTRY_VERIFY(line->height() > height);
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
    }

    void aZoomedSliceFillsItsPane() {
        SliceItem view;
        view.setSize({400, 400});
        view.setMargin(40);
        QImage image(100, 100, QImage::Format_Grayscale8);
        image.fill(200);
        view.setImage(image);
        QCOMPARE(view.fromImage(0, 0), QPointF(40, 40));
        QCOMPARE(view.fromImage(100, 100), QPointF(360, 360));
        view.zoomBy(2, 200, 200);
        QCOMPARE(view.fromImage(0, 0), QPointF(-120, -120));
        QImage drawn(400, 400, QImage::Format_RGB32);
        drawn.fill(Qt::black);
        QPainter painter(&drawn);
        view.paint(&painter);
        painter.end();
        QVERIFY(drawn.pixelColor(2, 200).red() > 150 && drawn.pixelColor(397, 200).red() > 150);
    }

    void aLabelLeavesOtherLinesInSight() {
        SliceItem view;
        view.setSize({600, 600});
        QImage image(600, 600, QImage::Format_Grayscale8);
        image.fill(0);
        view.setImage(image);
        // Without an index, as the terminal's export hands them over.
        auto ruler = [](QPointF from, QPointF to, bool selected) {
            const QVariantList points{from, to};
            return QVariantMap{{"kind", "ruler"}, {"points", points}, {"handles", points},
                               {"label", QStringList{"40.0 mm"}}, {"brief", "40.0 mm"}, {"selected", selected}};
        };
        // The first ruler's label would go below and right of its end, where
        // the second one runs.
        const QPointF end(300, 200), a(290, 222), b(420, 222);
        view.setProperty("annotations", QVariantList{ruler({150, 200}, end, true), ruler(a, b, false)});
        const QVariantList plates = view.labelPlates();
        QCOMPARE(plates.size(), 2);
        bool covers = false;
        for (const QVariant &value : plates) {
            const QRectF plate = value.toRectF();
            QVERIFY(plate.isValid());
            if (QLineF(plate.center(), end).length() < QLineF(plate.center(), b).length())
                for (int x = int(a.x()); x <= int(b.x()); ++x)
                    covers = covers || plate.contains(QPointF(x, a.y()));
        }
        QVERIFY(!covers);
    }

    void theOpenButtonShowsWithoutShaders() {
        Shown shown(QByteArray("not a scan"));
        QVERIFY(shown.window && QTest::qWaitForWindowExposed(shown.window));
        auto *button = shown.find("openButton");
        QTRY_VERIFY(button && button->isVisible());
        const QRectF at = button->mapRectToScene(QRectF(0, 0, button->width(), button->height()));
        QTRY_COMPARE(shown.window->grabWindow().pixelColor(int(at.left()) + 6, int(at.center().y())), shown.theme.accent());
    }

    void theDesktopOffersOmariForItsFiles() {
        const QString share = QFileInfo(QFINDTESTDATA("../share/omari.xml")).absolutePath();
        QFile xml(share + "/omari.xml"), desktop(share + "/omari.desktop");
        QVERIFY(xml.open(QIODevice::ReadOnly) && desktop.open(QIODevice::ReadOnly));
        QStringList types{"application/dicom"}, globs;
        QXmlStreamReader reader(&xml);
        while (!reader.atEnd()) {
            if (reader.readNext() != QXmlStreamReader::StartElement)
                continue;
            if (reader.name() == QLatin1String("mime-type"))
                types << reader.attributes().value("type").toString();
            if (reader.name() == QLatin1String("glob"))
                globs << reader.attributes().value("pattern").toString();
        }
        QVERIFY2(!reader.hasError(), qPrintable(reader.errorString()));
        QCOMPARE(globs, QStringList({"*.nii", "*.nii.gz"}));
        // Under Hyprland xdg-open asks `file` for the type, not the desktop's
        // database, and that has its own name for a NIfTI file.
        types << "image/x.nifti";
        QStringList offered;
        for (const QByteArray &line : desktop.readAll().split('\n'))
            if (line.startsWith("MimeType="))
                offered = QString::fromUtf8(line.mid(9)).split(';', Qt::SkipEmptyParts);
        QCOMPARE(offered, types);
    }

    void aBrightSpeckIsNotThePatient() {
        // Something bright in a patient too dim to tell from the air beside
        // it: a third of the grid or more is believed, less is not, and the
        // whole grid is shown rather than a part that cuts the patient off.
        auto whole = [](const Volume &v) {
            return v.content[0][0] == 0 && v.content[0][1] == v.nx - 1 && v.content[1][0] == 0 && v.content[1][1] == v.ny - 1
                   && v.content[2][0] == 0 && v.content[2][1] == v.nz - 1;
        };
        QVERIFY(whole(airAround(48, 48, 24, {20, 27}, {12, 35}, {6, 17})));
        QVERIFY(whole(airAround(48, 48, 24, {12, 35}, {12, 35}, {10, 12})));
        QVERIFY(!whole(airAround(48, 48, 24, {16, 31}, {12, 35}, {6, 17})));
    }

    void aZoomedSliceKeepsItsPlaceInAnotherRoom() {
        // The three planes change a pane's size when another is made the
        // large one: what the user zoomed in on stays in the middle.
        SliceItem view;
        view.setSize({600, 600});
        QImage image(100, 100, QImage::Format_Grayscale8);
        image.fill(200);
        view.setImage(image);
        view.zoomBy(4, 300, 300);
        view.panBy(240, -150);
        QVERIFY(!view.fitted());
        const QPointF middle = view.toImage(300, 300);
        QSignalSpy moved(&view, &SliceItem::offsetChanged);
        view.setSize({200, 300});
        QCOMPARE(view.property("zoom").toDouble(), 4.0);
        QVERIFY((view.toImage(100, 150) - middle).manhattanLength() < 0.01);
        QCOMPARE(moved.count(), 1);
        view.setSize({600, 600});
        QVERIFY((view.toImage(300, 300) - middle).manhattanLength() < 0.01);
        // With room around a fitted slice, the same.
        view.setMargin(30);
        const QPointF withRoom = view.toImage(300, 300);
        view.setSize({330, 260});
        QVERIFY((view.toImage(165, 130) - withRoom).manhattanLength() < 0.01);
    }

    void aSliceShowingAnothersViewIsNotFitted() {
        // Side by side, the pane that follows one the user zoomed is given
        // its view. Given the view it has already, it still isn't fitted, or
        // the two would part at the next change of size.
        SliceItem view;
        view.setSize({400, 400});
        QImage image(100, 100, QImage::Format_Grayscale8);
        image.fill(200);
        view.setImage(image);
        view.setContent(QRectF(0.1, 0.2, 0.5, 0.5));
        QVERIFY(view.fitted());
        const double zoom = view.property("zoom").toDouble();
        const QPointF offset = view.property("offset").toPointF();
        view.setView(zoom, offset);
        QVERIFY(!view.fitted());
        QCOMPARE(view.property("zoom").toDouble(), zoom);
        QCOMPARE(view.property("offset").toPointF(), offset);
    }

    void labelsGrowWithTheText() {
        SliceItem view;
        view.setSize({600, 600});
        QImage image(600, 600, QImage::Format_Grayscale8);
        image.fill(0);
        view.setImage(image);
        const QVariantList points{QPointF(150, 200), QPointF(300, 200)};
        view.setProperty("annotations", QVariantList{QVariantMap{{"kind", "ruler"}, {"points", points}, {"handles", points},
                                                                 {"label", QStringList{"40.0 mm"}}, {"brief", "40.0 mm"}}});
        QCOMPARE(view.labelPlates().size(), 1);
        const QRectF plate = view.labelPlates().first().toRectF();
        QVERIFY(plate.isValid());
        view.setProperty("labelScale", 1.5);
        const QRectF larger = view.labelPlates().first().toRectF();
        QVERIFY2(larger.height() > plate.height() * 1.2 && larger.width() > plate.width() * 1.2,
                 qPrintable(QString("%1x%2 after %3x%4").arg(larger.width()).arg(larger.height()).arg(plate.width()).arg(plate.height())));
        view.setProperty("labelScale", 1.0);
        QCOMPARE(view.labelPlates().first().toRectF(), plate);

        // The window gives it the desktop's size.
        Shown shown(nifti(true));
        QVERIFY(shown.ready());
        QQuickItem *pane = shown.find("view");
        QVERIFY(pane);
        QCOMPARE(pane->property("labelScale").toDouble(), shown.theme.textSize() / 12.0);
    }

    void theShortcutsRemoveEveryMeasurement() {
        Shown shown(nifti(true));
        QVERIFY(shown.ready());
        auto *help = shown.window->findChild<QObject *>("help");
        QVERIFY(help);
        auto type = [&](const QString &text) {
            for (const QChar c : text)
                QTest::keyClick(shown.window, c.toLatin1());
        };
        auto open = [&] {
            openHelp(shown.window);
            return QTest::qWaitFor([&] { return help->property("opened").toBool(); }, 2000);
        };
        auto closed = [&] { return QTest::qWaitFor([&] { return !help->property("visible").toBool(); }, 2000); };
        auto *all = shown.backend.measurements();
        all->add("ruler", 0, 0, {QPointF(0, 0), QPointF(3, 0)});
        all->add("ruler", 0, 0, {QPointF(0, 2), QPointF(3, 2)});
        // With one selected, the row removes that one.
        all->select(0);
        QVERIFY(open());
        type("remove");
        QCOMPARE(help->property("found").toList().size(), 1);
        QTest::keyClick(shown.window, Qt::Key_Return);
        QVERIFY(closed());
        QTRY_COMPARE(all->count(), 1);
        // With none selected it removes them all, as Shift+Del does.
        all->add("ruler", 0, 0, {QPointF(0, 2), QPointF(3, 2)});
        all->select(-1);
        QCOMPARE(all->selected(), -1);
        QCOMPARE(all->count(), 2);
        QVERIFY(open());
        type("remove");
        QCOMPARE(help->property("found").toList().size(), 1);
        QTest::keyClick(shown.window, Qt::Key_Return);
        QVERIFY(closed());
        QTRY_COMPARE(all->count(), 0);
        // With none to remove there is nothing to do.
        QVERIFY(open());
        type("remove");
        QVERIFY(help->property("found").toList().isEmpty());
        QTest::keyClick(shown.window, Qt::Key_Escape);
    }

    void backendGivesAVoxelsValuesAcrossTheVolumes() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/series.nii", niftiOf(timeSeries(5))));
        QVERIFY(write(dir.path() + "/scan.nii", nifti(false)));
        Backend backend;
        // Nothing is open yet.
        QVERIFY(backend.valuesAt(0, 0, 0).isEmpty());
        backend.openPath(dir.path() + "/series.nii");
        QTRY_VERIFY(backend.loaded());
        QCOMPARE(backend.volumeCount(), 5);
        // Voxel (1, 2, 1) is the 22nd, in each volume in turn, whichever shows.
        QCOMPARE(backend.valuesAt(1, 2, 1), QVariantList({21.0, 51.0, 81.0, 111.0, 141.0}));
        backend.setVolume(3);
        QCOMPARE(backend.valuesAt(1, 2, 1), QVariantList({21.0, 51.0, 81.0, 111.0, 141.0}));
        QCOMPARE(backend.valuesAt(0, 0, 0), QVariantList({7.0, 7.0, 7.0, 7.0, 7.0}));
        QCOMPARE(backend.valuesAt(3, 2, 1).size(), 5);
        // Outside the scan there is nothing, along any axis.
        QVERIFY(backend.valuesAt(4, 0, 0).isEmpty());
        QVERIFY(backend.valuesAt(0, 3, 0).isEmpty());
        QVERIFY(backend.valuesAt(0, 0, 2).isEmpty());
        QVERIFY(backend.valuesAt(-1, 0, 0).isEmpty());
        QVERIFY(backend.valuesAt(0, -1, 0).isEmpty());
        QVERIFY(backend.valuesAt(0, 0, -1).isEmpty());

        // A single volume gives its one value.
        backend.openPath(dir.path() + "/scan.nii");
        QTRY_COMPARE(backend.volumeCount(), 1);
        QCOMPARE(backend.valuesAt(1, 2, 1), QVariantList({21.0}));

        // The terminal gives the same, with the voxel counted from 1.
        QByteArray out, errors;
        QCOMPARE(runOmari({"stats", dir.path() + "/series.nii", "--voxel", "2,3,2", "--json"}, &out), 0);
        const QJsonObject json = QJsonDocument::fromJson(out).object();
        QCOMPARE(json["voxel"].toArray(), QJsonArray({2, 3, 2}));
        QCOMPARE(json["values"].toArray(), QJsonArray({21.0, 51.0, 81.0, 111.0, 141.0}));
        QCOMPARE(runOmari({"stats", dir.path() + "/series.nii", "--voxel", "1,1,1"}, &out), 0);
        QCOMPARE(out.trimmed(), QByteArray("7 7 7 7 7"));
        QCOMPARE(runOmari({"stats", dir.path() + "/scan.nii", "--voxel", "2,3,2"}, &out), 0);
        QCOMPARE(out.trimmed(), QByteArray("21"));
        for (const char *outside : {"0,1,1", "5,1,1", "1,4,1", "1,1,3", "1,1", "1,1,one"}) {
            QCOMPARE(runOmari({"stats", dir.path() + "/series.nii", "--voxel", outside}, &out, &errors), 1);
            QVERIFY2(errors.contains("--voxel is x,y,z, from 1,1,1 to 4,3,2"), errors.constData());
        }
    }

    void theCurveIsOnlyForATimeSeries() {
        auto typed = [](Shown &shown, QObject *help) {
            openHelp(shown.window);
            if (!QTest::qWaitFor([&] { return help->property("opened").toBool(); }, 2000))
                return -1;
            for (const char c : QByteArray("across"))
                QTest::keyClick(shown.window, c);
            return int(help->property("found").toList().size());
        };
        {
            // One volume has nothing to plot: the key does nothing, and the
            // shortcuts have no such row to do.
            Shown shown(nifti(true));
            QVERIFY(shown.ready());
            QQuickItem *curve = shown.find("curve");
            QVERIFY(curve && !curve->isVisible());
            QTest::keyClick(shown.window, Qt::Key_T);
            QVERIFY(!shown.window->property("curveShown").toBool());
            QVERIFY(!curve->isVisible());
            QCOMPARE(typed(shown, shown.window->findChild<QObject *>("help")), 0);
            QTest::keyClick(shown.window, Qt::Key_Escape);
            QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
        }
        Shown shown(niftiOf(timeSeries(5)));
        QVERIFY(shown.ready());
        QQuickItem *curve = shown.find("curve");
        auto *help = shown.window->findChild<QObject *>("help");
        QVERIFY(curve && help && !curve->isVisible());
        // T shows it, and says once what it is; T again puts it away.
        QTest::keyClick(shown.window, Qt::Key_T);
        QVERIFY(curve->isVisible());
        QCOMPARE(shown.text("hint"), QString("The curve follows the pointer · Click it to go to a volume"));
        QTest::keyClick(shown.window, Qt::Key_T);
        QVERIFY(!curve->isVisible());
        QCOMPARE(shown.text("hint"), QString());
        // The shortcuts' row does the same.
        QCOMPARE(typed(shown, help), 1);
        QTest::keyClick(shown.window, Qt::Key_Return);
        QTRY_VERIFY(curve->isVisible());
        QTRY_VERIFY(!help->property("visible").toBool());

        // It stays clear of the other plates and of the letters at the sides,
        // inside the pane.
        QQuickItem *stage = shown.find("stage");
        const QRectF at = curve->mapRectToItem(stage, QRectF(0, 0, curve->width(), curve->height()));
        QVERIFY(QRectF(0, 0, stage->width(), stage->height()).contains(at));
        QTest::mouseMove(shown.window, shown.find("view")->mapToScene(QPointF(200, 200)).toPoint());
        QTRY_VERIFY(shown.find("probe")->isVisible());
        for (const char *name : {"aboutPlate", "showingPlate", "probePlate", "edgeLeft", "edgeRight", "edgeTop", "edgeBottom"}) {
            QQuickItem *other = shown.find(name);
            QVERIFY2(other, name);
            if (other->isVisible())
                QVERIFY2(!at.intersects(other->mapRectToItem(stage, QRectF(0, 0, other->width(), other->height()))), name);
        }

        // It is of the first scan. While the second shows alone in the
        // pane it would be over a picture of something else, and is put
        // away; it is back with the first scan.
        QVERIFY(curve->isVisible());
        QVERIFY(write(shown.dir.path() + "/second.nii", niftiOf(timeSeries(1))));
        shown.backend.openSecondPath(shown.dir.path() + "/second.nii");
        QTRY_VERIFY(shown.backend.secondLoaded());
        QVERIFY(curve->isVisible());
        shown.backend.setCompareMode(Backend::SecondAlone);
        QTRY_VERIFY(!curve->isVisible());
        shown.backend.setCompareMode(Backend::Overlay);
        QTRY_VERIFY(curve->isVisible());
        shown.backend.setCompareMode(Backend::SecondAlone);
        shown.backend.closeSecond();
        QTRY_VERIFY(curve->isVisible());

        // A scan of one volume opened next has none, and the key is back with
        // the next time series.
        QVERIFY(write(shown.dir.path() + "/one.nii", nifti(true)));
        shown.backend.openPath(shown.dir.path() + "/one.nii");
        QTRY_COMPARE(shown.backend.volumeCount(), 1);
        QVERIFY(!curve->isVisible());
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void theProbeFollowsThePictureUnderAStationaryPointer() {
        Shown shown(niftiOf(timeSeries(5)));
        QVERIFY(shown.ready());
        auto *view = qobject_cast<SliceItem *>(shown.find("view"));
        QVERIFY(view);
        const QPoint here = view->mapToScene(view->fromImage(3.5, 0.5)).toPoint();
        QTest::mouseMove(shown.window, here);
        QTRY_COMPARE(shown.text("probe"), QString("Voxel 4, 1, 2 · Value 15"));
        QTest::keyClick(shown.window, Qt::Key_Down);
        QTRY_COMPARE(shown.text("probe"), QString("Voxel 4, 1, 1 · Value 3"));
        QTest::keyClick(shown.window, Qt::Key_BracketRight);
        QTRY_COMPARE(shown.text("probe"), QString("Voxel 4, 1, 1 · Value 33"));

        // The picture can also change its shape and scale under the pointer.
        QTest::keyClick(shown.window, Qt::Key_2);
        QTRY_COMPARE(shown.text("probe"), QString("Voxel 4, 2, 2 · Value 49"));
        for (int i = 0; i < 3; ++i)
            QTest::keyClick(shown.window, Qt::Key_Plus);
        QTRY_COMPARE(shown.text("probe"), QString("Voxel 3, 2, 2 · Value 48"));

        // Once the pointer leaves, other changes must not revive the readout.
        QTest::mouseMove(shown.window, QPoint(10, shown.window->height() - 5));
        QTRY_VERIFY(shown.text("probe").isEmpty());
        QTest::keyClick(shown.window, Qt::Key_Up);
        QTest::keyClick(shown.window, Qt::Key_0);
        QCoreApplication::processEvents();
        QVERIFY(shown.text("probe").isEmpty());
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void theCurveFollowsThePointerOrTheSharedPoint() {
        Shown shown(niftiOf(timeSeries(5)));
        QVERIFY(shown.ready());
        Backend &backend = shown.backend;
        QQuickItem *curve = shown.find("curve");
        QQuickItem *view = shown.find("view");
        QVERIFY(curve && view);
        QTest::keyClick(shown.window, Qt::Key_T);
        QVERIFY(curve->isVisible());
        // What the curve says it is of, and the lowest and highest it gives.
        auto said = [&] { return QStringList{shown.text("curveVoxel"), shown.text("curveLowest"), shown.text("curveHighest")}; };
        // The same for a voxel, whose values run from its index to 120 more.
        auto of = [](int x, int y, int z) {
            const int index = x + 4 * y + 12 * z;
            return QStringList{QString("Voxel %1, %2, %3").arg(x + 1).arg(y + 1).arg(z + 1), QString::number(index), QString::number(index + 120)};
        };
        auto away = [&] { QTest::mouseMove(shown.window, QPoint(shown.window->width() / 2, shown.window->height() - 4)); };
        auto place = [&](QQuickItem *in, double column, double row) {
            QPointF at;
            QMetaObject::invokeMethod(in, "fromImage", Q_RETURN_ARG(QPointF, at), Q_ARG(double, column), Q_ARG(double, row));
            return in->mapToScene(at).toPoint();
        };

        // With the pointer off the slice it is of the point the planes are
        // cut through, wherever that goes.
        away();
        QCOMPARE(QList<int>({backend.pointX(), backend.pointY(), backend.pointZ()}), QList<int>({2, 1, 1}));
        QTRY_COMPARE(said(), of(2, 1, 1));
        backend.setSlice(0);
        QTRY_COMPARE(said(), of(2, 1, 0));

        // Over the slice it is of the voxel the readout names.
        QTest::mouseMove(shown.window, place(view, 3.5, 0.5));
        const QVariantMap under = backend.probe(0, 3.5, 0.5);
        QVERIFY(under["x"].toInt() != 2 || under["y"].toInt() != 1);
        QTRY_COMPARE(said(), of(under["x"].toInt(), under["y"].toInt(), 0));
        QVERIFY(shown.text("probe").startsWith(said()[0] + " · "));
        // Reaching for the curve keeps it, and leaving both lets it go.
        QTest::mouseMove(shown.window, curve->mapToScene(QPointF(curve->width() / 2, curve->height() / 2)).toPoint());
        QTest::qWait(50);
        QCOMPARE(shown.text("probe"), QString());
        QCOMPARE(said(), of(under["x"].toInt(), under["y"].toInt(), 0));
        away();
        QTRY_COMPARE(said(), of(2, 1, 0));

        // With the three planes a click moves the point, and the curve with it.
        QTest::keyClick(shown.window, Qt::Key_V);
        QQuickItem *large = shown.find("pane0.view");
        QVERIFY(large && large->isVisible());
        QVERIFY(curve->isVisible());
        QTest::mouseMove(shown.window, place(large, 0.5, 2.5));
        QTest::mouseClick(shown.window, Qt::LeftButton, {}, place(large, 0.5, 2.5));
        const QList<int> point({backend.pointX(), backend.pointY(), backend.pointZ()});
        QVERIFY(point != QList<int>({2, 1, 0}));
        away();
        QTRY_COMPARE(said(), of(point[0], point[1], point[2]));
        // In the foot of the large pane.
        QQuickItem *pane = shown.find("pane0");
        const QRectF in = pane->mapRectToScene(QRectF(0, 0, pane->width(), pane->height()));
        QVERIFY(in.contains(curve->mapRectToScene(QRectF(0, 0, curve->width(), curve->height()))));
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void aClickOnTheCurveGoesToItsVolume() {
        Shown shown(niftiOf(timeSeries(5)));
        QVERIFY(shown.ready());
        Backend &backend = shown.backend;
        QTest::keyClick(shown.window, Qt::Key_T);
        QQuickItem *curve = shown.find("curve");
        QQuickItem *plot = shown.find("curvePlot");
        QVERIFY(curve && plot && plot->isVisible());
        // Where a volume is along the line.
        const double inset = curve->property("inset").toDouble();
        auto at = [&](double volume) {
            return plot->mapToScene(QPointF(inset + (plot->width() - 2 * inset) * volume / 4, plot->height() / 2)).toPoint();
        };
        const int slice = backend.slice();
        const double width = backend.windowWidth();
        QTest::mouseClick(shown.window, Qt::LeftButton, {}, at(3));
        QCOMPARE(backend.volume(), 3);
        // The nearest volume, and the first or last beyond the line's ends.
        QTest::mouseClick(shown.window, Qt::LeftButton, {}, at(1.4));
        QCOMPARE(backend.volume(), 1);
        QTest::mouseClick(shown.window, Qt::LeftButton, {}, curve->mapToScene(QPointF(curve->width() - 1, 2)).toPoint());
        QCOMPARE(backend.volume(), 4);
        QTest::mouseClick(shown.window, Qt::LeftButton, {}, curve->mapToScene(QPointF(1, 2)).toPoint());
        QCOMPARE(backend.volume(), 0);
        // A drag along it walks the volumes.
        QTest::mousePress(shown.window, Qt::LeftButton, {}, at(0));
        QTest::mouseMove(shown.window, at(2));
        QCOMPARE(backend.volume(), 2);
        QTest::mouseRelease(shown.window, Qt::LeftButton, {}, at(2));
        // None of it reached the slice under the curve.
        QCOMPARE(backend.slice(), slice);
        QCOMPARE(backend.windowWidth(), width);
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void aVoxelThatNeverChangesDrawsALevelLine() {
        Shown shown(niftiOf(timeSeries(5)));
        QVERIFY(shown.ready());
        Backend &backend = shown.backend;
        QTest::keyClick(shown.window, Qt::Key_T);
        QTest::mouseMove(shown.window, QPoint(shown.window->width() / 2, shown.window->height() - 4));
        QQuickItem *curve = shown.find("curve");
        QQuickItem *plot = shown.find("curvePlot");
        QVERIFY(curve && plot);
        // How far down the plot the line is, most of the way along it: where
        // the accent shows, between 0 at the top and 1 at the foot.
        auto level = [&] {
            const QImage picture = shown.window->grabWindow();
            const QPoint top = plot->mapToScene(QPointF(plot->width() * 0.8, 0)).toPoint();
            double sum = 0;
            int count = 0;
            for (int y = 0; y < int(plot->height()); ++y) {
                const QColor c = picture.pixelColor(top.x(), top.y() + y);
                if (c.saturation() > 100 && c.value() > 100) {
                    sum += y + 0.5;
                    ++count;
                }
            }
            return count > 0 ? sum / count / plot->height() : -1.0;
        };
        // A voxel that rises steadily is near the top by then.
        QTRY_COMPARE(shown.text("curveVoxel"), QString("Voxel 3, 2, 2"));
        QTRY_VERIFY(level() > 0 && level() < 0.4);

        // The first voxel holds 7 in every volume: its lowest and highest
        // are the same, and its line runs level, halfway up.
        backend.pointAt(0, 0.5, 0.5);
        backend.setSlice(0);
        QCOMPARE(QList<int>({backend.pointX(), backend.pointY(), backend.pointZ()}), QList<int>({0, 0, 0}));
        QTRY_COMPARE(shown.text("curveVoxel"), QString("Voxel 1, 1, 1"));
        QCOMPARE(shown.text("curveLowest"), QString("7"));
        QCOMPARE(shown.text("curveHighest"), QString("7"));
        QTRY_VERIFY(std::abs(level() - 0.5) < 0.05);
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void searchingOnFromFarDownTheListIsQuiet() {
        // The rows ask which of the found is chosen while the list of them
        // shrinks under the place the arrows had reached.
        QTest::failOnWarning(QRegularExpression("TypeError"));
        Shown shown(nifti(true));
        QVERIFY(shown.ready());
        auto *help = shown.window->findChild<QObject *>("help");
        QVERIFY(help);
        openHelp(shown.window);
        QTRY_VERIFY(help->property("opened").toBool());
        QTest::keyClick(shown.window, 's');
        const int found = int(help->property("found").toList().size());
        QVERIFY(found > 6);
        for (int i = 0; i < found - 1; ++i)
            QTest::keyClick(shown.window, Qt::Key_Down);
        QCOMPARE(help->property("current").toInt(), found - 1);
        for (const char c : {'a', 'v', 'e'})
            QTest::keyClick(shown.window, c);
        QVERIFY(help->property("found").toList().size() < found);
        QCOMPARE(help->property("current").toInt(), 0);
        QTest::keyClick(shown.window, Qt::Key_Escape);
    }

    void aClickGrowsTheVolumeOfWhatIsThere() {
        // A ball 10 mm round in the middle of 48 mm of tissue.
        const Volume v = ballsIn(48, 48, 48, {1, 1, 1}, 100, {{24, 24, 24, 10, 200}});
        const auto found = scan::flood(v, 24, 24, 24, 0);
        QVERIFY2(found->failure.isEmpty(), qPrintable(found->failure));
        QVERIFY(found->automatic > 0);
        const auto grown = scan::grownAt(v, *found, found->automatic);
        // Its volume, to within a twentieth.
        const double pi = std::acos(-1.0);
        QVERIFY2(std::abs(grown->volume / (4.0 / 3 * pi * 1000) - 1) < 0.05, qPrintable(QString::number(grown->volume)));
        QVERIFY(grown->millimeters);
        QCOMPARE(grown->volume, double(grown->count));
        QVERIFY(grown->holds(24, 24, 24) && grown->holds(24, 24, 32) && grown->holds(17, 24, 24));
        QVERIFY(!grown->holds(24, 24, 36) && !grown->holds(2, 2, 2) && !grown->holds(-1, 24, 24));
        QCOMPARE(grown->seed[0], 24);
        QCOMPARE(grown->tolerance, found->automatic);
        // The box it is kept in is the ball's and no more.
        for (int axis = 0; axis < 3; ++axis) {
            QVERIFY2(grown->from[axis] >= 12 && grown->from[axis] <= 15, qPrintable(QString::number(grown->from[axis])));
            QVERIFY2(grown->size[axis] >= 19 && grown->size[axis] <= 23, qPrintable(QString::number(grown->size[axis])));
        }
        // What it holds is the ball's values, not its surroundings'.
        const scan::RegionStats stats = scan::grownStats(v, *grown, 0);
        QCOMPARE(stats.count, int(grown->count));
        QVERIFY2(std::abs(stats.mean - 200) < 5, qPrintable(QString::number(stats.mean)));
        QVERIFY(stats.min > 120 && stats.max <= 202);

        // A click anywhere in it finds the same thing.
        for (const auto &seed : QList<std::array<int, 3>>{{20, 27, 22}, {29, 24, 24}, {24, 18, 28}}) {
            const auto other = scan::grow(v, seed[0], seed[1], seed[2], 0, scan::flood(v, seed[0], seed[1], seed[2], 0)->automatic);
            QCOMPARE(other->count, grown->count);
        }
        // By hand: the same one pass gives less for a smaller tolerance and
        // no less for a larger; but never the whole scan, however much is
        // asked for.
        QVERIFY(scan::grownAt(v, *found, 0)->count < grown->count);
        QVERIFY(scan::grownAt(v, *found, found->automatic / 2)->count <= grown->count);
        const auto full = scan::grow(v, 24, 24, 24, 0, 1000);
        const qsizetype most = full->count;
        QVERIFY2(most >= grown->count && most < qsizetype(48) * 48 * 48 / 2, qPrintable(QString::number(most)));
        // And it says that it stopped short of what was asked, at the
        // tolerance it is the whole region of; which the region of a
        // tolerance that was reached never says.
        QVERIFY(full->capped && full->tolerance < 1000 && full->tolerance > found->automatic);
        QVERIFY(!grown->capped && !scan::grow(v, 24, 24, 24, 0, found->automatic)->capped);
        QVERIFY(!found->capped || found->limit < 1000);
        const auto again = scan::grow(v, 24, 24, 24, 0, full->tolerance);
        QVERIFY(!again->capped);
        QCOMPARE(again->count, full->count);
        QCOMPARE(scan::floodLimit(v), qsizetype(48) * 48 * 48 / 3);
        QVERIFY(scan::grow(v, 24, 24, 24, 0, found->automatic)->count == grown->count);
    }

    void aGrownVolumeIsTheSameInAQuietScanAndANoisyOne() {
        // The same ball, a hundred above its surroundings, in scans from one
        // without noise to one whose noise is a third of that: its volume
        // is what it is in each, and not smaller where the scan is clean or
        // larger where it is rough.
        const double pi = std::acos(-1.0);
        QStringList table;
        double worst = 0;
        for (const double radius : {4.0, 6.0, 10.0}) {
            const double real = 4.0 / 3 * pi * radius * radius * radius;
            QStringList row;
            for (const double noise : {0.0, 5.0, 10.0, 15.0, 20.0, 25.0, 30.0}) {
                const Volume v = noisyBall(int(2 * radius) + 24, radius, 300, 200, noise);
                const int at = v.nx / 2;
                const auto found = scan::flood(v, at, at, at, 0);
                if (!found->failure.isEmpty()) {
                    row << found->failure;
                    worst = 1;
                    continue;
                }
                const double share = scan::grownAt(v, *found, found->automatic)->volume / real;
                row << QString::number(qRound(100 * share));
                worst = std::max(worst, std::abs(share - 1));
            }
            table << QString("radius %1: %2").arg(radius).arg(row.join(' '));
        }
        QVERIFY2(worst <= 0.08, qPrintable(table.join("; ")));
    }

    void aGrownVolumeStopsAtWhatTouchesIt() {
        // The ball touches a larger and brighter one, which is nearer its
        // value than the tissue round them both.
        const Volume v = ballsIn(64, 48, 48, {1, 1, 1}, 100, {{40, 24, 24, 13, 260}, {20, 24, 24, 9, 200}});
        const auto found = scan::flood(v, 20, 24, 24, 0);
        QVERIFY2(found->failure.isEmpty(), qPrintable(found->failure));
        const auto grown = scan::grownAt(v, *found, found->automatic);
        const double pi = std::acos(-1.0);
        QVERIFY2(grown->volume > 4.0 / 3 * pi * 8 * 8 * 8 && grown->volume < 4.0 / 3 * pi * 10 * 10 * 10,
                 qPrintable(QString::number(grown->volume)));
        QVERIFY(!grown->holds(40, 24, 24) && !grown->holds(32, 24, 24) && !grown->holds(20, 24, 36));
        // The other is found as well from a click in it, and is as much its
        // own: what the first takes of it is not counted twice.
        const auto other = scan::grow(v, 44, 24, 24, 0, scan::flood(v, 44, 24, 24, 0)->automatic);
        QVERIFY2(other->volume > 4.0 / 3 * pi * 12 * 12 * 12 - grown->volume && other->volume < 4.0 / 3 * pi * 14 * 14 * 14,
                 qPrintable(QString::number(other->volume)));
        QVERIFY(other->holds(40, 24, 24) && !other->holds(20, 24, 24));
    }

    void aClickOnNothingGrowsNothing() {
        // Tissue that runs on to the edges, air, and a voxel off the scan.
        const Volume v = ballsIn(48, 48, 48, {1, 1, 1}, 100, {{24, 24, 24, 10, 200}});
        const auto tissue = scan::flood(v, 4, 4, 4, 0);
        QCOMPARE(tissue->failure, QString("unbounded"));
        QVERIFY(tissue->automatic < 0);
        QVERIFY(!tissue->order.isEmpty());
        Volume air = airAround(40, 40, 40, {20, 31}, {20, 31}, {20, 31});
        const auto airy = scan::flood(air, 5, 5, 5, 0);
        QCOMPARE(airy->failure, QString("unbounded"));
        // The air is one value throughout, and the flood was stopped in the
        // middle of it: the voxels it took are the ones it came to first,
        // and no region is made of them, at no tolerance.
        QVERIFY(airy->capped && airy->limit < 0);
        for (const double tolerance : {0.0, 3.0, 1000.0}) {
            const auto part = scan::grownAt(air, *airy, tolerance);
            QVERIFY(part->capped && part->count == 0 && part->mask.isEmpty() && part->volume == 0);
            const auto asked = scan::grow(air, 5, 5, 5, 0, tolerance);
            QVERIFY(asked->capped && asked->count == 0);
        }
        for (const auto &off : QList<std::array<int, 3>>{{-1, 4, 4}, {4, 48, 4}, {4, 4, 99}})
            QCOMPARE(scan::flood(v, off[0], off[1], off[2], 0)->failure, QString("outside"));
        QCOMPARE(scan::flood(v, 4, 4, 4, 3)->failure, QString("outside"));
        // A voxel that holds no number is no place to start.
        Volume holed = v;
        holed.voxels[(qsizetype(24) * 48 + 24) * 48 + 24] = std::numeric_limits<float>::quiet_NaN();
        QCOMPARE(scan::flood(holed, 24, 24, 24, 0)->failure, QString("outside"));
        // Something drawn, every voxel of it alike, is still something.
        const auto block = scan::flood(air, 25, 25, 25, 0);
        QVERIFY2(block->failure.isEmpty(), qPrintable(block->failure));
        QCOMPARE(scan::grownAt(air, *block, block->automatic)->count, qsizetype(12 * 12 * 12));
    }

    void aGrownVolumeIsMeasuredInTheVoxelsOwnSize() {
        // Slices 3 mm apart: the ball is as round in millimeters, and a
        // third as many voxels deep.
        const Volume v = ballsIn(48, 48, 16, {1, 1, 3}, 100, {{24, 24, 24, 10, 200}});
        const auto found = scan::flood(v, 24, 24, 8, 0);
        QVERIFY2(found->failure.isEmpty(), qPrintable(found->failure));
        const auto grown = scan::grownAt(v, *found, found->automatic);
        QCOMPARE(grown->volume, 3.0 * grown->count);
        const double pi = std::acos(-1.0);
        QVERIFY2(std::abs(grown->volume - 4.0 / 3 * pi * 1000) < 0.3 * 4.0 / 3 * pi * 1000, qPrintable(QString::number(grown->volume)));
        QVERIFY(grown->size[2] >= 5 && grown->size[2] <= 9);

        // A file that doesn't say how far apart its slices are has no cubic
        // millimeters to give: the volume is so many voxels.
        Volume unsized = v;
        unsized.sized[2] = false;
        const auto counted = scan::grow(unsized, 24, 24, 8, 0, found->automatic);
        QVERIFY(!counted->millimeters);
        QCOMPARE(counted->volume, double(counted->count));
        QCOMPARE(counted->count, grown->count);
    }

    void aGrownVolumeCrossesEveryPlane() {
        const Volume v = ballsIn(40, 48, 32, {1, 1, 1}, 100, {{14, 30, 20, 7, 200}});
        const auto grown = scan::grow(v, 14, 30, 20, 0, scan::flood(v, 14, 30, 20, 0)->automatic);
        QVERIFY(grown->count > 1000);
        // Each slice's part is the voxels of it the volume holds, laid out
        // as the slice is: z runs up a coronal or a sagittal one.
        auto held = [&](int plane, int slice) {
            const scan::Section part = scan::section(*grown, plane, slice);
            int count = 0;
            for (int row = 0; row < part.height; ++row)
                for (int column = 0; column < part.width; ++column) {
                    if (!part.mask[row * part.width + column])
                        continue;
                    ++count;
                    const int x = plane == 2 ? slice : part.left + column;
                    const int y = plane == 0 ? part.top + row : plane == 1 ? slice : part.left + column;
                    const int z = plane == 0 ? slice : v.nz - 1 - (part.top + row);
                    if (!grown->holds(x, y, z))
                        return -1;
                }
            return count;
        };
        qsizetype total[3] = {0, 0, 0};
        const int counts[3] = {v.nz, v.ny, v.nx};
        for (int plane = 0; plane < 3; ++plane)
            for (int slice = 0; slice < counts[plane]; ++slice) {
                const int count = held(plane, slice);
                QVERIFY(count >= 0);
                total[plane] += count;
            }
        for (int plane = 0; plane < 3; ++plane)
            QCOMPARE(total[plane], grown->count);
        // The slice through the click is marked, and no other.
        QVERIFY(scan::section(*grown, 0, 20).seeded && scan::section(*grown, 1, 30).seeded && scan::section(*grown, 2, 14).seeded);
        QVERIFY(!scan::section(*grown, 0, 21).seeded && scan::section(*grown, 0, 21).width > 0);
        // Slices it doesn't reach have no part of it.
        QCOMPARE(scan::section(*grown, 0, 2).width, 0);
        QCOMPARE(scan::section(*grown, 2, 30).width, 0);
        QCOMPARE(scan::section(*grown, 1, -1).width, 0);
        QCOMPARE(scan::section(*grown, 3, 20).width, 0);
        // The sagittal slice through the middle is as wide as the ball is
        // deep front to back, about where it is, and upside down in z.
        const scan::Section side = scan::section(*grown, 2, 14);
        QVERIFY2(std::abs(side.left - 23) <= 1 && std::abs(side.width - 15) <= 2, qPrintable(QString("%1 %2").arg(side.left).arg(side.width)));
        QVERIFY2(std::abs(side.top - (31 - 27)) <= 1, qPrintable(QString::number(side.top)));
    }

    void aGrownVolumeIsAMeasurementLikeAnyOther() {
        QTemporaryDir dir;
        const QString path = dir.path() + "/ball.nii";
        const Volume ball = ballsIn(40, 48, 32, {1, 1, 1}, 100, {{14, 30, 20, 7, 200}});
        QVERIFY(write(path, niftiOf(ball)));
        Backend backend;
        backend.openPath(path);
        QTRY_VERIFY(backend.loaded());
        Measurements &m = *backend.measurements();
        QSignalSpy grownChanged(&m, &Measurements::grownChanged);
        QSignalSpy failed(&m, &Measurements::growFailed);
        QVERIFY(!grownMask(m));
        // A volume isn't drawn: there are no points to give one by.
        QCOMPARE(m.add("volume", 0, 20, {QPointF(14, 30)}), -1);
        QCOMPARE(m.count(), 0);

        // A press and a release on the axial slice through the ball. The
        // window stays free while it is worked out.
        auto click = [&](int plane, int slice, QPointF at) {
            m.grow(plane, slice, at);
            m.growEnd();
            return QTest::qWaitFor([&] { return !m.growing(); }, 20000);
        };
        m.grow(0, 20, QPointF(14.5, 30.5));
        QVERIFY(m.growing());
        m.growEnd();
        QVERIFY(m.growing());
        QTRY_VERIFY(!m.growing());
        QCOMPARE(m.count(), 1);
        QCOMPARE(m.selected(), 0);
        QVERIFY(m.unsaved());
        QCOMPARE(failed.size(), 0);
        const QVariantMap volume = m.current();
        QCOMPARE(volume["kind"].toString(), QString("volume"));
        QCOMPARE(volume["plane"].toInt(), 0);
        QCOMPARE(volume["slice"].toInt(), 20);
        QCOMPARE(volume["seed"].toList(), QVariantList({14, 30, 20}));
        QVERIFY(volume["millimeters"].toBool());
        const double pi = std::acos(-1.0);
        const double size = volume["size"].toDouble();
        QVERIFY2(size > 4.0 / 3 * pi * 6 * 6 * 6 && size < 4.0 / 3 * pi * 8 * 8 * 8, qPrintable(QString::number(size)));
        QCOMPARE(volume["count"].toDouble(), size);
        QVERIFY2(std::abs(volume["mean"].toDouble() - 200) < 6, qPrintable(volume["mean"].toString()));
        QVERIFY(volume["tolerance"].toDouble() > 0);
        QVERIFY(volume["handles"].toList().isEmpty());
        // The slices it crosses in each plane: z, then y, then x.
        const QVariantList spans = volume["spans"].toList();
        QCOMPARE(spans.size(), 3);
        const int middles[3] = {20, 30, 14};
        for (int plane = 0; plane < 3; ++plane) {
            const QVariantList span = spans[plane].toList();
            QVERIFY2(std::abs(span[0].toInt() - (middles[plane] - 7)) <= 1 && std::abs(span[1].toInt() - (middles[plane] + 7)) <= 1,
                     qPrintable(QString("%1 %2").arg(span[0].toInt()).arg(span[1].toInt())));
        }
        // The other planes were brought to the click, so that all three cut
        // through it.
        QCOMPARE(backend.planeView(0)->slice(), 20);
        QCOMPARE(backend.planeView(1)->slice(), 30);
        QCOMPARE(backend.planeView(2)->slice(), 14);

        // It is on every slice it crosses, in every plane, with the part of
        // that slice to draw, and on no other.
        for (const auto &[plane, slice] : QList<QPair<int, int>>{{0, 20}, {0, 15}, {0, 25}, {1, 30}, {1, 26}, {2, 14}, {2, 19}}) {
            const QVariantList on = m.on(plane, slice);
            QCOMPARE(on.size(), 1);
            const QVariantMap part = on[0].toMap();
            QCOMPARE(part["kind"].toString(), QString("volume"));
            QCOMPARE(part["index"].toInt(), 0);
            QCOMPARE(part["points"].toList().size(), 2);
            QVERIFY(!part["outline"].value<QImage>().isNull());
            QCOMPARE(part.contains("from"), slice == middles[plane]);
            // The voxel it grew from is the measurement's own, on any slice.
            QCOMPARE(part["seed"].toList(), QVariantList({14, 30, 20}));
            QCOMPARE(m.cut(0, plane, slice)["points"], part["points"]);
        }
        QVERIFY(m.on(0, 5).isEmpty() && m.on(1, 10).isEmpty() && m.on(2, 30).isEmpty());
        QVERIFY(m.cut(0, 0, 5).isEmpty() && m.cut(1, 0, 20).isEmpty() && m.cut(0, 3, 20).isEmpty());
        // The part of the axial slice through the middle is the ball's
        // circle there: 15 voxels across, its corner at the ball's.
        const QVariantMap through = m.cut(0, 0, 20);
        const QRectF box(through["points"].toList()[0].toPointF(), through["points"].toList()[1].toPointF());
        QVERIFY2(std::abs(box.left() - 7) <= 1 && std::abs(box.top() - 23) <= 1 && std::abs(box.width() - 15) <= 2
                     && std::abs(box.height() - 15) <= 2,
                 qPrintable(QString("%1 %2 %3 %4").arg(box.left()).arg(box.top()).arg(box.width()).arg(box.height())));
        QCOMPARE(through["from"].toPointF(), QPointF(14.5, 30.5));
        const QImage outline = through["outline"].value<QImage>();
        QCOMPARE(outline.size(), box.size().toSize());
        QVERIFY(qGray(outline.pixel(outline.width() / 2, outline.height() / 2)) > 0 && qGray(outline.pixel(0, 0)) == 0);

        // The mask of everything grown: the first scan's grid, a byte a
        // voxel, x fastest.
        QCOMPARE(grownChanged.size(), 1);
        const auto mask = grownMask(m);
        QVERIFY(mask);
        QCOMPARE(mask->size(), qsizetype(40) * 48 * 32);
        QCOMPARE(qsizetype(std::count_if(mask->begin(), mask->end(), [](quint8 byte) { return byte != 0; })), qsizetype(size));
        QVERIFY(mask->at((qsizetype(20) * 48 + 30) * 40 + 14) && mask->at((qsizetype(25) * 48 + 30) * 40 + 14));
        QVERIFY(!mask->at((qsizetype(20) * 48 + 30) * 40 + 30) && !mask->at(0));
        // The regions are the same ones until the volumes change.
        const auto regions = m.grownRegions();
        QCOMPARE(regions.size(), 1);
        m.add("ruler", 0, 20, {QPointF(1, 1), QPointF(5, 5)});
        m.select(0);
        QCOMPARE(grownChanged.size(), 1);
        QCOMPARE(m.grownRegions(), regions);

        // The table has its row, and a column for its size.
        QStringList rows = m.table().split('\n');
        QVERIFY2(rows[0].endsWith("\tVoxels\tGrown volume (mm³)"), qPrintable(rows[0]));
        QStringList cells = rows[1].split('\t');
        QCOMPARE(cells.mid(0, 4), QStringList({"volume", "axial", "21", "1"}));
        QCOMPARE(cells[4], QString());
        QCOMPARE(cells[6], QString::number(volume["mean"].toDouble(), 'g', 10));
        QCOMPARE(cells[11].toDouble(), size);
        QCOMPARE(cells.last(), QString::number(size, 'f', 2));
        QVERIFY2(rows[2].startsWith("ruler\t") && rows[2].endsWith("\t"), qPrintable(rows[2]));

        // A volume has no points to move.
        m.movePoint(0, 0, QPointF(3, 3));
        QCOMPARE(m.current()["size"].toDouble(), size);

        // Removed, undone and redone, the mask follows.
        m.remove(0);
        QCOMPARE(m.count(), 1);
        QCOMPARE(grownChanged.size(), 2);
        QVERIFY(!grownMask(m));
        QVERIFY(!m.table().contains("Grown volume"));
        m.undo();
        QCOMPARE(m.count(), 2);
        QCOMPARE(m.items()[0].toMap()["kind"].toString(), QString("volume"));
        QCOMPARE(m.items()[0].toMap()["size"].toDouble(), size);
        QCOMPARE(grownChanged.size(), 3);
        QVERIFY(grownMask(m) && grownMask(m)->at((qsizetype(20) * 48 + 30) * 40 + 14));
        m.redo();
        QCOMPARE(m.count(), 1);
        QVERIFY(!grownMask(m));
        m.undo();
        // Undoing past its making takes it away, and redoing brings it back
        // as it was.
        m.undo();
        m.undo();
        QCOMPARE(m.count(), 0);
        QVERIFY(!m.unsaved());
        QVERIFY(!grownMask(m));
        m.redo();
        QCOMPARE(m.count(), 1);
        QCOMPARE(m.current()["size"].toDouble(), size);
        QVERIFY(m.unsaved());

        // A click where nothing stands out adds nothing, and says so; so
        // does one off the slice.
        const int changes = grownChanged.size();
        QVERIFY(click(0, 20, QPointF(35.5, 5.5)));
        QCOMPARE(m.count(), 1);
        QCOMPARE(failed.size(), 1);
        QCOMPARE(failed[0][0].toString(), QString("unbounded"));
        m.grow(0, 20, QPointF(-3, 5));
        QVERIFY(!m.growing());
        m.grow(4, 20, QPointF(3, 5));
        QVERIFY(!m.growing());
        QCOMPARE(grownChanged.size(), changes);

        // From another plane it is the same ball: z runs up a coronal slice.
        QVERIFY(click(1, 30, QPointF(14.5, 31 - 20 + 0.5)));
        QCOMPARE(m.count(), 2);
        QCOMPARE(m.current()["plane"].toInt(), 1);
        QCOMPARE(m.current()["seed"].toList(), QVariantList({14, 30, 20}));
        QCOMPARE(m.current()["size"].toDouble(), size);
        const auto both = grownMask(m);
        QCOMPARE(qsizetype(std::count_if(both->begin(), both->end(), [](quint8 byte) { return byte != 0; })),
                 qsizetype(size));
        m.clear();
        QCOMPARE(m.count(), 0);
        QVERIFY(!grownMask(m));

        // Another scan opened while one is worked out is not answered with
        // the first's.
        QVERIFY(write(dir.path() + "/other.nii", niftiOf(grid(8, 6, 4, 1, 2, 3))));
        m.grow(0, 20, QPointF(14.5, 30.5));
        m.growEnd();
        backend.openPath(dir.path() + "/other.nii");
        QTRY_COMPARE(backend.fileName(), QString("other.nii"));
        QTest::qWait(300);
        QVERIFY(!m.growing());
        QCOMPARE(m.count(), 0);
    }

    void draggingAwayFromTheClickTakesInMore() {
        QTemporaryDir dir;
        // The ball touches a brighter one: by hand it can be told to take
        // that in too, or to keep to the middle of its own.
        QVERIFY(write(dir.path() + "/balls.nii",
                      niftiOf(ballsIn(64, 48, 48, {1, 1, 1}, 100, {{40, 24, 24, 13, 260}, {20, 24, 24, 9, 200}}))));
        Backend backend;
        backend.openPath(dir.path() + "/balls.nii");
        QTRY_VERIFY(backend.loaded());
        Measurements &m = *backend.measurements();
        QSignalSpy failed(&m, &Measurements::growFailed);
        auto size = [&] { return m.current()["size"].toDouble(); };

        QSignalSpy capped(&m, &Measurements::growCapped);
        m.grow(0, 24, QPointF(20.5, 24.5));
        // Held, the worked-out volume shows as soon as it is known, and the
        // press is not over.
        QTRY_COMPARE(m.count(), 1);
        QVERIFY(m.growing());
        QCOMPARE(capped.size(), 0);
        const double worked = size();
        const double tolerance = m.current()["tolerance"].toDouble();
        QVERIFY(worked > 2000 && worked < 4200);
        // As far as growReach it is the worked-out one again; nearer is
        // less, further more, and back is less again.
        m.growTo(Measurements::growReach);
        QCOMPARE(size(), worked);
        QCOMPARE(m.current()["tolerance"].toDouble(), tolerance);
        m.growTo(Measurements::growReach / 64);
        const double less = size();
        QVERIFY2(less < worked, qPrintable(QString::number(less)));
        QCOMPARE(m.current()["tolerance"].toDouble(), tolerance / 64);
        // A little nearer is the ball still, to within a few hundredths: its
        // edge is where it is, whatever let the region reach it.
        m.growTo(Measurements::growReach / 2);
        QVERIFY2(std::abs(size() / worked - 1) < 0.03, qPrintable(QString("%1 %2").arg(size()).arg(worked)));
        m.growTo(Measurements::growReach * 4);
        const double more = size();
        QVERIFY2(more > worked, qPrintable(QString::number(more)));
        m.growTo(Measurements::growReach);
        QCOMPARE(size(), worked);
        // Dragged as far as it will go, it takes in as much as one volume
        // holds and no more, and says so, once: it is then the whole region
        // of a tolerance, the one it is kept with, and not of the larger
        // one the drag asked for.
        m.growTo(Measurements::growReach * 100000);
        QCOMPARE(capped.size(), 1);
        const double most = size();
        const double kept = m.current()["tolerance"].toDouble();
        QVERIFY2(most >= more && most < 64 * 48 * 48 / 2.0, qPrintable(QString::number(most)));
        QVERIFY2(kept > tolerance && kept < tolerance * 1000, qPrintable(QString::number(kept)));
        m.growTo(Measurements::growReach * 300000);
        QCOMPARE(capped.size(), 1);
        QCOMPARE(size(), most);
        QCOMPARE(m.current()["tolerance"].toDouble(), kept);
        m.growTo(Measurements::growReach * 4);
        QCOMPARE(m.count(), 1);
        m.growEnd();
        QVERIFY(!m.growing());
        QCOMPARE(size(), more);
        QCOMPARE(failed.size(), 0);
        // Nothing moves it once let go.
        m.growTo(5);
        QCOMPARE(size(), more);
        // The whole drag is one step to undo.
        m.undo();
        QCOMPARE(m.count(), 0);
        m.redo();
        QCOMPARE(size(), more);

        // Where nothing stands out, a drag still takes what it is told to.
        m.clear();
        m.grow(0, 24, QPointF(5.5, 5.5));
        QTRY_VERIFY(backend.measurements()->growing());
        QTest::qWait(400);
        QCOMPARE(m.count(), 0);
        m.growTo(30);
        QCOMPARE(m.count(), 1);
        QVERIFY(size() > 0);
        m.growEnd();
        QCOMPARE(m.count(), 1);
        QCOMPARE(failed.size(), 0);

        // A press before the last was answered replaces it: one volume, the
        // second's.
        m.clear();
        m.grow(0, 24, QPointF(20.5, 24.5));
        m.grow(0, 24, QPointF(40.5, 24.5));
        m.growEnd();
        QTRY_VERIFY(!m.growing());
        QTest::qWait(300);
        QCOMPARE(m.count(), 1);
        QCOMPARE(m.current()["seed"].toList(), QVariantList({40, 24, 24}));
        // The first, given up, is not reported as having found nothing.
        QCOMPARE(failed.size(), 0);
    }

    void aGrownVolumeHoldsTheNumbersOfWhatShows() {
        QTemporaryDir dir;
        // Two volumes of a time series, the second 1000 brighter, and a
        // second scan of the same grid.
        QVERIFY(write(dir.path() + "/series.nii", niftiOf(ballsIn(40, 48, 32, {1, 1, 1}, 100, {{14, 30, 20, 7, 200}}, 2))));
        QVERIFY(write(dir.path() + "/second.nii", niftiOf(ballsIn(40, 48, 32, {1, 1, 1}, 500, {{14, 30, 20, 7, 300}}))));
        Backend backend;
        backend.openPath(dir.path() + "/series.nii");
        QTRY_VERIFY(backend.loaded());
        QCOMPARE(backend.volumeCount(), 2);
        backend.setVolume(1);
        Measurements &m = *backend.measurements();
        m.grow(0, 20, QPointF(14.5, 30.5));
        m.growEnd();
        QTRY_VERIFY(!m.growing());
        QCOMPARE(m.count(), 1);
        // Grown in the volume that showed, whose numbers it has.
        const double size = m.current()["size"].toDouble();
        const double mean = m.current()["mean"].toDouble();
        QVERIFY2(std::abs(mean - 1200) < 6, qPrintable(QString::number(mean)));
        QCOMPARE(m.table().split('\n')[1].split('\t')[3], QString("2"));
        // Its shape stays the one it was grown with; what it holds follows
        // the volume on screen, as an ellipse's numbers do.
        backend.setVolume(0);
        QCOMPARE(m.current()["size"].toDouble(), size);
        QVERIFY2(std::abs(m.current()["mean"].toDouble() - 200) < 6, qPrintable(m.current()["mean"].toString()));
        const double first = m.current()["mean"].toDouble();
        QCOMPARE(m.table().split('\n')[1].split('\t')[3], QString("1"));

        // A second scan's numbers are of the same voxels.
        QVERIFY(!m.current().contains("second"));
        backend.openSecondPath(dir.path() + "/second.nii");
        QTRY_VERIFY(backend.secondLoaded());
        const QVariantMap second = m.current()["second"].toMap();
        QCOMPARE(second["count"].toDouble(), size);
        QVERIFY2(std::abs(second["mean"].toDouble() - 300) < 15, qPrintable(second["mean"].toString()));
        const QStringList rows = m.table().split('\n');
        QVERIFY2(rows[0].contains("Second scan mean") && rows[0].endsWith("Grown volume (mm³)"), qPrintable(rows[0]));
        QCOMPARE(rows[1].split('\t')[12], QString::number(second["mean"].toDouble(), 'g', 10));

        // Saved, it is the click and the tolerance that are kept, with the
        // volume it was grown in; read back, it is grown again the same.
        QCOMPARE(m.save(), QString("saved"));
        QVERIFY(!m.unsaved());
        QFile written(m.file());
        QVERIFY(written.open(QIODevice::ReadOnly));
        const QJsonObject saved = QJsonDocument::fromJson(written.readAll()).object();
        QCOMPARE(saved["version"].toInt(), 2);
        const QJsonObject kept = saved["measurements"].toArray()[0].toObject();
        QCOMPARE(kept["kind"].toString(), QString("volume"));
        QCOMPARE(kept["plane"].toString(), QString("axial"));
        QCOMPARE(kept["slice"].toInt(), 21);
        QCOMPARE(kept["seed"].toVariant().toList(), QVariantList({15, 31, 21}));
        QCOMPARE(kept["volume"].toInt(), 2);
        QCOMPARE(kept["tolerance"].toDouble(), m.current()["tolerance"].toDouble());
        QVERIFY(!kept.contains("points") && !kept.contains("mean") && !kept.contains("count"));

        Backend again;
        again.openPath(dir.path() + "/series.nii");
        QTRY_VERIFY(again.loaded());
        Measurements &read = *again.measurements();
        QTRY_COMPARE(read.count(), 1);
        QVERIFY(!read.unsaved());
        QTRY_VERIFY(!read.items()[0].toMap().contains("pending"));
        const QVariantMap back = read.items()[0].toMap();
        QCOMPARE(back["kind"].toString(), QString("volume"));
        QCOMPARE(back["size"].toDouble(), size);
        QCOMPARE(back["seed"].toList(), QVariantList({14, 30, 20}));
        QCOMPARE(back["tolerance"].toDouble(), m.current()["tolerance"].toDouble());
        QCOMPARE(back["mean"].toDouble(), first);
        QVERIFY(grownMask(read) && grownMask(read)->at((qsizetype(20) * 48 + 30) * 40 + 14));
        // Removed and saved, the file is one an older Omari reads again.
        read.remove(0);
        read.add("ruler", 0, 20, {QPointF(1, 1), QPointF(5, 5)});
        QCOMPARE(read.save(), QString("saved"));
        QFile file(read.file());
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(QJsonDocument::fromJson(file.readAll()).object()["version"].toInt(), 1);
    }

    void aSavedVolumeIsReadWithCare() {
        const Volume v = grid(8, 6, 4, 1, 2, 3, 2);
        const sidecar::Grid g = sidecar::gridOf(v);
        sidecar::Entry volume;
        volume.kind = 3;
        volume.plane = 1;
        volume.slice = 2;
        volume.seed[0] = 5, volume.seed[1] = 2, volume.seed[2] = 3;
        volume.time = 1;
        volume.tolerance = 2.5;
        volume.voxels = 31;
        volume.shape = "00c0ffee00c0ffee";
        const sidecar::Entry ruler{0, 0, 2, {{1, 1}, {3, 2}}};
        // Only a file with a volume in it is of the second version, so that
        // an Omari from before volumes reads every file it can and says of
        // the others that they are from a newer one.
        QCOMPARE(QJsonDocument::fromJson(sidecar::format({ruler}, g)).object()["version"].toInt(), 1);
        const QByteArray written = sidecar::format({ruler, volume}, g);
        const QJsonObject file = QJsonDocument::fromJson(written).object();
        QCOMPARE(file["version"].toInt(), 2);
        const QJsonObject kept = file["measurements"].toArray()[1].toObject();
        QCOMPARE(kept["kind"].toString(), QString("volume"));
        QCOMPARE(kept["plane"].toString(), QString("coronal"));
        QCOMPARE(kept["slice"].toInt(), 3);
        QCOMPARE(kept["seed"].toVariant().toList(), QVariantList({6, 3, 4}));
        QCOMPARE(kept["volume"].toInt(), 2);
        QCOMPARE(kept["tolerance"].toDouble(), 2.5);
        // With what the region was when it was saved, to hold the one
        // grown again against.
        QCOMPARE(kept["voxels"].toInt(), 31);
        QCOMPARE(kept["shape"].toString(), QString("00c0ffee00c0ffee"));
        const sidecar::Read read = sidecar::parse(written, g);
        QCOMPARE(read.error, QString());
        QCOMPARE(read.entries, QList<sidecar::Entry>({ruler, volume}));
        QCOMPARE(read.skipped, 0);

        // A volume that can't be grown as it was is left out, and the rest
        // is kept: a seed off the grid or off its slice, a volume the scan
        // doesn't have, a tolerance that is no number.
        auto with = [&](const QString &key, const QJsonValue &value) {
            QJsonObject edited = file;
            QJsonArray list = edited["measurements"].toArray();
            QJsonObject entry = list[1].toObject();
            if (value.isUndefined())
                entry.remove(key);
            else
                entry[key] = value;
            list[1] = entry;
            edited["measurements"] = list;
            return sidecar::parse(QJsonDocument(edited).toJson(), g);
        };
        const QList<QPair<QString, QJsonValue>> bad{
            {"seed", QJsonArray{9, 3, 4}},  {"seed", QJsonArray{6, 3, 0}},  {"seed", QJsonArray{6, 3}},     {"seed", QJsonArray{6.5, 3, 4}},
            {"seed", QJsonArray{6, 4, 4}},  {"seed", QJsonValue::Undefined}, {"seed", "6,3,4"},              {"volume", 3},
            {"volume", 0},                  {"volume", QJsonValue::Undefined}, {"tolerance", -1},            {"tolerance", "wide"},
            {"tolerance", QJsonValue::Undefined}, {"slice", 4},
            // Nor one that doesn't say what it was, which nothing could
            // then be held against.
            {"voxels", QJsonValue::Undefined}, {"voxels", 0}, {"voxels", 2.5}, {"voxels", "31"},
            {"shape", QJsonValue::Undefined}, {"shape", ""}, {"shape", "00c0ffee"}, {"shape", "00C0FFEE00C0FFEE"},
            {"shape", "00c0ffee00c0ffeg"}, {"shape", 12},
        };
        for (const auto &[key, value] : bad) {
            const sidecar::Read left = with(key, value);
            QVERIFY2(left.error == "partial" && left.skipped == 1 && left.entries == QList<sidecar::Entry>({ruler}),
                     qPrintable(key + " " + QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact)));
        }
        QCOMPARE(with("tolerance", 0).entries.size(), 2);
        // Only the region it was saved as fits it.
        QVERIFY(sidecar::fits(volume, 31, "00c0ffee00c0ffee"));
        QVERIFY(!sidecar::fits(volume, 30, "00c0ffee00c0ffee") && !sidecar::fits(volume, 31, "00c0ffee00c0ffef")
                && !sidecar::fits(volume, 0, QString()) && !sidecar::fits(ruler, 31, "00c0ffee00c0ffee"));
        // A scan of one volume has no second for it to have been grown in.
        QCOMPARE(sidecar::parse(written, sidecar::gridOf(grid(8, 6, 4, 1, 2, 3))).skipped, 1);
    }

    void aGrownVolumeIsOutlinedVoxelByVoxel() {
        // Four voxels by three on axial slice 5, less the first corner.
        scan::Grown grown;
        grown.nx = grown.ny = grown.nz = 40;
        grown.from[0] = 10, grown.from[1] = 10, grown.from[2] = 5;
        grown.size[0] = 4, grown.size[1] = 3, grown.size[2] = 1;
        grown.seed[0] = 12, grown.seed[1] = 11, grown.seed[2] = 5;
        grown.mask.fill(1, 12);
        grown.mask[0] = 0;
        grown.count = 11;
        QVariantMap part = drawnSection(grown, 0, 5);
        QCOMPARE(part["points"].toList(), QVariantList({QPointF(10, 10), QPointF(14, 13)}));
        QCOMPARE(part["from"].toPointF(), QPointF(12.5, 11.5));
        QVERIFY(drawnSection(grown, 0, 6).isEmpty());
        // From the side it is a line of voxels, a row from the foot of the
        // slice: z runs up it.
        QCOMPARE(drawnSection(grown, 1, 11)["points"].toList(), QVariantList({QPointF(10, 34), QPointF(14, 35)}));
        QCOMPARE(drawnSection(grown, 2, 13)["points"].toList(), QVariantList({QPointF(10, 34), QPointF(13, 35)}));
        QCOMPARE(drawnSection(grown, 2, 10)["points"].toList(), QVariantList({QPointF(11, 34), QPointF(13, 35)}));
        QCOMPARE(drawnSection(grown, 1, 11)["from"].toPointF(), QPointF(12.5, 34.5));
        QVERIFY(!drawnSection(grown, 1, 12).contains("from"));

        // Drawn on a slice of 40 voxels in 320 pixels: 8 pixels a voxel.
        SliceItem view;
        view.setSize({400, 400});
        view.setMargin(40);
        QImage image(40, 40, QImage::Format_Grayscale8);
        image.fill(200);
        view.setImage(image);
        view.setProperty("annotationColor", QColor(255, 0, 0));
        part["kind"] = "volume";
        part["index"] = 3;
        auto paint = [&](bool selected) {
            part["selected"] = selected;
            view.setProperty("annotations", QVariantList{part});
            QImage drawn(400, 400, QImage::Format_RGB32);
            drawn.fill(Qt::black);
            QPainter painter(&drawn);
            view.paint(&painter);
            painter.end();
            return drawn;
        };
        // The middle of a voxel, in the item's pixels.
        auto middle = [](int column, int row) { return QPoint(40 + column * 8 + 4, 40 + row * 8 + 4); };
        const QImage plain = paint(false);
        const QColor gray(200, 200, 200), red(255, 0, 0);
        // A faint wash over every voxel inside, and none outside: the
        // corner left out, and the voxels past each side.
        for (const QPoint voxel : {QPoint(11, 10), QPoint(13, 10), QPoint(10, 11), QPoint(10, 12), QPoint(13, 12), QPoint(12, 11)}) {
            const QColor color = plain.pixelColor(middle(voxel.x(), voxel.y()));
            QVERIFY2(color.red() > color.green() + 5 && color.green() > 120 && color.green() == color.blue(), qPrintable(color.name()));
        }
        for (const QPoint voxel : {QPoint(10, 10), QPoint(9, 11), QPoint(14, 11), QPoint(12, 9), QPoint(12, 13), QPoint(20, 20)})
            QCOMPARE(plain.pixelColor(middle(voxel.x(), voxel.y())), gray);
        // A crisp line along every side between a voxel inside and one
        // outside: round the box, and round the corner that is left out.
        auto edged = [&](const QImage &drawn, double column, double row) {
            return drawn.pixelColor(40 + int(column * 8), 40 + int(row * 8)) == red
                   && drawn.pixelColor(40 + int(column * 8) - 1, 40 + int(row * 8) - 1) == red;
        };
        QVERIFY(edged(plain, 12.5, 10) && edged(plain, 12.5, 13) && edged(plain, 14, 11.5) && edged(plain, 10, 11.5));
        QVERIFY(edged(plain, 10.5, 11) && edged(plain, 11, 10.5));
        QVERIFY(!edged(plain, 10.5, 10) && !edged(plain, 10, 10.5));
        // No line between two voxels inside.
        QVERIFY(!edged(plain, 12, 11.5) && !edged(plain, 12.5, 12));
        // Selected, the wash is stronger, and the voxel it was grown from
        // is marked.
        const QImage chosen = paint(true);
        QVERIFY(chosen.pixelColor(middle(11, 10)).green() < plain.pixelColor(middle(11, 10)).green() - 10);
        QVERIFY(chosen.pixelColor(middle(12, 11)).lightness() < 60);
        QVERIFY(plain.pixelColor(middle(12, 11)).lightness() > 150);
        QVERIFY(edged(chosen, 12.5, 10));

        // A press anywhere inside is on it for the tool that grows volumes;
        // for the others only its outline is, as an ellipse's is.
        const QPoint inside = middle(13, 12), corner = middle(10, 10), outside = middle(20, 20);
        QCOMPARE(view.hit(inside.x(), inside.y(), true)["index"].toInt(), 3);
        QCOMPARE(view.hit(inside.x(), inside.y(), true)["handle"].toInt(), -1);
        QVERIFY(view.hit(corner.x(), corner.y(), true).isEmpty());
        QVERIFY(view.hit(outside.x(), outside.y(), true).isEmpty());
        QVERIFY(view.hit(inside.x(), inside.y()).isEmpty());

        // Without its voxels there is nothing to draw.
        part.remove("outline");
        QCOMPARE(paint(false).pixelColor(middle(12, 12)), gray);
    }

    void shiftGMeasuresAVolumeWithAClick() {
        Shown shown(niftiOf(ballsIn(40, 48, 32, {1, 1, 1}, 100, {{14, 30, 20, 7, 200}})));
        QVERIFY(shown.ready());
        Backend &backend = shown.backend;
        Measurements &m = *backend.measurements();
        QQuickWindow *window = shown.window;
        backend.setProperty("slice", 20);
        auto place = [&](QQuickItem *view, double column, double row) {
            QPointF at;
            QMetaObject::invokeMethod(view, "fromImage", Q_RETURN_ARG(QPointF, at), Q_ARG(double, column), Q_ARG(double, row));
            return view->mapToScene(at).toPoint();
        };
        auto drawn = [&](QQuickItem *view) { return view->property("annotations").toList(); };
        auto sized = [&](double size) {
            return size >= 1000 ? QString("≈ %1 cm³").arg(QString::number(size / 1000, 'f', 1)) : QString("≈ %1 mm³").arg(QString::number(size, 'f', 0));
        };
        // Whether the volume's outline and wash show in a pane: its color
        // along the side of its box, halfway down, and over its voxels.
        auto outlined = [&](QQuickItem *view) {
            const QVariantList list = drawn(view);
            if (list.size() != 1)
                return false;
            const QVariantList points = list[0].toMap()["points"].toList();
            const QRectF box(points[0].toPointF(), points[1].toPointF());
            const QImage grab = window->grabWindow();
            const QPoint side = place(view, box.left(), std::floor(box.center().y()) + 0.5);
            bool edge = false;
            for (int dx = -1; dx <= 0; ++dx)
                edge = edge || grab.pixelColor(side.x() + dx, side.y()) == shown.theme.accent();
            // Off the middle, where the crosshair and the mark of the click are.
            const QColor wash = grab.pixelColor(place(view, box.center().x() + 2.5, box.center().y() - 2.5));
            const QColor beside = grab.pixelColor(place(view, box.right() + 3.5, box.center().y() - 2.5));
            return edge && wash != beside && wash.hsvSaturation() > beside.hsvSaturation() + 10;
        };

        // Shift+G takes the tool, as G takes the ellipse's, and says how.
        QQuickItem *view = shown.find("view");
        QVERIFY(view);
        QTest::keyClick(window, Qt::Key_G, Qt::ShiftModifier);
        QCOMPARE(window->property("tool").toString(), QString("volume"));
        QCOMPARE(shown.text("measuring"), QString("Volume"));
        QCOMPARE(shown.text("hint"), QString("Volume: click inside it, or drag away to take in more"));
        QTest::keyClick(window, Qt::Key_G, Qt::ShiftModifier);
        QCOMPARE(window->property("tool").toString(), QString());
        QTest::keyClick(window, Qt::Key_G);
        QTest::keyClick(window, Qt::Key_G, Qt::ShiftModifier);
        QCOMPARE(window->property("tool").toString(), QString("volume"));

        // One click inside the ball.
        QTest::mouseClick(window, Qt::LeftButton, {}, place(view, 14.5, 30.5));
        QTRY_COMPARE(m.count(), 1);
        QTRY_VERIFY(!m.growing());
        QCOMPARE(m.current()["kind"].toString(), QString("volume"));
        const double size = m.current()["size"].toDouble();
        QVERIFY2(size > 900 && size < 2100, qPrintable(QString::number(size)));
        // It is drawn with its size for a label, and the corner has the
        // rest of its numbers.
        QTRY_COMPARE(drawn(view).size(), 1);
        QVariantMap shape = drawn(view)[0].toMap();
        QCOMPARE(shape["kind"].toString(), QString("volume"));
        QVERIFY(shape["selected"].toBool());
        QCOMPARE(shape["label"].toStringList(), QStringList{sized(size)});
        QTRY_VERIFY(outlined(view));
        // The voxels on its edge are part of it, and hold a little less.
        QVERIFY2(QRegularExpression("^Mean (19[5-9]|20[0-2]) · SD ").match(shown.text("selection0")).hasMatch(),
                 qPrintable(shown.text("selection0")));
        QVERIFY2(shown.text("selection1").startsWith("Range ") && shown.text("selection1").endsWith(QString(" · %L1 voxels").arg(int(size))),
                 qPrintable(shown.text("selection1")));
        QCOMPARE(window->property("tool").toString(), QString("volume"));

        // On another slice it crosses it is drawn too, without the label,
        // which is on the slice it was clicked on; past it, nothing is.
        backend.setProperty("slice", 24);
        QTRY_VERIFY(outlined(view));
        QVERIFY(drawn(view)[0].toMap()["label"].toStringList().isEmpty());
        QVERIFY(drawn(view)[0].toMap()["selected"].toBool() && !drawn(view)[0].toMap().contains("from"));
        QCOMPARE(shown.text("selection0"), QString("Volume %1").arg(sized(size)));
        backend.setProperty("slice", 2);
        QTRY_COMPARE(drawn(view).size(), 0);
        QCOMPARE(shown.text("selection0"), QString("Volume %1 · Axial, slice 21").arg(sized(size)));
        backend.setProperty("slice", 20);

        // A press inside it with the tool chooses it, and grows no other.
        m.select(-1);
        QTRY_VERIFY(!drawn(view)[0].toMap()["selected"].toBool());
        QTest::mouseClick(window, Qt::LeftButton, {}, place(view, 16.5, 27.5));
        QTest::qWait(200);
        QCOMPARE(m.count(), 1);
        QCOMPARE(m.selected(), 0);

        // In the other planes it is where they cut it, and all three show
        // it at once.
        for (int plane : {1, 2}) {
            backend.setPlane(plane);
            QTRY_VERIFY(outlined(view));
            QCOMPARE(drawn(view)[0].toMap()["label"].toStringList(), QStringList{sized(size)});
        }
        backend.setPlane(0);
        QTest::keyClick(window, Qt::Key_V);
        QTRY_COMPARE(backend.layout(), 1);
        QVERIFY(rested(window));
        QList<QQuickItem *> panes;
        for (int i = 0; i < 3; ++i) {
            panes << shown.find(QString("pane%1.view").arg(i));
            QVERIFY(panes[i]);
            QTRY_VERIFY2(outlined(panes[i]), qPrintable(QString::number(i)));
            QCOMPARE(drawn(panes[i])[0].toMap()["label"].toStringList(), QStringList{sized(size)});
        }

        // The picture with its measurements has it.
        QTest::keyClick(window, Qt::Key_E, Qt::ShiftModifier);
        emit shown.picker.saveSelected(QUrl::fromLocalFile(shown.dir.path() + "/measured.png"));
        QTRY_VERIFY(QFile::exists(shown.dir.path() + "/measured.png"));
        const QImage picture(shown.dir.path() + "/measured.png");
        QVERIFY(picture.height() >= 1024);
        int colored = 0;
        for (int y = 0; y < picture.height(); ++y)
            for (int x = 0; x < picture.width(); ++x)
                colored += picture.pixelColor(x, y).hsvSaturation() > 40;
        QVERIFY2(colored > 5000, qPrintable(QString::number(colored)));

        // Delete takes it away, and Ctrl+Z brings it back.
        QTest::keyClick(window, Qt::Key_Delete);
        QCOMPARE(m.count(), 0);
        QTRY_COMPARE(drawn(panes[0]).size(), 0);
        QTest::keyClick(window, Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(m.count(), 1);
        QTRY_VERIFY(outlined(panes[1]));
        QTest::keyClick(window, Qt::Key_Delete);

        // Held and dragged away, it takes in more; back, less; let go, it
        // stays. The planes follow the press.
        QQuickItem *first = panes[0];
        const QPoint press = place(first, 14.5, 30.5);
        QTest::mouseMove(window, press);
        QTest::mousePress(window, Qt::LeftButton, {}, press);
        QTRY_COMPARE(m.count(), 1);
        QVERIFY(m.growing());
        QCOMPARE(m.current()["size"].toDouble(), size);
        QTest::mouseMove(window, press + QPoint(2, 0));
        QCOMPARE(m.current()["size"].toDouble(), size);
        for (int far = 20; far <= 200; far += 20)
            QTest::mouseMove(window, press + QPoint(far, 0));
        const double more = m.current()["size"].toDouble();
        QVERIFY2(more > size, qPrintable(QString::number(more)));
        QTest::mouseMove(window, press + QPoint(0, 1));
        const double less = m.current()["size"].toDouble();
        QVERIFY2(less < size, qPrintable(QString::number(less)));
        QTest::mouseMove(window, press + QPoint(0, int(Measurements::growReach)));
        QCOMPARE(m.current()["size"].toDouble(), size);
        QTest::mouseMove(window, press + QPoint(0, 1));
        QTest::mouseRelease(window, Qt::LeftButton, {}, press + QPoint(0, 1));
        QVERIFY(!m.growing());
        QCOMPARE(m.count(), 1);
        QCOMPARE(m.current()["size"].toDouble(), less);
        QCOMPARE(backend.planeView(1)->slice(), 30);
        QCOMPARE(backend.planeView(2)->slice(), 14);

        // Where nothing stands out, a click measures nothing and says what
        // to do instead. The pane shows the ball and a little around it.
        QTest::mouseClick(window, Qt::LeftButton, {}, place(first, 6.5, 22.5));
        QTRY_COMPARE(window->property("notice").toString(),
                     QString("Nothing stands out to measure there: drag away from the click to take in more by hand"));
        QCOMPARE(m.count(), 1);

        // A drag that has taken in all that one volume holds is told so.
        emit m.growCapped();
        QCOMPARE(window->property("notice").toString(), QString("That is as much as one volume takes in"));

        // Esc puts the tool down, and a click is a click again.
        QTest::keyClick(window, Qt::Key_Escape);
        QCOMPARE(window->property("tool").toString(), QString());
        QTest::mouseClick(window, Qt::LeftButton, {}, place(first, 22.5, 22.5));
        QTest::qWait(200);
        QVERIFY(!m.growing());
        QCOMPARE(m.count(), 1);
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void theShortcutsListTheVolumeTool() {
        Shown shown(nifti(true));
        QVERIFY(shown.ready());
        auto *help = shown.window->findChild<QObject *>("help");
        QVERIFY(help);
        auto *content = help->property("contentItem").value<QQuickItem *>();
        std::function<QQuickItem *(QQuickItem *, const QString &)> saying = [&](QQuickItem *from, const QString &text) -> QQuickItem * {
            for (auto *child : from->childItems()) {
                if (plain(child->property("text").toString()) == text)
                    return child;
                if (auto *hit = saying(child, text))
                    return hit;
            }
            return nullptr;
        };
        openHelp(shown.window);
        QTRY_VERIFY(help->property("opened").toBool());
        // With the other measuring tools, under its keys.
        QQuickItem *row = saying(content, "Measure the volume of what you click");
        QVERIFY(row && row->isVisible());
        QQuickItem *keys = nullptr;
        for (auto *beside : row->parentItem()->childItems())
            if (beside != row && plain(beside->property("text").toString()) == "Shift+G")
                keys = beside;
        QVERIFY(keys);
        QQuickItem *region = saying(content, "Measure the values in an ellipse (Shift for a circle)");
        QVERIFY(region);
        // Looked for and chosen, it takes the tool.
        for (const char c : QByteArray("what you click"))
            QTest::keyClick(shown.window, c);
        QCOMPARE(help->property("found").toList().size(), 1);
        QTest::keyClick(shown.window, Qt::Key_Return);
        QTRY_VERIFY(!help->property("visible").toBool());
        QTRY_COMPARE(shown.window->property("tool").toString(), QString("volume"));
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void theTerminalGrowsAVolume() {
        QTemporaryDir dir;
        const QString path = dir.path() + "/ball.nii";
        const Volume ball = ballsIn(40, 48, 32, {1, 1, 2}, 100, {{14, 30, 40, 7, 200}}, 2);
        QVERIFY(write(path, niftiOf(ball)));
        const auto found = scan::flood(ball, 14, 30, 20, 0);
        const auto grown = scan::grownAt(ball, *found, found->automatic);
        const scan::RegionStats stats = scan::grownStats(ball, *grown, 0);

        // The voxel counts from 1, as the window names the one under the
        // pointer.
        QByteArray out, errors;
        QVERIFY2(runOmari({"stats", path, "--grow", "15,31,21", "--json"}, &out, &errors) == 0, errors.constData());
        QJsonObject json = QJsonDocument::fromJson(out).object();
        QCOMPARE(json["seed"].toVariant().toList(), QVariantList({15, 31, 21}));
        QCOMPARE(json["volume"].toInt(), 1);
        QCOMPARE(json["count"].toInt(), int(grown->count));
        QCOMPARE(json["volume_mm3"].toDouble(), 2.0 * grown->count);
        QCOMPARE(json["tolerance"].toDouble(), found->automatic);
        QVERIFY(json["automatic"].toBool());
        QCOMPARE(json["mean"].toDouble(), stats.mean);
        QCOMPARE(json["sd"].toDouble(), stats.sd);
        QCOMPARE(json["min"].toDouble(), stats.min);
        QCOMPARE(json["max"].toDouble(), stats.max);
        QCOMPARE(runOmari({"stats", path, "--grow", "15,31,21"}, &out, &errors), 0);
        QVERIFY2(out.contains(QString("%1 voxels, %2 cm3").arg(grown->count).arg(QString::number(2.0 * grown->count / 1000, 'f', 2)).toUtf8())
                     && out.contains("grown from voxel 15,31,21") && out.contains("(worked out from the scan)"),
                 out.constData());

        // A tolerance by hand, and the other volume of the time series.
        QCOMPARE(runOmari({"stats", path, "--grow", "15,31,21", "--tolerance", "0.5", "--volume", "2", "--json"}, &out, &errors), 0);
        json = QJsonDocument::fromJson(out).object();
        QCOMPARE(json["tolerance"].toDouble(), 0.5);
        QVERIFY(!json["automatic"].toBool());
        QCOMPARE(json["volume"].toInt(), 2);
        // The ball is the same ball at a tolerance that takes most of it:
        // its edge is where it is, whatever let the region reach it.
        QVERIFY2(json["count"].toInt() > grown->count / 2 && json["count"].toInt() < grown->count * 1.05,
                 qPrintable(QString("%1 %2").arg(json["count"].toInt()).arg(grown->count)));
        QVERIFY(!json["capped"].toBool());
        QVERIFY2(json["mean"].toDouble() > 1150, out.constData());

        // Where nothing stands out it says so and how to go on, and fails.
        QCOMPARE(runOmari({"stats", path, "--grow", "36,6,6"}, &out, &errors), 1);
        QVERIFY2(errors.contains("Nothing stands out to measure there") && errors.contains("--tolerance"), errors.constData());
        QVERIFY(out.isEmpty());
        for (const QStringList &wrong : QList<QStringList>{{"--grow", "15,31"}, {"--grow", "0,31,21"}, {"--grow", "41,31,21"},
                                                           {"--grow", "a,b,c"}, {"--tolerance", "2"},
                                                           {"--grow", "15,31,21", "--tolerance", "-1"},
                                                           {"--grow", "15,31,21", "--tolerance", "wide"},
                                                           {"--grow", "15,31,21", "--voxel", "15,31,21"},
                                                           {"--grow", "15,31,21", "--center", "15,31", "--radius", "3"},
                                                           {"--grow", "15,31,21", "--slice", "21"},
                                                           {"--grow", "15,31,21", "--plane", "coronal"},
                                                           {"--voxel", "15,31,21", "--volume", "2"},
                                                           {"--voxel", "15,31,21", "--center", "15,31"}}) {
            QVERIFY2(runOmari(QStringList{"stats", path} + wrong, &out, &errors) != 0, qPrintable(wrong.join(' ')));
            QVERIFY2(!errors.isEmpty() && out.isEmpty(), qPrintable(wrong.join(' ')));
        }
        QCOMPARE(runOmari({"stats", "--help"}, &out, &errors), 0);
        QVERIFY2(out.contains("--grow") && out.contains("--tolerance"), out.constData());
        QCOMPARE(runOmari({"--help"}, &out, &errors), 0);
        QVERIFY2(out.contains("--grow x,y,z"), out.constData());

        // More asked for than one thing takes: it stops there, and says
        // that what it gives is of a smaller tolerance than was asked for,
        // on the line with the number and beside the JSON.
        QCOMPARE(runOmari({"stats", path, "--grow", "15,31,21", "--tolerance", "1000", "--json"}, &out, &errors), 0);
        json = QJsonDocument::fromJson(out).object();
        QVERIFY2(json["capped"].toBool() && json["tolerance_asked"].toDouble() == 1000 && json["tolerance"].toDouble() < 1000, out.constData());
        QVERIFY2(json["count"].toInt() > grown->count && json["count"].toInt() < 40 * 48 * 32 / 2, out.constData());
        QVERIFY2(errors.contains("stopped at tolerance") && errors.contains("at the 1000 asked for it would take in more than one region holds"), errors.constData());
        QCOMPARE(runOmari({"stats", path, "--grow", "15,31,21", "--tolerance", "1000"}, &out, &errors), 0);
        QVERIFY2(out.contains("at the 1000 asked for") && errors.contains("at the 1000 asked for"), out.constData());
        QCOMPARE(runOmari({"stats", path, "--grow", "15,31,21", "--json"}, &out, &errors), 0);
        QVERIFY2(!QJsonDocument::fromJson(out).object()["capped"].toBool() && errors.isEmpty(), errors.constData());
        // Where the voxel lies in one value that runs on through the scan,
        // as around a brain cut out of its head, there is no thing to
        // measure, at any tolerance: nothing is passed off as one.
        QVERIFY(write(dir.path() + "/air.nii", niftiOf(airAround(40, 40, 40, {20, 31}, {20, 31}, {20, 31}))));
        for (const QStringList &given : QList<QStringList>{{}, {"--tolerance", "0"}, {"--tolerance", "3"}}) {
            QCOMPARE(runOmari(QStringList{"stats", dir.path() + "/air.nii", "--grow", "6,6,6"} + given, &out, &errors), 1);
            QVERIFY2(out.isEmpty() && (errors.contains("one value") || errors.contains("Nothing stands out")), errors.constData());
        }
        QCOMPARE(runOmari({"stats", dir.path() + "/air.nii", "--grow", "26,26,26", "--json"}, &out, &errors), 0);
        QCOMPARE(QJsonDocument::fromJson(out).object()["count"].toInt(), 12 * 12 * 12);

        // A file that doesn't size its voxels gives so many voxels and no
        // cubic millimeters.
        Volume bare = ballsIn(40, 48, 32, {1, 1, 1}, 100, {{14, 30, 20, 7, 200}});
        bare.sz = 0;
        QVERIFY(write(dir.path() + "/bare.nii", niftiOf(bare)));
        QCOMPARE(runOmari({"stats", dir.path() + "/bare.nii", "--grow", "15,31,21", "--json"}, &out, &errors), 0);
        json = QJsonDocument::fromJson(out).object();
        QVERIFY2(json["volume_mm3"].isNull() && json["volume_voxels"].toInt() == json["count"].toInt() && json["count"].toInt() > 900,
                 out.constData());
        QCOMPARE(runOmari({"stats", dir.path() + "/bare.nii", "--grow", "15,31,21"}, &out, &errors), 0);
        QVERIFY2(!out.contains("cm3") && !out.contains("mm3"), out.constData());

        // Saved in the window, it is listed with its numbers and drawn on
        // the pictures of every plane.
        Backend backend;
        backend.openPath(path);
        QTRY_VERIFY(backend.loaded());
        Measurements &m = *backend.measurements();
        m.grow(0, 20, QPointF(14.5, 30.5));
        m.growEnd();
        QTRY_VERIFY(!m.growing());
        QCOMPARE(m.count(), 1);
        m.add("ruler", 0, 20, {QPointF(1, 1), QPointF(5, 5)});
        QCOMPARE(m.save(), QString("saved"));
        QCOMPARE(runOmari({"measurements", path, "--json"}, &out, &errors), 0);
        const QJsonArray items = QJsonDocument::fromJson(out).object()["measurements"].toArray();
        QCOMPARE(items.size(), 2);
        const QJsonObject listed = items[0].toObject();
        QCOMPARE(listed["kind"].toString(), QString("volume"));
        QCOMPARE(listed["plane"].toString(), QString("axial"));
        QCOMPARE(listed["slice"].toInt(), 21);
        QCOMPARE(listed["seed"].toVariant().toList(), QVariantList({15, 31, 21}));
        QCOMPARE(listed["grown_in_volume"].toInt(), 1);
        QCOMPARE(listed["tolerance"].toDouble(), found->automatic);
        QCOMPARE(listed["count"].toInt(), int(grown->count));
        QCOMPARE(listed["volume_mm3"].toDouble(), 2.0 * grown->count);
        QCOMPARE(listed["mean"].toDouble(), stats.mean);
        QVERIFY(!listed.contains("points"));
        QCOMPARE(runOmari({"measurements", path}, &out, &errors), 0);
        // The scan is a time series: the volume it was grown in and the
        // one its numbers are of are each named.
        QVERIFY2(out.contains(QString("volume from voxel 15,31,21 grown in volume 1: %1 voxels").arg(grown->count).toUtf8())
                     && out.contains(" cm3, in volume 1: mean "), out.constData());
        // Slice 21 has the ruler too; coronal and sagittal ones only the
        // volume, which no slice past it has.
        const QString picture = dir.path() + "/slice.png";
        const QList<QPair<QStringList, int>> slices{{{"--slice", "21"}, 2},
                                                    {{"--slice", "23"}, 1},
                                                    {{"--slice", "3"}, 0},
                                                    {{"--plane", "coronal", "--slice", "31"}, 1},
                                                    {{"--plane", "sagittal", "--slice", "12"}, 1},
                                                    {{"--plane", "sagittal", "--slice", "30"}, 0}};
        for (const auto &[where, count] : slices) {
            QVERIFY2(runOmari(QStringList{"export", path, picture} + where + QStringList{"--annotate", "--json"}, &out, &errors) == 0,
                     errors.constData());
            QCOMPARE(QJsonDocument::fromJson(out).object()["measurements"].toInt(), count);
            const QImage drawn(picture);
            int colored = 0;
            for (int y = 0; y < drawn.height(); ++y)
                for (int x = 0; x < drawn.width(); ++x)
                    colored += drawn.pixelColor(x, y).hsvSaturation() > 40;
            QVERIFY2((colored > 3000) == (count > 0), qPrintable(where.join(' ') + " " + QString::number(colored)));
        }
    }

    void theScanIn3DIsTheRightWayRound() {
        // A ball with a knob on the patient's left, one on the front and one
        // on top. x runs to the left, y to the back and z to the head.
        const auto volume = balls(48, 48, {{24, 24, 24, 14}, {40, 24, 24, 4}, {24, 8, 24, 4}, {24, 24, 40, 4}});
        const auto solid = scan::Solid::prepare(volume);
        QCOMPARE(solid->problem(), QString());
        scan::View3D view;
        view.size = QSize(240, 240);
        view.cut = false;
        view.elevation = 0;
        view.background = QColor(10, 20, 30);
        const QRgb air = view.background.rgb();
        auto drawn = [&](double x, double y, double z) { return pixelAt(*solid, view, solid->render(view), x, y, z) != air; };

        // Facing the patient, their left is on the right of the picture,
        // and the head is up.
        view.azimuth = 0;
        QVERIFY(drawn(42, 24, 24) && !drawn(6, 24, 24));
        QVERIFY(solid->project(view, 42, 24, 24).x() > solid->project(view, 6, 24, 24).x());
        QVERIFY(drawn(24, 24, 42) && !drawn(24, 24, 6));
        QVERIFY(solid->project(view, 24, 24, 42).y() < solid->project(view, 24, 24, 6).y());
        // From behind, their left is on the left.
        view.azimuth = 180;
        QVERIFY(drawn(42, 24, 24) && !drawn(6, 24, 24));
        QVERIFY(solid->project(view, 42, 24, 24).x() < solid->project(view, 6, 24, 24).x());
        // From the patient's left, the front is on the left of the picture.
        view.azimuth = 90;
        QVERIFY(drawn(24, 6, 24) && !drawn(24, 42, 24));
        QVERIFY(solid->project(view, 24, 6, 24).x() < solid->project(view, 24, 42, 24).x());
        // From above, looking down on the head, the knob on top is in the
        // middle and the front one below it, towards the eye's own feet.
        view.azimuth = 0;
        view.elevation = 80;
        QVERIFY(drawn(24, 24, 42) && drawn(24, 6, 24));
        QVERIFY(solid->project(view, 24, 6, 24).y() > solid->project(view, 24, 24, 42).y());

        // The letters of the sides say the same.
        const scan::Compass front = scan::compass(0, 0);
        QVERIFY(front.left[0] > 0.99 && front.head[1] > 0.99 && front.back[2] < -0.99);
        const scan::Compass side = scan::compass(90, 0);
        QVERIFY(side.back[0] > 0.99 && side.left[2] > 0.99);
    }

    void voxelsKeepTheirShapeIn3D() {
        // A ball of 14 mm in voxels twice as tall as they are wide is drawn
        // round.
        auto volume = balls(40, 20, {{20, 20, 10, 14}}, 2);
        scan::View3D view;
        view.size = QSize(300, 300);
        view.cut = false;
        view.azimuth = 0;
        view.elevation = 0;
        const QRgb air = view.background.rgb();
        const QRect round = drawnBox(scan::Solid::prepare(volume)->render(view), air);
        QVERIFY(round.width() > 100);
        QVERIFY2(std::abs(double(round.width()) / round.height() - 1) < 0.1, qPrintable(QString("%1 x %2").arg(round.width()).arg(round.height())));
        // Where the file doesn't say how tall a voxel is, voxels are cubes,
        // and the same grid is drawn half as tall.
        volume->sz = 1;
        volume->sized[2] = false;
        const QRect flat = drawnBox(scan::Solid::prepare(volume)->render(view), air);
        QVERIFY2(std::abs(double(flat.width()) / flat.height() - 2) < 0.3, qPrintable(QString("%1 x %2").arg(flat.width()).arg(flat.height())));
    }

    void theCutIn3DShowsTheScansOwnValues() {
        // A block whose every voxel has its own value, in air.
        auto volume = std::make_shared<Volume>();
        volume->nx = volume->ny = volume->nz = 40;
        volume->oriented = true;
        volume->voxels.fill(0, 40 * 40 * 40);
        auto value = [](int x, int y, int z) { return 60 + 2 * x + 1.5 * y + z; };
        for (int z = 6; z <= 33; ++z)
            for (int y = 6; y <= 33; ++y)
                for (int x = 6; x <= 33; ++x)
                    volume->voxels[(z * 40 + y) * 40 + x] = float(value(x, y, z));
        scan::measureRange(*volume);
        const auto solid = scan::Solid::prepare(volume);
        scan::View3D view;
        view.size = QSize(400, 400);
        view.azimuth = 35;
        view.elevation = 20;
        view.point[0] = view.point[1] = view.point[2] = 20;
        // A gray level for each unit of value.
        view.level = 127.5;
        view.width = 255;
        auto shows = [&](int x, int y, int z, double gray) {
            const QRgb pixel = pixelAt(*solid, view, solid->render(view), x, y, z);
            return qRed(pixel) == qGreen(pixel) && qGreen(pixel) == qBlue(pixel) && std::abs(qRed(pixel) - gray) <= 3;
        };
        // The eye is at the patient's front left, above: the part taken
        // away is in front of the point, to its left and above it, and each
        // of the three faces shows its slice.
        QVERIFY(shows(26, 14, 20, value(26, 14, 20)));
        QVERIFY(shows(20, 14, 26, value(20, 14, 26)));
        QVERIFY(shows(26, 20, 26, value(26, 20, 26)));
        // Only that part: the block's front beside it is skin as it is
        // uncut, and so is its top behind.
        const QImage open = solid->render(view);
        view.cut = false;
        const QImage whole = solid->render(view);
        view.cut = true;
        for (const auto &kept : {std::array<int, 3>{13, 6, 27}, std::array<int, 3>{27, 6, 13}, std::array<int, 3>{27, 27, 33}}) {
            const QRgb skin = pixelAt(*solid, view, open, kept[0], kept[1], kept[2]);
            QVERIFY(skin != view.background.rgb());
            QCOMPARE(skin, pixelAt(*solid, view, whole, kept[0], kept[1], kept[2]));
        }
        QVERIFY(pixelAt(*solid, view, open, 26, 14, 20) != pixelAt(*solid, view, whole, 26, 14, 20));
        // As the slices do, through the brightness and contrast asked for.
        view.level = 150;
        view.width = 100;
        QVERIFY(shows(26, 14, 20, (value(26, 14, 20) - 100) / 100 * 255));
        view.level = 127.5;
        view.width = 255;
        // Uncut, the block's skin is there instead, lit.
        view.cut = false;
        QVERIFY(!shows(26, 14, 20, value(26, 14, 20)));
        view.cut = true;
        // The cut follows the point.
        view.point[2] = 26;
        QVERIFY(shows(26, 14, 26, value(26, 14, 26)));
        view.point[2] = 20;
        // And the eye: from behind, right and below, the opposite part is
        // taken away.
        view.azimuth = 215;
        view.elevation = -20;
        QVERIFY(shows(14, 26, 20, value(14, 26, 20)));
        QVERIFY(shows(20, 26, 14, value(20, 26, 14)));
        QVERIFY(shows(14, 20, 14, value(14, 20, 14)));
    }

    void whatIsMarkedShowsInTheHighlightIn3D() {
        const auto volume = balls(48, 48, {{24, 24, 24, 15}});
        const auto solid = scan::Solid::prepare(volume);
        const auto inside = solid->mark(maskOf(*balls(48, 48, {{24, 24, 24, 5}})));
        const auto atSkin = solid->mark(maskOf(*balls(48, 48, {{39, 24, 24, 5}})));
        QVERIFY(inside && atSkin);
        scan::View3D view;
        view.size = QSize(240, 240);
        view.highlight = QColor(255, 40, 40);
        view.point[0] = view.point[1] = view.point[2] = 24;
        auto red = [](QRgb pixel) { return qRed(pixel) > 150 && qRed(pixel) > qGreen(pixel) + 60; };
        auto middle = [&](const scan::Marked *marked) { return pixelAt(*solid, view, solid->render(view, marked), 24, 24, 24); };

        // Inside the solid ball it is out of sight; through the shell it
        // shows as a thing of the highlight color.
        view.cut = false;
        QVERIFY(!red(middle(inside.get())));
        view.glass = true;
        QVERIFY(red(middle(inside.get())));
        QVERIFY(!red(middle(nullptr)));
        // On a cut through it, the slice's gray is tinted.
        view.glass = false;
        view.cut = true;
        const QRgb tinted = pixelAt(*solid, view, solid->render(view, inside.get()), 26, 22, 24);
        const QRgb plain = pixelAt(*solid, view, solid->render(view), 26, 22, 24);
        QVERIFY(qRed(plain) == qGreen(plain));
        QVERIFY(qRed(tinted) > qGreen(tinted) + 40);
        // Where it reaches the skin, the skin takes the color.
        view.cut = false;
        view.azimuth = 90;
        view.elevation = 0;
        QVERIFY(red(pixelAt(*solid, view, solid->render(view, atSkin.get()), 39, 24, 24)));
        QVERIFY(!red(pixelAt(*solid, view, solid->render(view), 39, 24, 24)));

        // A mask of another grid, or with nothing in it, marks nothing.
        QVERIFY(!solid->mark(std::make_shared<QVector<quint8>>(10, 1)));
        QVERIFY(!solid->mark(std::make_shared<QVector<quint8>>(48 * 48 * 48, 0)));
        QVERIFY(!solid->mark(nullptr));
        // Nor does a box that isn't in the scan, or whose bytes aren't its
        // size; the boxes beside it still do.
        scan::MarkBox off = markedBox(20, 4).first(), odd = markedBox(20, 4).first();
        off.from[2] = 46;
        odd.mask.resize(10);
        QVERIFY(!solid->mark(QList<scan::MarkBox>{off, odd}));
        QVERIFY(!solid->mark(QList<scan::MarkBox>{}));
        QVERIFY(solid->mark(QList<scan::MarkBox>{off, odd} + markedBox(20, 4)));
    }

    void aLargeScanIsDrawnToItsFarEndIn3D() {
        // A bar from one end of the scan to the other, along an axis of an
        // odd number of voxels, drawn from a grid of two voxels to a cell
        // as a very large scan is: the voxel left over at the far end is
        // drawn too, and the bar is as long in the picture as it is.
        auto v = std::make_shared<Volume>();
        v->nx = v->ny = v->nz = 65, v->nt = 1;
        v->oriented = true;
        v->voxels.fill(0, 65 * 65 * 65);
        for (int z = 20; z < 45; ++z)
            for (int y = 20; y < 45; ++y)
                for (int x = 0; x < 65; ++x)
                    v->voxels[(z * 65 + y) * 65 + x] = 100;
        scan::measureRange(*v);
        scan::View3D view;
        view.size = QSize(520, 520);
        view.azimuth = 0;
        view.elevation = 0;
        view.cut = false;
        view.background = QColor(0, 0, 255);
        // How far the bar's ends in the picture are from where the ends of
        // the scan fall in it, in voxels: each picture is fitted to what it
        // shows, so each is held against its own.
        auto off = [&](const scan::Solid &solid) {
            const QImage image = solid.render(view);
            const int row = int(solid.project(view, 32, 32, 32).y());
            int first = -1, last = -1;
            for (int x = 0; x < image.width(); ++x)
                if (image.pixel(x, row) != view.background.rgb()) {
                    first = first < 0 ? x : first;
                    last = x;
                }
            double low = 1e9, high = -1e9;
            for (const double x : {-0.5, 64.5})
                for (const double y : {19.5, 44.5}) {
                    low = std::min(low, solid.project(view, x, y, 32).x());
                    high = std::max(high, solid.project(view, x, y, 32).x());
                }
            const double voxel = std::abs(solid.project(view, 64.5, 32, 32).x() - solid.project(view, -0.5, 32, 32).x()) / 65;
            return first < 0 ? 99.0 : std::max(std::abs(first - low), std::abs(last - high)) / voxel;
        };
        const auto whole = scan::Solid::prepare(v);
        const auto coarse = scan::Solid::prepare(v, 0, 100000);
        QVERIFY(whole->problem().isEmpty() && coarse->problem().isEmpty());
        // Within a voxel at either end; a voxel missing at the far end, with
        // the cell it was in, is more than that.
        QVERIFY2(off(*whole) < 1, qPrintable(QString::number(off(*whole))));
        QVERIFY2(off(*coarse) < 1, qPrintable(QString::number(off(*coarse))));
    }

    void whatIsSmallShowsIn3DToo() {
        const auto solid = scan::Solid::prepare(balls(48, 48, {{24, 24, 24, 15}}));
        scan::View3D view;
        view.size = QSize(480, 480);
        view.highlight = QColor(255, 40, 40);
        view.cut = false;
        view.glass = true;
        const QImage plain = solid->render(view);
        auto red = [](QRgb pixel) { return qRed(pixel) > 150 && qRed(pixel) > qGreen(pixel) + 60; };
        // How many pixels of a picture are in the highlight, and whether
        // the one over a voxel is.
        auto reds = [&](const QImage &image) {
            int count = 0;
            for (int y = 0; y < image.height(); ++y)
                for (int x = 0; x < image.width(); ++x)
                    count += red(image.pixel(x, y));
            return count;
        };
        QCOMPARE(reds(plain), 0);
        // One voxel, a few, a sheet one slice thick and a line one voxel
        // wide, which smoothing would wear away to nothing: each shows,
        // where it is, about as large as it is, and the larger the more.
        struct Thing {
            int from[3], size[3];
        };
        QList<int> shown;
        for (const Thing &thing : {Thing{{24, 24, 24}, {1, 1, 1}}, Thing{{24, 24, 24}, {2, 2, 2}}, Thing{{23, 23, 23}, {3, 3, 3}},
                                   Thing{{18, 18, 24}, {12, 12, 1}}, Thing{{18, 24, 24}, {12, 1, 1}}}) {
            scan::MarkBox box;
            std::copy_n(thing.from, 3, box.from);
            std::copy_n(thing.size, 3, box.size);
            box.mask.fill(1, qsizetype(thing.size[0]) * thing.size[1] * thing.size[2]);
            const auto marked = solid->mark(QList<scan::MarkBox>{box});
            QVERIFY(marked);
            const QImage with = solid->render(view, marked.get());
            const int count = reds(with);
            // A voxel is about seven pixels across in this picture.
            const int voxels = thing.size[0] * thing.size[1] * thing.size[2];
            QVERIFY2(count >= 12 && count <= 49 * 3 * voxels, qPrintable(QString("%1 voxels: %2 pixels").arg(voxels).arg(count)));
            QVERIFY2(red(pixelAt(*solid, view, with, thing.from[0] + (thing.size[0] - 1) / 2.0, thing.from[1] + (thing.size[1] - 1) / 2.0,
                                 thing.from[2] + (thing.size[2] - 1) / 2.0)),
                     qPrintable(QString::number(voxels)));
            shown << count;
        }
        QVERIFY2(shown[0] < shown[1] && shown[1] < shown[2] && shown[4] < shown[3], qPrintable(QString("%1 %2 %3 %4 %5").arg(shown[0]).arg(shown[1]).arg(shown[2]).arg(shown[3]).arg(shown[4])));

        // Two things far apart are each made ready by themselves: a voxel in
        // one corner and one in the other show as the two they are.
        scan::MarkBox one = markedBox(14, 1).first(), other = markedBox(34, 1).first();
        const auto both = solid->mark(QList<scan::MarkBox>{one, other});
        const QImage with = solid->render(view, both.get());
        QVERIFY(red(pixelAt(*solid, view, with, 14, 14, 14)) && red(pixelAt(*solid, view, with, 34, 34, 34)));
        QVERIFY(!red(pixelAt(*solid, view, with, 24, 24, 24)));
        const int each = reds(solid->render(view, solid->mark(QList<scan::MarkBox>{one}).get()));
        QVERIFY2(std::abs(reds(with) - 2 * each) <= each, qPrintable(QString("%1 %2").arg(reds(with)).arg(each)));
    }

    void aScanWithNothingToDrawIn3DSaysSo() {
        scan::View3D view;
        view.size = QSize(64, 48);
        view.background = QColor(1, 2, 3);
        auto blank = [&](const std::shared_ptr<const scan::Solid> &solid) {
            const QImage image = solid->render(view);
            return image.size() == view.size && drawnBox(image, view.background.rgb()).isNull();
        };
        // Air and nothing else.
        const auto air = scan::Solid::prepare(balls(16, 16, {}));
        QCOMPARE(air->problem(), QString("empty"));
        QVERIFY(blank(air));
        // One value throughout.
        auto flat = balls(16, 16, {});
        flat->voxels.fill(7);
        scan::measureRange(*flat);
        QCOMPARE(scan::Solid::prepare(flat)->problem(), QString("empty"));
        // No values at all.
        auto none = balls(16, 16, {});
        none->voxels.fill(qQNaN());
        scan::measureRange(*none);
        QCOMPARE(scan::Solid::prepare(none)->problem(), QString("empty"));
        // A few slices are no volume.
        const auto thin = scan::Solid::prepare(balls(16, 4, {{8, 8, 2, 6}}));
        QCOMPARE(thin->problem(), QString("thin"));
        QVERIFY(blank(thin));
        QVERIFY(!thin->mark(maskOf(thin->volume())));
        // Eight are.
        QCOMPARE(scan::Solid::prepare(balls(16, 8, {{8, 8, 4, 6}}))->problem(), QString());
    }

    void specksInTheAirAreNotDrawnIn3D() {
        // A ball, a speck of noise far from it, and something small but of
        // a size to be a thing, such as a marker on the skin.
        const auto volume = balls(64, 64, {{32, 32, 32, 14}, {8, 8, 56, 1.8}, {54, 54, 10, 5}});
        const auto solid = scan::Solid::prepare(volume);
        scan::View3D view;
        view.size = QSize(320, 320);
        view.cut = false;
        const QImage image = solid->render(view);
        const QRgb air = view.background.rgb();
        QVERIFY(pixelAt(*solid, view, image, 32, 32, 32) != air);
        QVERIFY(pixelAt(*solid, view, image, 54, 54, 10) != air);
        QCOMPARE(pixelAt(*solid, view, image, 8, 8, 56), air);
    }

    void aPictureIn3DCanBeStopped() {
        const auto solid = scan::Solid::prepare(balls(48, 48, {{24, 24, 24, 15}}));
        scan::View3D view;
        std::atomic_bool stop{true};
        QVERIFY(solid->render(view, nullptr, &stop).isNull());
        stop = false;
        QVERIFY(!solid->render(view, nullptr, &stop).isNull());
        // So can making a scan ready, as when its window closes: what comes
        // of it says that it was, and draws nothing.
        stop = true;
        const auto given = scan::Solid::prepare(balls(48, 48, {{24, 24, 24, 15}}), 0, 24000000, &stop);
        QCOMPARE(given->problem(), QString("stopped"));
        QVERIFY(!given->mark(markedBox(20, 4)));
        stop = false;
        QVERIFY(scan::Solid::prepare(balls(48, 48, {{24, 24, 24, 15}}), 0, 24000000, &stop)->problem().isEmpty());
    }

    void the3DPaneDrawsTheNewestViewAndEndsFine() {
        Shown shown(headNifti(64, 64, {0, 0, 0}, "head"));
        QVERIFY(shown.ready());
        auto *view = qobject_cast<SolidItem *>(shown.find("solid.view"));
        QVERIFY(view);
        // Nothing is made ready or drawn for a pane that doesn't show.
        QTest::qWait(50);
        QVERIFY(!view->busy() && view->image().isNull());

        auto fine = [&] { return finePicture(view, shown.backend); };
        shown.backend.setLayout(2);
        QTRY_VERIFY(view->settled());
        // On black, as the slices are, whatever the theme.
        QCOMPARE(view->background(), QColor(Qt::black));
        QCOMPARE(view->image().size(), QSize(int(view->width()), int(view->height())));
        QCOMPARE(view->image(), fine());

        // Turned sixty times at once, as by a quick drag, it draws a few
        // pictures and not sixty: the quick one it had started, a quick one
        // of the last view, and the fine one of that, which it ends on.
        const int before = view->pictures();
        for (int i = 0; i < 60; ++i) {
            view->turnBy(3, 1);
            QVERIFY(!view->settled());
        }
        QTRY_VERIFY(view->settled());
        QVERIFY2(view->pictures() - before <= 3, qPrintable(QString::number(view->pictures() - before)));
        QCOMPARE(view->azimuth(), 35 + 360 - 60 * 3 * 0.4);
        QCOMPARE(view->image(), fine());

        // Turned again while the fine picture of a view is being drawn, as
        // soon as the quick one shows, that fine one is never shown: a quick
        // one of the new view is next, then its fine one.
        const int turned = view->pictures();
        int heard = 0;
        const auto again = connect(view, &SolidItem::imageChanged, this, [&] {
            if (++heard == 1)
                view->turnBy(20, 0);
        });
        view->turnBy(20, 0);
        QTRY_VERIFY(view->settled());
        disconnect(again);
        QCOMPARE(heard, 3);
        QCOMPARE(view->pictures(), turned + 3);
        QCOMPARE(view->azimuth(), 35 + 360 - 60 * 3 * 0.4 - 2 * 20 * 0.4);
        QCOMPARE(view->image(), fine());

        // The cut follows the point, and the faces the brightness.
        const QImage before6 = view->image();
        shown.backend.stepPlane(0, 6);
        QTRY_VERIFY(view->settled());
        QVERIFY(view->image() != before6);
        QCOMPARE(view->image(), fine());
        const QImage dim = view->image();
        shown.backend.brighten(0.2);
        QTRY_VERIFY(view->settled());
        QVERIFY(view->image() != dim);
        QCOMPARE(view->image(), fine());

        // What is marked is drawn too, once it is set.
        view->setCut(false);
        view->setGlass(true);
        QTRY_VERIFY(view->settled());
        const QImage glass = view->image();
        view->setMarks(markedBox(28, 8));
        QVERIFY(!view->settled());
        QTRY_VERIFY(view->settled());
        QVERIFY(view->image() != glass);
        view->setMarks({});
        QTRY_VERIFY(view->settled());
        QCOMPARE(view->image(), glass);
        view->setGlass(false);
        view->setCut(true);

        // Another scan opened while it draws replaces the picture, and no
        // picture of the scan that went is shown again.
        QVERIFY(write(shown.dir.path() + "/other.nii", headNifti(48, 56, {0, 0, 0}, "other")));
        view->turnBy(40, 0);
        shown.backend.openPath(shown.dir.path() + "/other.nii");
        QTRY_COMPARE(shown.backend.fileName(), QString("other.nii"));
        QTRY_VERIFY(view->settled());
        // A new scan opens on the view every scan opens on.
        QCOMPARE(view->azimuth(), 35.0);
        QCOMPARE(view->image(), fine());
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void theScanIn3DIsSavedAsItShows() {
        Shown shown(headNifti(64, 64, {0, 0, 0}, "head"), "head.nii");
        QVERIFY(shown.ready());
        auto *view = qobject_cast<SolidItem *>(shown.find("solid.view"));
        QVERIFY(view);
        // A slice, while a slice shows.
        QTest::keyClick(shown.window, Qt::Key_E);
        QVERIFY2(shown.picker.offered.fileName().startsWith("head-axial-"), qPrintable(shown.picker.offered.fileName()));
        // In 3D it is the scan as it is turned, named for what it is.
        shown.backend.setLayout(2);
        QTRY_VERIFY(view->settled());
        QTest::keyClick(shown.window, Qt::Key_E);
        QCOMPARE(shown.picker.offered.fileName(), QString("head-3d.png"));
        QSignalSpy saved(&shown.backend, &Backend::saved);
        const QString path = shown.dir.path() + "/solid.png";
        emit shown.picker.saveSelected(QUrl::fromLocalFile(path));
        QTRY_COMPARE(saved.size(), 1);
        const QImage written(path);
        QVERIFY(!written.isNull());
        QCOMPARE(written.size(), view->image().size());
        QCOMPARE(written.convertToFormat(QImage::Format_RGB32), view->image().convertToFormat(QImage::Format_RGB32));
        // And a slice again once a slice shows.
        shown.backend.setLayout(0);
        QTest::keyClick(shown.window, Qt::Key_E);
        QVERIFY(shown.picker.offered.fileName().startsWith("head-axial-"));
        emit shown.picker.saveSelected(QUrl::fromLocalFile(shown.dir.path() + "/slice.png"));
        QTRY_COMPARE(saved.size(), 2);
        QVERIFY(QImage(shown.dir.path() + "/slice.png").size() != written.size());
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void the3DPaneKeepsDrawingWhileTheScanTurns() {
        Shown shown(headNifti(64, 64, {0, 0, 0}, "head"));
        QVERIFY(shown.ready());
        auto *view = qobject_cast<SolidItem *>(shown.find("solid.view"));
        QVERIFY(view);
        shown.backend.setLayout(2);
        QTRY_VERIFY(view->settled());

        // Turned a little every millisecond, far more often than a picture
        // can be drawn, as a slow drag turns it: pictures keep coming while
        // it turns, each of a view it has just been at, and none of them
        // the fine one, which waits until it rests.
        const int before = view->pictures();
        int whileTurning = 0, fineOnes = 0;
        QList<double> shownAt;
        QTimer turner;
        turner.setInterval(1);
        connect(&turner, &QTimer::timeout, view, [&] { view->turnBy(1, 0); });
        const auto counting = connect(view, &SolidItem::imageChanged, this, [&] {
            ++whileTurning;
            fineOnes += view->settled();
            shownAt << view->azimuth();
        });
        turner.start();
        QElapsedTimer clock;
        clock.start();
        while (clock.elapsed() < 600)
            QTest::qWait(5);
        turner.stop();
        disconnect(counting);
        QVERIFY2(whileTurning >= 5, qPrintable(QString::number(whileTurning)));
        QCOMPARE(view->pictures() - before, whileTurning);
        QCOMPARE(fineOnes, 0);
        // They came all the while, not only at its end.
        QVERIFY(shownAt.first() != shownAt.last());
        QTRY_VERIFY(view->settled());
        QCOMPARE(view->image(), finePicture(view, shown.backend));

        // So does it when it turns by itself, in a window far larger than
        // a quick picture of it is drawn at.
        shown.window->resize(1600, 1000);
        QTRY_VERIFY(view->settled());
        const int resized = view->pictures();
        view->setSpinning(true);
        clock.restart();
        while (clock.elapsed() < 600)
            QTest::qWait(5);
        const int spun = view->pictures() - resized;
        view->setSpinning(false);
        QVERIFY2(spun >= 3, qPrintable(QString::number(spun)));
        QTRY_VERIFY(view->settled());
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void the3DPaneDrawsTheVolumeThatShows() {
        // A ball, then two, then a volume with no surface to draw.
        auto series = balls(32, 32, {{16, 16, 16, 9}});
        series->voxels += balls(32, 32, {{10, 16, 16, 6}, {23, 16, 16, 6}})->voxels;
        series->voxels += balls(32, 32, {})->voxels;
        series->nt = 3;
        Shown shown(niftiOf(*series));
        QVERIFY(shown.ready());
        auto *view = qobject_cast<SolidItem *>(shown.find("solid.view"));
        QVERIFY(view);
        shown.backend.setLayout(2);
        QTRY_VERIFY(view->settled());
        const QImage first = view->image();
        QCOMPARE(first, finePicture(view, shown.backend));
        shown.backend.setVolume(1);
        QVERIFY(!view->settled());
        QVERIFY(view->picture().isNull());
        QTRY_VERIFY(view->settled());
        QVERIFY(view->image() != first);
        QCOMPARE(view->image(), finePicture(view, shown.backend));
        // A drawing still in flight cannot replace the blank volume either.
        view->turnBy(10, 0);
        shown.backend.setVolume(2);
        QVERIFY(view->picture().isNull());
        QTRY_COMPARE(view->problem(), QString("empty"));
        QVERIFY(view->image().isNull());
        QTest::keyClick(shown.window, Qt::Key_E);
        QVERIFY(shown.picker.offered.isEmpty());
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    // The bar shows the three layouts and a click goes to each, so the
    // scan in 3D can be found without knowing its key.
    void theBarSwitchesBetweenTheLayouts() {
        Shown shown(headNifti(48, 48, {0, 0, 0}, "head"));
        QVERIFY(shown.ready());
        QQuickItem *choices[3];
        for (int layout = 0; layout < 3; ++layout) {
            choices[layout] = shown.find(QString("layout%1").arg(layout));
            QVERIFY(choices[layout]);
            QVERIFY(choices[layout]->isVisible());
        }
        auto click = [&](int layout) {
            QQuickItem *it = choices[layout];
            QTest::mouseClick(shown.window, Qt::LeftButton, {},
                              it->mapToScene(QPointF(it->width() / 2, it->height() / 2)).toPoint());
        };
        QCOMPARE(shown.backend.layout(), 0);
        // The bar is laid out once the scan's last slice number is measured,
        // which moves the pictures along it: they are clicked where they rest.
        QQuickItem *slider = shown.find("slider");
        QVERIFY(slider);
        qreal at = -1;
        QTRY_VERIFY(std::exchange(at, choices[0]->mapToScene(QPointF()).x()) == choices[0]->mapToScene(QPointF()).x() && slider->width() > 0);
        click(1);
        QCOMPARE(shown.backend.layout(), 1);
        click(2);
        QCOMPARE(shown.backend.layout(), 2);
        // A second click there stays, where 4 would go back.
        click(2);
        QCOMPARE(shown.backend.layout(), 2);
        // 4 goes back to where the scan in 3D was reached from.
        QTest::keyClick(shown.window, Qt::Key_4);
        QCOMPARE(shown.backend.layout(), 1);
        click(2);
        click(0);
        QCOMPARE(shown.backend.layout(), 0);
        // They fit the bar of the smallest window, clear of their neighbors.
        shown.window->resize(shown.window->minimumSize());
        QVERIFY(rested(shown.window));
        QQuickItem *position = shown.find("position");
        QVERIFY(position);
        auto scene = [](QQuickItem *it) { return it->mapRectToScene(QRectF(0, 0, it->width(), it->height())); };
        QTRY_VERIFY(scene(choices[0]).left() >= scene(position).right());
        QVERIFY(scene(choices[2]).right() <= shown.window->width());
    }

    void theScanIn3DHasThePlanesBesideIt() {
        Shown shown(headNifti(48, 48, {0, 0, 0}, "head"));
        QVERIFY(shown.ready());
        shown.window->setMinimumSize(QSize(0, 0));
        shown.backend.setLayout(2);
        QQuickItem *solid = shown.find("solid");
        QVERIFY(solid);
        QTRY_VERIFY(solid->isVisible());
        QVERIFY(rested(shown.window));
        QQuickItem *panes[3];
        for (int plane = 0; plane < 3; ++plane) {
            panes[plane] = shown.find(QString("pane%1").arg(plane));
            QVERIFY(panes[plane]);
            QTRY_VERIFY(panes[plane]->isVisible());
        }
        auto scene = [](QQuickItem *it) { return it->mapRectToScene(QRectF(0, 0, it->width(), it->height())); };
        const QString grabs = qEnvironmentVariable("OMARI_GRAB_DIR");
        struct Case {
            QSize size;
            bool beside;
        };
        // In a language that runs right to left too: which side of the
        // patient is where is part of the picture, so the panes stay.
        for (const char *language : {"en", "ar"}) {
            QVERIFY(write(shown.dir.path() + "/language", QByteArray(language) + "\n"));
            QTRY_COMPARE(shown.translator.language(), QString(language));
            for (const Case &c : {Case{{720, 600}, true}, Case{{960, 720}, true}, Case{{1400, 900}, true}, Case{{760, 1000}, false}, Case{{561, 583}, true}}) {
                const QString where = QString("%1, %2x%3: ").arg(language).arg(c.size.width()).arg(c.size.height());
                shown.window->resize(c.size);
                QTRY_COMPARE(shown.window->size(), c.size);
                QTRY_COMPARE(scene(shown.find("stage")).width(), double(c.size.width()));
                QTest::qWait(50);
                const QRectF stage = scene(shown.find("stage"));
                const QRectF big = scene(solid);
                // Axial, coronal, sagittal, as the bar names them.
                const QRectF small[3] = {scene(panes[0]), scene(panes[1]), scene(panes[2])};
                QVERIFY2(big.topLeft() == stage.topLeft(), qPrintable(where));
                for (int i = 0; i < 3; ++i) {
                    QVERIFY2(!panes[i]->property("large").toBool(), qPrintable(where));
                    QVERIFY2(big.width() * big.height() > 3.5 * small[i].width() * small[i].height(), qPrintable(where + "the 3D pane is not large"));
                    QVERIFY2(std::abs(small[i].width() - small[0].width()) < 1 && std::abs(small[i].height() - small[0].height()) < 1, qPrintable(where));
                    QVERIFY2(stage.adjusted(-0.5, -0.5, 0.5, 0.5).contains(small[i]), qPrintable(where + "a pane leaves the stage"));
                    const QRectF both = big.intersected(small[i]);
                    QVERIFY2(both.width() < 0.5 || both.height() < 0.5, qPrintable(where + "a pane is under the 3D pane"));
                    if (i > 0 && c.beside)
                        QVERIFY2(small[i].top() > small[i - 1].bottom() && std::abs(small[i].left() - small[0].left()) < 1, qPrintable(where + "out of order"));
                    else if (i > 0)
                        QVERIFY2(small[i].left() > small[i - 1].right() && std::abs(small[i].top() - small[0].top()) < 1, qPrintable(where + "out of order"));
                    // Each says which plane it is, inside itself.
                    QQuickItem *caption = shown.find(QString("pane%1.caption").arg(i));
                    QVERIFY2(caption->isVisible() && scene(panes[i]).adjusted(-0.5, -0.5, 0.5, 0.5).contains(scene(caption)), qPrintable(where + "a caption leaves its pane"));
                }
                if (c.beside)
                    QVERIFY2(small[0].left() > big.right() && std::abs(big.bottom() - stage.bottom()) < 1 && std::abs(small[2].bottom() - stage.bottom()) < 1, qPrintable(where));
                else
                    QVERIFY2(small[0].top() > big.bottom() && std::abs(big.right() - stage.right()) < 1 && std::abs(small[2].right() - stage.right()) < 1, qPrintable(where));
                // What is said of the scan is over the 3D pane.
                QVERIFY2(big.adjusted(-0.5, -0.5, 0.5, 0.5).contains(scene(shown.find("aboutPlate"))), qPrintable(where));
                if (!grabs.isEmpty()) {
                    auto *view = qobject_cast<SolidItem *>(shown.find("solid.view"));
                    QTRY_VERIFY(view->settled());
                    QTest::qWait(50);
                    shown.window->grabWindow().save(QString("%1/solid-%2-%3x%4.png").arg(grabs, language).arg(c.size.width()).arg(c.size.height()));
                }
            }
            // The letters of the sides are in the corner that what is said of
            // the voxel under the pointer leaves free.
            auto *view = qobject_cast<SolidItem *>(shown.find("solid.view"));
            const QVariantList sides = view->sides();
            QCOMPARE(sides.size(), 6);
            const bool rightToLeft = QByteArray(language) == "ar";
            for (const QVariant &side : sides) {
                const double x = side.toMap().value("x").toDouble(), y = side.toMap().value("y").toDouble();
                QVERIFY2(rightToLeft ? x < view->width() / 3 : x > view->width() * 2 / 3, qPrintable(QString(language)));
                QVERIFY(y > view->height() / 2 && y < view->height());
            }
        }
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void theSidesOfThePatientAreMarkedIn3D() {
        Shown shown(nifti(true));
        QVERIFY(shown.ready());
        shown.backend.setLayout(2);
        auto *view = qobject_cast<SolidItem *>(shown.find("solid.view"));
        QVERIFY(view);
        auto side = [&](const QString &letter) {
            for (const QVariant &mark : view->sides())
                if (mark.toMap().value("letter").toString() == letter)
                    return mark.toMap();
            return QVariantMap();
        };
        // Facing the patient: their left on the right, the head up, and
        // the front towards the eye.
        view->lookFrom(0, 0);
        QCOMPARE(view->sides().size(), 6);
        QVERIFY(side("L").value("x").toDouble() > side("R").value("x").toDouble() + 20);
        QVERIFY(side("S").value("y").toDouble() < side("I").value("y").toDouble() - 20);
        QVERIFY(side("A").value("near").toDouble() > 0.99 && side("P").value("near").toDouble() < -0.99);
        // They turn with the scan: from the patient's left, the front is on
        // the left.
        view->lookFrom(90, 0);
        QVERIFY(side("A").value("x").toDouble() < side("P").value("x").toDouble() - 20);
        QVERIFY(side("L").value("near").toDouble() > 0.99);

        // A scan that doesn't say how it lies has no sides to mark.
        QVERIFY(write(shown.dir.path() + "/plain.nii", nifti(false)));
        shown.backend.openPath(shown.dir.path() + "/plain.nii");
        QTRY_COMPARE(shown.backend.fileName(), QString("plain.nii"));
        QVERIFY(view->sides().isEmpty());
    }

    void keysTurnCutAndSpinTheScanIn3D() {
        Shown shown(headNifti(48, 48, {0, 0, 0}, "head"));
        QVERIFY(shown.ready());
        auto *view = qobject_cast<SolidItem *>(shown.find("solid.view"));
        QQuickItem *solid = shown.find("solid");
        QVERIFY(view && solid);
        auto hint = [&] { return plain(shown.window->property("hint").toString()); };

        // 4 goes to the scan in 3D, saying once what a drag does there, and
        // back to the layout it came from.
        QTest::keyClick(shown.window, Qt::Key_4);
        QCOMPARE(shown.backend.layout(), 2);
        QTRY_VERIFY(solid->isVisible());
        QCOMPARE(hint(), QString("Drag to turn, the wheel zooms, a click in a plane moves the cut"));
        QTest::keyClick(shown.window, Qt::Key_4);
        QCOMPARE(shown.backend.layout(), 0);
        QTest::keyClick(shown.window, Qt::Key_V);
        QCOMPARE(shown.backend.layout(), 1);
        QTest::keyClick(shown.window, Qt::Key_4);
        QCOMPARE(shown.backend.layout(), 2);
        QTest::keyClick(shown.window, Qt::Key_4);
        QCOMPARE(shown.backend.layout(), 1);
        QTest::keyClick(shown.window, Qt::Key_4);
        QTRY_VERIFY(view->settled());

        // 1, 2 and 3 choose the plane the slice keys act on, whose title
        // says so, and stepping its slices moves the cut.
        QTest::keyClick(shown.window, Qt::Key_2);
        QCOMPARE(shown.backend.plane(), 1);
        QCOMPARE(shown.backend.layout(), 2);
        QVERIFY(shown.find("pane1")->property("current").toBool() && !shown.find("pane0")->property("current").toBool());
        QVERIFY(shown.find("pane1.title")->property("color").value<QColor>() != shown.find("pane0.title")->property("color").value<QColor>());
        const QImage before = view->image();
        const int y = shown.backend.pointY();
        QTest::keyClick(shown.window, Qt::Key_Up);
        QCOMPARE(shown.backend.pointY(), y + 1);
        QTRY_VERIFY(view->settled());
        QVERIFY(view->image() != before);

        // X closes the cut and opens it, and the crosshair in the planes,
        // which is where the cut is, goes with it. Shift+X is the shell.
        QVERIFY(view->cut() && !view->glass());
        QVERIFY(shown.find("pane0.view")->property("crosshairVisible").toBool());
        QCOMPARE(shown.text("solidStyle"), QString());
        QTest::keyClick(shown.window, Qt::Key_X);
        QVERIFY(!view->cut());
        QVERIFY(!shown.find("pane0.view")->property("crosshairVisible").toBool());
        QCOMPARE(shown.text("solidStyle"), QString("Whole, not cut open"));
        QTest::keyClick(shown.window, Qt::Key_X, Qt::ShiftModifier);
        QVERIFY(view->glass() && !view->cut());
        QCOMPARE(shown.text("solidStyle"), QString("See-through"));
        QTest::keyClick(shown.window, Qt::Key_X);
        QVERIFY(view->cut());
        QCOMPARE(shown.text("solidStyle"), QString("See-through, cut open"));
        QTest::keyClick(shown.window, Qt::Key_X, Qt::ShiftModifier);
        QVERIFY(!view->glass());
        // With the three planes X is still the crosshair's, and leaves the cut.
        QVERIFY(shown.window->property("crosshair").toBool());

        // With a second scan open, the corner says that only the first is here.
        QCOMPARE(shown.text("firstOnly"), QString());
        QVERIFY(write(shown.dir.path() + "/second.nii", headNifti(48, 48, {0, 0, 0}, "second")));
        shown.backend.openSecondPath(shown.dir.path() + "/second.nii");
        QTRY_VERIFY(shown.backend.secondLoaded());
        QTRY_COMPARE(shown.text("firstOnly"), QString("The 3D view shows the first scan"));
        shown.backend.closeSecond();
        QTRY_COMPARE(shown.text("firstOnly"), QString());
        QTRY_VERIFY(view->settled());

        // Space turns it slowly, around the head-foot axis only, and pauses;
        // it doesn't play through the slices here.
        const double azimuth = view->azimuth(), elevation = view->elevation();
        QTest::keyClick(shown.window, Qt::Key_Space);
        QVERIFY(view->spinning());
        QVERIFY(!shown.window->property("playing").toBool());
        QTRY_VERIFY(std::abs(view->azimuth() - azimuth) > 2);
        QCOMPARE(view->elevation(), elevation);
        QCOMPARE(shown.backend.pointY(), y + 1);
        QTest::keyClick(shown.window, Qt::Key_Space);
        QVERIFY(!view->spinning());
        const double paused = view->azimuth();
        QTest::qWait(80);
        QCOMPARE(view->azimuth(), paused);
        QTRY_VERIFY(view->settled());
        // Leaving stops it, so it isn't still turning on the way back.
        QTest::keyClick(shown.window, Qt::Key_Space);
        QVERIFY(view->spinning());
        QTest::keyClick(shown.window, Qt::Key_V);
        QCOMPARE(shown.backend.layout(), 1);
        QVERIFY(!view->spinning());
        QTest::keyClick(shown.window, Qt::Key_4);
        QVERIFY(!view->spinning());

        // A drag turns it: across around the head-foot axis, up and down
        // to tilt, never over the top. Once the pane is where it rests: on
        // its way there it is drawn smaller, and a drag over it counts less.
        QVERIFY(rested(shown.window));
        view->resetView();
        const QPoint middle = solid->mapToScene(QPointF(solid->width() / 2, solid->height() / 2)).toPoint();
        QTest::mousePress(shown.window, Qt::LeftButton, {}, middle);
        QTest::mouseMove(shown.window, middle + QPoint(50, 0));
        QCOMPARE(view->azimuth(), 35 - 50 * 0.4);
        QCOMPARE(view->elevation(), 15.0);
        QTest::mouseMove(shown.window, middle + QPoint(50, 25));
        QCOMPARE(view->elevation(), 15 + 25 * 0.4);
        QTest::mouseMove(shown.window, middle + QPoint(50, 2000));
        QCOMPARE(view->elevation(), 85.0);
        QTest::mouseMove(shown.window, middle + QPoint(50, -4000));
        QCOMPARE(view->elevation(), -85.0);
        // With Shift it changes brightness and contrast, as over a plane.
        const double level = shown.backend.windowLevel();
        const double turned = view->azimuth();
        QTest::mouseMove(shown.window, middle + QPoint(50, -4040), -1);
        QTest::mouseRelease(shown.window, Qt::LeftButton, {}, middle + QPoint(50, -4040));
        QTest::mousePress(shown.window, Qt::LeftButton, Qt::ShiftModifier, middle);
        QTest::mouseMove(shown.window, middle + QPoint(0, -40));
        {
            QMouseEvent move(QEvent::MouseMove, middle + QPoint(0, -80), shown.window->mapToGlobal(middle + QPoint(0, -80)), Qt::NoButton, Qt::LeftButton, Qt::ShiftModifier);
            QCoreApplication::sendEvent(shown.window, &move);
        }
        QTest::mouseRelease(shown.window, Qt::LeftButton, Qt::ShiftModifier, middle + QPoint(0, -80));
        QVERIFY(shown.backend.windowLevel() < level);
        QCOMPARE(view->azimuth(), turned);

        // The wheel zooms, which the corner then says, and a double click
        // goes back to the view it opened with. + and 0 do the same.
        shown.turn(QPoint(0, 0));
        const QPointF at = middle;
        QWheelEvent wheel(at, shown.window->mapToGlobal(at), QPoint(), QPoint(0, 240), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(shown.window, &wheel);
        QCOMPARE(view->zoom(), 1.25 * 1.25);
        QTRY_COMPARE(shown.text("zoom"), QString("Zoom 156%"));
        QTest::mouseDClick(shown.window, Qt::LeftButton, {}, middle);
        QCOMPARE(view->zoom(), 1.0);
        QCOMPARE(view->azimuth(), 35.0);
        QCOMPARE(view->elevation(), 15.0);
        QTest::keyClick(shown.window, Qt::Key_Plus);
        QCOMPARE(view->zoom(), 1.25);
        QTest::keyClick(shown.window, Qt::Key_Left, Qt::ShiftModifier);
        QVERIFY(view->azimuth() != 35.0);
        QTest::keyClick(shown.window, Qt::Key_0);
        QCOMPARE(view->zoom(), 1.0);
        QCOMPARE(view->azimuth(), 35.0);
        QTRY_VERIFY(view->settled());
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void aScanTooThinFor3DSaysSoInItsPane() {
        // Two slices are no volume: 4 still goes there and back.
        Shown shown(nifti(true));
        QVERIFY(shown.ready());
        auto *view = qobject_cast<SolidItem *>(shown.find("solid.view"));
        QVERIFY(view);
        QTest::keyClick(shown.window, Qt::Key_4);
        QCOMPARE(shown.backend.layout(), 2);
        QTRY_COMPARE(shown.text("solid.problem"), QString("This scan is too thin to show in 3D."));
        QVERIFY(view->image().isNull());
        // The planes beside it are there as ever.
        QVERIFY(shown.find("pane0.view")->isVisible());
        QTest::keyClick(shown.window, Qt::Key_X);
        QTest::keyClick(shown.window, Qt::Key_Space);
        QTest::keyClick(shown.window, Qt::Key_4);
        QCOMPARE(shown.backend.layout(), 0);

        // A scan with nothing in it says that.
        QVERIFY(write(shown.dir.path() + "/air.nii", niftiOf(*balls(16, 16, {}))));
        shown.backend.openPath(shown.dir.path() + "/air.nii");
        QTRY_COMPARE(shown.backend.fileName(), QString("air.nii"));
        QTest::keyClick(shown.window, Qt::Key_4);
        QTRY_COMPARE(shown.text("solid.problem"), QString("There is nothing in this scan to show in 3D."));
        // And one with something in it draws it, with nothing said.
        QVERIFY(write(shown.dir.path() + "/ball.nii", niftiOf(*balls(16, 16, {{8, 8, 8, 5}}))));
        shown.backend.openPath(shown.dir.path() + "/ball.nii");
        QTRY_COMPARE(shown.backend.fileName(), QString("ball.nii"));
        QTRY_VERIFY(view->settled());
        QCOMPARE(shown.text("solid.problem"), QString());
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void theShortcutsKnowTheScanIn3D() {
        Shown shown(headNifti(48, 48, {0, 0, 0}, "head"));
        QVERIFY(shown.ready());
        auto *help = shown.window->findChild<QObject *>("help");
        QVERIFY(help);
        auto *content = help->property("contentItem").value<QQuickItem *>();
        std::function<QQuickItem *(QQuickItem *, const QString &)> saying = [&](QQuickItem *from, const QString &text) -> QQuickItem * {
            for (auto *child : from->childItems()) {
                if (plain(child->property("text").toString()) == text)
                    return child;
                if (auto *hit = saying(child, text))
                    return hit;
            }
            return nullptr;
        };
        auto shows = [&](const QString &text) {
            QQuickItem *row = saying(content, text);
            return row && row->isVisible();
        };
        auto open = [&] {
            openHelp(shown.window);
            return QTest::qWaitFor([&] { return help->property("opened").toBool(); }, 2000);
        };
        auto closed = [&] { return QTest::qWaitFor([&] { return !help->property("visible").toBool(); }, 2000); };
        auto type = [&](const QString &text) {
            for (const QChar c : text)
                QTest::keyClick(shown.window, c.toLatin1());
        };

        // From a plane, the sheet says how to get there, and Enter goes.
        QVERIFY(open());
        QVERIFY(shows("The scan in 3D, and back"));
        QVERIFY(shows("Play through the slices, or pause") && !shows("Turn the scan slowly, or pause"));
        QVERIFY(!shows("Cut open or whole, solid or see-through"));
        type("3d");
        QVERIFY(shows("The scan in 3D, and back") && !shows("Quit"));
        QTest::keyClick(shown.window, Qt::Key_Return);
        QVERIFY(closed());
        QTRY_COMPARE(shown.backend.layout(), 2);

        // There, its rows are true of the scan in 3D.
        QVERIFY(open());
        QVERIFY(shows("Cut open or whole, solid or see-through") && !shows("Hide or show the crosshair"));
        QVERIFY(shows("Turn the scan slowly, or pause") && !shows("Play through the slices, or pause"));
        QVERIFY(shows("Turn the scan (or drag)") && !shows("Move a zoomed slice (or drag with the right button)"));
        QVERIFY(shows("Zoom in, zoom out, the opening view (or the wheel, and a double click)"));
        // A drag turns the scan, so brightness takes Shift, as with the planes.
        QVERIFY(shows("Shift+drag"));
        type("cut open");
        QTest::keyClick(shown.window, Qt::Key_Return);
        QVERIFY(closed());
        auto *view = qobject_cast<SolidItem *>(shown.find("solid.view"));
        QTRY_VERIFY(!view->cut());
        QVERIFY(open());
        type("slowly");
        QTest::keyClick(shown.window, Qt::Key_Return);
        QVERIFY(closed());
        QTRY_VERIFY(view->spinning());
        QVERIFY(open());
        type("3d");
        QTest::keyClick(shown.window, Qt::Key_Return);
        QVERIFY(closed());
        QTRY_COMPARE(shown.backend.layout(), 0);
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void aPictureIn3DFromTheTerminal() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/head.nii", headNifti(48, 48, {0, 0, 0}, "head")));
        QVERIFY(write(dir.path() + "/thin.nii", nifti(true)));
        const QString omari = QCoreApplication::applicationDirPath() + "/omari";
        // No display at all, as on a server or in an agent's shell.
        QProcessEnvironment bare = QProcessEnvironment::systemEnvironment();
        for (const char *name : {"DISPLAY", "WAYLAND_DISPLAY", "QT_QPA_PLATFORM"})
            bare.remove(name);
        auto run = [&](const QStringList &arguments, QByteArray *out, QByteArray *errors = nullptr) {
            QProcess process;
            process.setProcessEnvironment(bare);
            process.start(omari, arguments);
            if (!process.waitForFinished(30000))
                return -1;
            *out = process.readAllStandardOutput();
            if (errors)
                *errors = process.readAllStandardError();
            return process.exitStatus() == QProcess::NormalExit ? process.exitCode() : -1;
        };
        QByteArray out, errors;
        const QString head = dir.path() + "/head.nii";
        QCOMPARE(run({"render", head, dir.path() + "/cut.png", "--size", "200x160", "--json"}, &out, &errors), 0);
        const QJsonObject cut = QJsonDocument::fromJson(out).object();
        QCOMPARE(cut["width"].toInt(), 200);
        QCOMPARE(cut["style"].toString(), QString("cut"));
        QCOMPARE(cut["azimuth"].toDouble(), 35.0);
        QCOMPARE(cut["point"].toArray(), QJsonArray({25.0, 25.0, 25.0}));
        const QImage picture(dir.path() + "/cut.png");
        QCOMPARE(picture.size(), QSize(200, 160));
        // The head is in it, on black.
        QCOMPARE(picture.pixel(0, 0), qRgb(0, 0, 0));
        QVERIFY(drawnBox(picture, qRgb(0, 0, 0)).height() > 80);
        // It is the picture the window draws of the same view.
        scan::View3D view;
        view.size = QSize(200, 160);
        const LoadResult read = loadScan(head);
        view.point[0] = view.point[1] = view.point[2] = 24;
        view.width = read.volume->high - read.volume->low;
        view.level = (read.volume->high + read.volume->low) / 2.0;
        QCOMPARE(picture.convertToFormat(QImage::Format_RGB32), scan::Solid::prepare(read.volume)->render(view));

        // Every option changes the picture.
        auto differs = [&](const QStringList &options) {
            if (run(QStringList{"render", head, dir.path() + "/other.png", "--size", "200x160"} + options, &out, &errors) != 0)
                return false;
            return QImage(dir.path() + "/other.png") != picture;
        };
        QVERIFY(differs({"--azimuth", "120"}));
        QVERIFY(differs({"--elevation", "-30"}));
        QVERIFY(differs({"--zoom", "2"}));
        QVERIFY(differs({"--style", "whole"}));
        QVERIFY(differs({"--style", "see-through"}));
        QVERIFY(differs({"--style", "cut-see-through"}));
        QVERIFY(differs({"--point", "30,20,28"}));
        QVERIFY(differs({"--window", "100", "--level", "200"}));
        QVERIFY(differs({"--background", "#ffffff"}));
        // A scan on the same grid marks what it holds above zero.
        QVERIFY(write(dir.path() + "/mark.nii", headNifti(48, 48, {0, 0, 0}, "mark")));
        QCOMPARE(run({"render", head, dir.path() + "/marked.png", "--size", "200x160", "--style", "see-through", "--mark", dir.path() + "/mark.nii", "--highlight", "#ff0000", "--json"}, &out, &errors), 0);
        QVERIFY(QJsonDocument::fromJson(out).object()["marked_voxels"].toDouble() > 1000);
        const QImage marked(dir.path() + "/marked.png");
        QVERIFY(qRed(marked.pixel(100, 80)) > qGreen(marked.pixel(100, 80)) + 60);

        // What is marked is what is above zero, whatever it is there: a map
        // of likelihoods below a half, or a label of 4, marks the voxels a
        // one would, also where the two grids lie half a voxel apart.
        auto cube = [&](const QString &name, float value, float shift) {
            Volume v;
            v.nx = v.ny = v.nz = 48, v.nt = 1;
            v.voxels.fill(0, 48 * 48 * 48);
            for (int z = 20; z < 26; ++z)
                for (int y = 20; y < 26; ++y)
                    for (int x = 20; x < 26; ++x)
                        v.voxels[(z * 48 + y) * 48 + x] = value;
            QByteArray bytes = niftiOf(v);
            const float rows[3][4] = {{-1, 0, 0, shift}, {0, -1, 0, 0}, {0, 0, 1, 0}};
            putSform(bytes, rows);
            return write(dir.path() + "/" + name, bytes);
        };
        for (const float shift : {0.0f, 0.45f})
            for (const float value : {1.0f, 0.4f, 4.0f, 1000.0f}) {
                QVERIFY(cube("cube.nii", value, shift));
                QVERIFY2(run({"render", head, dir.path() + "/cube.png", "--size", "120x120", "--mark", dir.path() + "/cube.nii", "--json"}, &out, &errors) == 0,
                         errors.constData());
                QVERIFY2(QJsonDocument::fromJson(out).object()["marked_voxels"].toInt() == 216,
                         qPrintable(QString("%1 at %2: %3").arg(value).arg(shift).arg(QString::fromUtf8(out))));
            }
        // A sheet one voxel thick, lying exactly between two layers of the
        // scan's voxels, covers half of each and most of none: nothing is
        // marked, and what is said is that, not that the mask is empty.
        {
            Volume v;
            v.nx = v.ny = v.nz = 48, v.nt = 1;
            v.voxels.fill(0, 48 * 48 * 48);
            for (int z = 20; z < 26; ++z)
                for (int y = 20; y < 26; ++y)
                    v.voxels[(z * 48 + y) * 48 + 22] = 1;
            QByteArray bytes = niftiOf(v);
            const float rows[3][4] = {{-1, 0, 0, 0.5f}, {0, -1, 0, 0}, {0, 0, 1, 0}};
            putSform(bytes, rows);
            QVERIFY(write(dir.path() + "/sheet.nii", bytes));
            QCOMPARE(run({"render", head, dir.path() + "/sheet.png", "--mark", dir.path() + "/sheet.nii"}, &out, &errors), 1);
            QVERIFY2(errors.contains("less than half of any voxel") && !errors.contains("Nothing in"), errors.constData());
            QVERIFY(!QFile::exists(dir.path() + "/sheet.png"));
        }
        // Below zero is not above it.
        QVERIFY(cube("cube.nii", -1, 0));
        QCOMPARE(run({"render", head, dir.path() + "/cube.png", "--mark", dir.path() + "/cube.nii"}, &out, &errors), 1);
        QVERIFY2(errors.contains("above zero"), errors.constData());

        // What can't be drawn exits 1 and says why, and writes nothing.
        QCOMPARE(run({"render", dir.path() + "/thin.nii", dir.path() + "/no.png"}, &out, &errors), 1);
        QVERIFY2(errors.contains("too thin"), errors.constData());
        QCOMPARE(run({"render", head, dir.path() + "/no.png", "--style", "x-ray"}, &out, &errors), 1);
        QVERIFY2(errors.contains("--style is"), errors.constData());
        QCOMPARE(run({"render", head, dir.path() + "/no.png", "--point", "99,1,1"}, &out, &errors), 1);
        QVERIFY2(errors.contains("--point is within"), errors.constData());
        QCOMPARE(run({"render", head, dir.path() + "/no.png", "--elevation", "120"}, &out, &errors), 1);
        QCOMPARE(run({"render", head, dir.path() + "/no.png", "--size", "big"}, &out, &errors), 1);
        QCOMPARE(run({"render", head}, &out, &errors), 1);
        QVERIFY(!QFile::exists(dir.path() + "/no.png"));
        // The skill and the summary tell an agent of it.
        QCOMPARE(run({"skill"}, &out), 0);
        QVERIFY(out.contains("omari render"));
        QCOMPARE(run({"help"}, &out), 0);
        QVERIFY(out.contains("render <scan> <output.png>"));
    }

    // When the layout changes, or another plane becomes the large one, the
    // panes glide to their places: nothing jumps as the key is pressed, on
    // the way each pane is between where it was and where it belongs, and
    // it ends exactly where the layout puts it without a glide, with every
    // slice fitted or placed as it is there. The scan in 3D fades in and out
    // and is drawn once, at the size it rests at.
    void theLayoutGlides_data() {
        QTest::addColumn<QString>("language");
        QTest::addColumn<QSize>("size");
        QTest::newRow("wide") << "en" << QSize(900, 700);
        // The small panes go below the large one in a tall window.
        QTest::newRow("tall") << "en" << QSize(640, 900);
        // Right to left the panes stay as they are and the plates of text
        // are in the other corners; they go along as the panes glide.
        QTest::newRow("right to left") << "ar" << QSize(900, 700);
    }
    void theLayoutGlides() {
        QFETCH(QString, language);
        QFETCH(QSize, size);
        Shown shown(nifti(true));
        QVERIFY(shown.ready());
        if (language != "en") {
            QVERIFY(write(shown.dir.path() + "/language", language.toUtf8() + "\n"));
            QTRY_COMPARE(shown.translator.language(), language);
        }
        shown.window->resize(size);
        QTRY_COMPARE(shown.window->size(), size);
        QTRY_COMPARE(shown.find("view")->width(), double(size.width()));
        QVERIFY(shown.window->property("glides").toBool());
        const QStringList names{"pane0", "pane1", "pane2", "solid", "aboutPlate"};
        auto gliding = [&] { return shown.window->property("gliding").toBool(); };
        auto rect = [&](const QString &name) {
            QQuickItem *it = shown.find(name);
            return QRectF(it->x(), it->y(), it->width(), it->height());
        };
        // Everything that is to end as it does without a glide: where each
        // pane and the first plate of text is, whether it shows, and how
        // each slice is fitted.
        auto state = [&] {
            QVariantList all;
            for (const QString &name : names)
                all << rect(name) << shown.find(name)->isVisible() << shown.find(name)->opacity();
            for (const QString &name : {QString("pane0.view"), QString("pane1.view"), QString("pane2.view"), QString("view")}) {
                QQuickItem *view = shown.find(name);
                all << view->property("fitted") << view->property("zoom") << view->property("offset") << view->property("margin")
                    << QSizeF(view->width(), view->height());
            }
            all << rect("solid.view") << shown.find("solid.view")->scale();
            return all;
        };
        const QList<Qt::Key> keys{Qt::Key_V, Qt::Key_2, Qt::Key_Tab, Qt::Key_1, Qt::Key_4, Qt::Key_3, Qt::Key_4, Qt::Key_V, Qt::Key_4, Qt::Key_4};

        // Where each key puts things without a glide. The large pane is
        // zoomed and moved, so that a slice that isn't fitted is among them.
        shown.window->setProperty("glides", false);
        QList<QVariantList> rests;
        int glided = 0, caught = 0;
        auto walk = [&](bool glides) {
            for (int step = 0; step < keys.size(); ++step) {
                QList<QRectF> before;
                for (const QString &name : names)
                    before << rect(name);
                const int layout = shown.backend.layout(), plane = shown.backend.plane();
                QTest::keyClick(shown.window, keys[step]);
                // What a layout says of itself the first time would make
                // the plate taller on one walk than on the other.
                shown.window->setProperty("hint", QString());
                const bool moves = shown.backend.layout() != layout || (shown.backend.layout() == 1 && shown.backend.plane() != plane);
                if (!glides) {
                    // The panes are in place at once; a plate of text
                    // takes its height when the window next draws.
                    QVERIFY(!gliding());
                    const QVariantList atOnce = state();
                    QTest::qWait(60);
                    rests << state();
                    for (int i = 0; i < 4 * 3; ++i)
                        QCOMPARE(atOnce[i], rests.last()[i]);
                } else {
                    // On the way, each pane is as far from where it was to
                    // where it belongs as the glide has come, to the pixel:
                    // so it starts where it was, and nowhere does it jump.
                    // From and to one plane alone, where the three don't
                    // show, that plane's pane starts and ends as all of the
                    // stage, where the single pane is, and so does the scan
                    // in 3D; the other panes come from and go beyond the edge.
                    const bool fromAlone = layout == 0, toAlone = shown.backend.layout() == 0;
                    QCOMPARE(gliding(), moves);
                    QList<std::pair<double, QList<QRectF>>> seen;
                    while (gliding()) {
                        QList<QRectF> now;
                        const double glide = shown.window->property("glide").toDouble();
                        for (const QString &name : names)
                            now << rect(name);
                        seen << std::pair{glide, now};
                        // The grid shows all the way, also to one plane alone.
                        QVERIFY(shown.find("pane0")->isVisible() && !shown.find("view")->isVisible());
                        QTest::qWait(4);
                    }
                    QCOMPARE(shown.window->property("glide").toDouble(), 1.0);
                    const QRectF whole(0, 0, shown.find("view")->width(), shown.find("view")->height());
                    bool moved = false;
                    for (const auto &sample : seen) {
                        const double glide = sample.first;
                        const QList<QRectF> &now = sample.second;
                        moved = moved || (glide > 0.05 && glide < 0.95);
                        // The first plate of text stays in its corner of the
                        // large pane's place, which the scan in 3D keeps.
                        QVERIFY2(now[4].top() == 6 && now[4].width() > 0 && now[4].width() < now[3].width() / 2
                                 && std::abs(language == "ar" ? now[4].right() - (now[3].width() - 6) : now[4].left() - 6) < 0.01,
                                 qPrintable(QString("the plate strayed at step %1, %2 of the way").arg(step).arg(glide)));
                        for (int i = 0; i < 4; ++i) {
                            if ((fromAlone || toAlone) && i != shown.backend.plane() && i != 3)
                                continue;
                            const QRectF from = fromAlone ? whole : before[i], to = toAlone ? whole : rect(names[i]), at = now[i];
                            auto near = [&](double value, double start, double end) { return std::abs(value - (start + (end - start) * glide)) <= 1; };
                            QVERIFY2(near(at.x(), from.x(), to.x()) && near(at.y(), from.y(), to.y())
                                     && near(at.width(), from.width(), to.width()) && near(at.height(), from.height(), to.height()),
                                     qPrintable(QString("%1 strayed at step %2, %3 of the way").arg(names[i]).arg(step).arg(glide)));
                        }
                    }
                    if (moves)
                        ++glided;
                    if (moves && moved)
                        ++caught;
                    QTest::qWait(60);
                    const QVariantList rested = state();
                    QCOMPARE(rested.size(), rests[step].size());
                    // A zoomed slice's shift is scaled with its pane at
                    // every step of the way, so it is the same to within
                    // what that rounds to, far below anything seen.
                    auto same = [](const QVariant &one, const QVariant &other) {
                        if (one.metaType() == QMetaType::fromType<QPointF>())
                            return (one.toPointF() - other.toPointF()).manhattanLength() < 1e-6;
                        return one == other;
                    };
                    for (int i = 0; i < rested.size(); ++i)
                        QVERIFY2(same(rested[i], rests[step][i]), qPrintable(QString("step %1, item %2: %3 for %4").arg(step).arg(i)
                                 .arg(QDebug::toString(rested[i]), QDebug::toString(rests[step][i]))));
                }
                if (step == 0) {
                    QTest::keyClick(shown.window, Qt::Key_Plus);
                    QTest::keyClick(shown.window, Qt::Key_Plus);
                    QTest::keyClick(shown.window, Qt::Key_Left, Qt::ShiftModifier);
                    QTest::keyClick(shown.window, Qt::Key_Up, Qt::ShiftModifier);
                    QVERIFY(!shown.find("pane0.view")->property("fitted").toBool());
                }
            }
            // Back as it began: one plane, the first, fitted.
            QCOMPARE(shown.backend.layout(), 0);
            QTest::keyClick(shown.window, Qt::Key_1);
            for (int plane = 0; plane < 3; ++plane)
                QMetaObject::invokeMethod(shown.find(QString("pane%1").arg(plane)), "resetZoom");
        };
        walk(false);
        QVERIFY(!QTest::currentTestFailed());
        QCOMPARE(rests.size(), keys.size());
        shown.window->setProperty("glides", true);
        walk(true);
        QVERIFY(!QTest::currentTestFailed());
        // Every key but 3 beside the scan in 3D, where no pane moves, glided,
        // and a pane was caught on its way in nearly all: a frame may take
        // long on a busy machine, never most of them.
        QCOMPARE(glided, int(keys.size()) - 1);
        QVERIFY2(caught >= glided - 3, qPrintable(QString::number(caught)));
        // The plates of text are in the other corners right to left.
        const QRectF about = rect("aboutPlate"), pane = QRectF(0, 0, shown.find("view")->width(), shown.find("view")->height());
        QCOMPARE(about.center().x() > pane.center().x(), language == "ar");
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    // Resizing the window is as immediate as ever: the panes are where the
    // layout puts them at every size, and nothing glides. Nor does anything
    // when a scan opens over another, though the first plane is large again.
    void onlyTheLayoutGlides() {
        Shown shown(nifti(true));
        QVERIFY(shown.ready());
        shown.window->resize(900, 700);
        QTRY_COMPARE(shown.window->size(), QSize(900, 700));
        QQuickItem *stage = shown.find("stage");
        QQuickItem *large = shown.find("pane2");
        QTest::keyClick(shown.window, Qt::Key_V);
        QTest::keyClick(shown.window, Qt::Key_3);
        QTRY_VERIFY(!shown.window->property("gliding").toBool());
        QCOMPARE(large->height(), stage->height());
        const double share = large->width() / stage->width();

        QSignalSpy glide(shown.window, SIGNAL(glideChanged()));
        for (const QSize &size : {QSize(1100, 800), QSize(700, 620), QSize(1000, 640)}) {
            shown.window->resize(size);
            QTRY_COMPARE(stage->width(), double(size.width()));
            QTRY_COMPARE(large->height(), stage->height());
            QVERIFY(std::abs(large->width() / stage->width() - share) < 0.01);
            QCOMPARE(shown.find("pane0")->x(), large->width() + 2);
            QVERIFY(!shown.window->property("gliding").toBool());
        }
        QCOMPARE(glide.count(), 0);

        // The same scan again: the first plane is the large one at once.
        shown.backend.openPath(shown.dir.path() + "/scan.nii");
        QTRY_COMPARE(shown.backend.plane(), 0);
        QVERIFY(!shown.window->property("gliding").toBool());
        QCOMPARE(shown.find("pane0")->x(), 0.0);
        QCOMPARE(shown.find("pane0")->height(), stage->height());
        // A change of language or of text size moves nothing either.
        QVERIFY(write(shown.dir.path() + "/language", "ar\n"));
        QTRY_COMPARE(shown.translator.language(), QString("ar"));
        QCOMPARE(shown.window->property("glide").toDouble(), 1.0);
        QCOMPARE(glide.count(), 0);
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void theScanIn3DFitsItsPaneFromEveryAngle() {
        // A long thing off the middle of its scan, with a knob at each end.
        const auto solid = scan::Solid::prepare(balls(64, 96, {{20, 24, 12, 9}, {24, 28, 48, 12}, {44, 40, 84, 9}}));
        QCOMPARE(solid->problem(), QString());
        scan::View3D view;
        view.cut = false;
        view.background = QColor(3, 2, 1);
        double widest = 0;
        for (const QSize size : {QSize(300, 300), QSize(560, 410), QSize(600, 200), QSize(200, 520)}) {
            view.size = size;
            const int least = std::min(size.width(), size.height());
            for (int azimuth = 0; azimuth < 360; azimuth += 30)
                for (int elevation : {-80, -40, 0, 32, 80}) {
                    view.azimuth = azimuth;
                    view.elevation = elevation;
                    const QRect drawn = drawnBox(solid->render(view), view.background.rgb());
                    const QString where = QString("%1x%2 from %3, %4").arg(size.width()).arg(size.height()).arg(azimuth).arg(elevation);
                    // All of it, with a little room on every side.
                    QVERIFY2(!drawn.isNull() && drawn.left() >= 2 && drawn.top() >= 2 && drawn.right() <= size.width() - 3 && drawn.bottom() <= size.height() - 3,
                             qPrintable(where));
                    if (size == QSize(300, 300))
                        widest = std::max(widest, double(std::max(drawn.width(), drawn.height())) / least);
                }
        }
        // And not small in it: seen from its side it nearly fills the pane.
        QVERIFY2(widest > 0.78, qPrintable(QString::number(widest)));
        // It is as large from wherever it is seen: two places on the axis it
        // turns around are as far apart in the picture all the way round.
        view.size = QSize(400, 400);
        view.elevation = 0;
        double least = 1e9, most = 0;
        for (int azimuth = 0; azimuth < 360; azimuth += 20) {
            view.azimuth = azimuth;
            const double apart = QLineF(solid->project(view, 24, 28, 12), solid->project(view, 24, 28, 84)).length();
            least = std::min(least, apart);
            most = std::max(most, apart);
        }
        QVERIFY2(most / least < 1.08, qPrintable(QString("%1 to %2").arg(least).arg(most)));
    }

    void faintSkinIsPartOfTheSurfaceIn3D() {
        // A ball with a layer around it a quarter as bright, as skin is over
        // the fat under it.
        auto volume = balls(64, 64, {{32, 32, 32, 14}});
        for (int z = 0; z < 64; ++z)
            for (int y = 0; y < 64; ++y)
                for (int x = 0; x < 64; ++x) {
                    const double r = std::hypot(x - 32.0, y - 32.0, z - 32.0);
                    if (r > 14 && r <= 20)
                        volume->voxels[(z * 64 + y) * 64 + x] = 25;
                }
        scan::measureRange(*volume);
        const auto solid = scan::Solid::prepare(volume);
        scan::View3D view;
        view.size = QSize(300, 300);
        view.point[0] = view.point[1] = view.point[2] = 32;
        view.level = 50;
        view.width = 100;
        // The layer is inside the surface: on the cut through the middle, a
        // place in it shows its own gray, a quarter of the way up, where
        // outside the surface there would be nothing.
        const QRgb layer = pixelAt(*solid, view, solid->render(view), 49, 32, 32);
        QVERIFY(layer != view.background.rgb());
        QVERIFY2(std::abs(qRed(layer) - 64) <= 6 && qRed(layer) == qBlue(layer), qPrintable(QString::number(qRed(layer))));
    }

    void aSeeThroughShellIsOnlyAHazeWhereTheScanEnds() {
        // A column that runs through the scan from end to end, and a ball
        // that stops short of both.
        auto volume = balls(48, 48, {{12, 24, 24, 7}});
        for (int z = 0; z < 48; ++z)
            for (int y = 0; y < 48; ++y)
                for (int x = 0; x < 48; ++x)
                    if (std::hypot(x - 34.0, y - 24.0) <= 8)
                        volume->voxels[(z * 48 + y) * 48 + x] = 100;
        scan::measureRange(*volume);
        const auto solid = scan::Solid::prepare(volume);
        scan::View3D view;
        view.size = QSize(300, 300);
        view.cut = false;
        view.glass = true;
        view.azimuth = 0;
        view.elevation = 89;
        view.background = QColor(10, 20, 30);
        const QRgb air = view.background.rgb();
        const QImage image = solid->render(view);
        // Down the column from above there is no shell to see: it is open at
        // both ends, where a veil would be the scan's edge and not the
        // patient's. What is there is a haze, so that the opening doesn't
        // read as a hole torn in the patient: faint, and the same all over,
        // with no outline of its own. Its sides are there, around.
        const QRgb haze = pixelAt(*solid, view, image, 34, 24, 47);
        QVERIFY(haze != air);
        QCOMPARE(pixelAt(*solid, view, image, 31, 22, 47), haze);
        QCOMPARE(pixelAt(*solid, view, image, 37, 27, 47), haze);
        QVERIFY2(qRed(haze) - qRed(air) < 60, qPrintable(QString::number(qRed(haze))));
        QVERIFY(drawnBox(image, air).width() > 100);
        // The ball has its shell all round.
        QVERIFY(pixelAt(*solid, view, image, 12, 24, 24) != air);
        // Solid, the column's end is a face of the scan's own gray.
        view.glass = false;
        QVERIFY(pixelAt(*solid, view, solid->render(view), 34, 24, 47) != air);
    }

    void savedVolumesShowIn3DWhenTheirScanOpens() {
        // A head with something in it: air around, tissue, and a brighter
        // ball inside to grow a volume in.
        Volume head = ballsIn(48, 48, 48, {1, 1, 1}, 0, {{24, 24, 24, 19, 100}, {24, 24, 24, 7, 200}});
        Shown shown(niftiOf(head));
        QVERIFY(shown.ready());
        auto *view = qobject_cast<SolidItem *>(shown.find("solid.view"));
        QVERIFY(view);
        Measurements &m = *shown.backend.measurements();
        // Whether what is measured shows: the picture is another without it.
        auto marked = [&] {
            if (!QTest::qWaitFor([&] { return view->settled(); }, 10000))
                return false;
            const QImage with = view->image();
            view->setMarks({});
            if (!QTest::qWaitFor([&] { return view->settled(); }, 10000))
                return false;
            return view->image() != with;
        };
        view->setCut(false);
        view->setGlass(true);

        // Measured while the pane doesn't show, it is there when the pane does.
        m.grow(0, 24, QPointF(24.5, 24.5));
        m.growEnd();
        QTRY_VERIFY(!m.growing());
        QCOMPARE(m.count(), 1);
        shown.backend.setLayout(2);
        QVERIFY(marked());
        // And measured while it shows, at once.
        m.remove(0);
        QCOMPARE(m.count(), 0);
        QVERIFY(!marked());
        m.grow(0, 24, QPointF(24.5, 24.5));
        m.growEnd();
        QTRY_VERIFY(!m.growing());
        QVERIFY(marked());

        // Saved beside the scan, it is there again when the scan opens
        // again, in the pane that was showing all along.
        QCOMPARE(m.save(), QString("saved"));
        QVERIFY(write(shown.dir.path() + "/other.nii", headNifti(48, 48, {0, 0, 0}, "other")));
        shown.backend.openPath(shown.dir.path() + "/other.nii");
        QTRY_COMPARE(shown.backend.fileName(), QString("other.nii"));
        QTRY_COMPARE(m.count(), 0);
        QVERIFY(!marked());
        shown.backend.openPath(shown.dir.path() + "/scan.nii");
        QTRY_COMPARE(shown.backend.fileName(), QString("scan.nii"));
        QTRY_COMPARE(m.count(), 1);
        QTest::qWait(100);
        view->setCut(false);
        view->setGlass(true);
        QVERIFY(marked());
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void endlessValuesAreAirIn3D() {
        // Values without end beside a ball, and one that is no number, as a
        // scan divided by nothing has them.
        auto small = balls(48, 48, {{24, 24, 24, 15}});
        const float endless = std::numeric_limits<float>::infinity();
        auto spoil = [&](Volume &v, int x, int y, int z) {
            float *at = v.voxels.data() + (qsizetype(z) * v.ny + y) * v.nx + x;
            at[0] = endless, at[1] = -endless, at[2] = qQNaN();
        };
        spoil(*small, 22, 24, 24);
        spoil(*small, 4, 4, 4);
        scan::measureRange(*small);
        scan::View3D view;
        view.size = QSize(200, 200);
        view.point[0] = view.point[1] = view.point[2] = 24;
        view.level = 50;
        view.width = 100;
        const auto solid = scan::Solid::prepare(small);
        QCOMPARE(solid->problem(), QString());
        // The cut goes through them: they are black or white there, and the
        // tissue beside them is its own gray.
        const QImage image = solid->render(view);
        QVERIFY(drawnBox(image, view.background.rgb()).width() > 100);
        const QRgb beside = pixelAt(*solid, view, image, 30, 20, 24);
        QCOMPARE(qRed(beside), 255);
        // Nothing of a window of no width, but no harm either.
        view.width = 0;
        QVERIFY(!solid->render(view).isNull());

        // A scan so large that its voxels are taken two at a time, with one
        // without end beside its opposite: together they are no number.
        auto large = std::make_shared<Volume>();
        large->nx = 320, large->ny = 280, large->nz = 270;
        large->oriented = true;
        large->voxels.fill(0, qsizetype(320) * 280 * 270);
        for (int z = 60; z < 200; ++z)
            for (int y = 60; y < 220; ++y)
                std::fill_n(large->voxels.data() + (qsizetype(z) * 280 + y) * 320 + 80, 160, 100.0f);
        for (int x = 0; x < 318; x += 3)
            spoil(*large, x, 140, 130);
        scan::measureRange(*large);
        const auto halved = scan::Solid::prepare(large);
        QCOMPARE(halved->problem(), QString());
        view.width = 100;
        view.point[0] = 160, view.point[1] = 140, view.point[2] = 130;
        QVERIFY(drawnBox(halved->render(view), view.background.rgb()).width() > 60);
    }

    void theSideLettersIn3DMakeRoomForAPlate() {
        Shown shown(nifti(true));
        QVERIFY(shown.ready());
        shown.backend.setLayout(2);
        auto *view = qobject_cast<SolidItem *>(shown.find("solid.view"));
        QVERIFY(view);
        QTRY_VERIFY(view->isVisible() && view->height() > 300);
        auto lowest = [&] {
            double y = 0;
            for (const QVariant &side : view->sides())
                y = std::max(y, side.toMap().value("y").toDouble());
            return y;
        };
        const double before = lowest();
        QVERIFY(before > view->height() - 60 && before < view->height());
        // Something of the window's takes the bottom 120 pixels of the pane:
        // the letters are above it, as far from it as they were from the edge.
        QSignalSpy drawn(view, &SolidItem::colorsChanged);
        QVERIFY(view->setProperty("sidesAbove", 120.0));
        QCOMPARE(drawn.count(), 1);
        QCOMPARE(lowest(), before - 120);
        QVERIFY(view->setProperty("sidesAbove", 0.0));
        QCOMPARE(lowest(), before);
    }

    void aVolumeIsNotGrownWhereTheSecondScanShows() {
        Shown shown(niftiOf(ballsIn(40, 48, 32, {1, 1, 1}, 100, {{14, 30, 20, 7, 200}})));
        QVERIFY(shown.ready());
        Backend &backend = shown.backend;
        Measurements &m = *backend.measurements();
        // The second scan has a ball where the first has only tissue.
        QVERIFY(write(shown.dir.path() + "/second.nii", niftiOf(ballsIn(40, 48, 32, {1, 1, 1}, 100, {{28, 14, 20, 6, 300}}))));
        backend.openSecondPath(shown.dir.path() + "/second.nii");
        QTRY_VERIFY(backend.secondLoaded());
        QSignalSpy failed(&m, &Measurements::growFailed);
        auto click = [&](bool onSecond) {
            m.grow(0, 20, QPointF(28.5, 14.5), onSecond);
            m.growEnd();
            return QTest::qWaitFor([&] { return !m.growing(); }, 20000);
        };
        // In the second's own pane, a press grows nothing in the first, which
        // has nothing there, and says why at once.
        m.grow(0, 20, QPointF(28.5, 14.5), true);
        QVERIFY(!m.growing());
        QCOMPARE(failed.size(), 1);
        QCOMPARE(failed[0][0].toString(), QString("second"));
        m.growTo(30);
        m.growEnd();
        QCOMPARE(m.count(), 0);
        // So does one in any pane while the second shows alone.
        backend.setCompareMode(2);
        QVERIFY(click(false));
        QCOMPARE(failed.size(), 2);
        QCOMPARE(failed[1][0].toString(), QString("second"));
        QCOMPARE(m.count(), 0);
        // Where the first shows, the ball that is in it is grown, and its
        // numbers in the second come with it.
        backend.setCompareMode(0);
        m.grow(0, 20, QPointF(14.5, 30.5));
        m.growEnd();
        QTRY_VERIFY(!m.growing());
        QCOMPARE(m.count(), 1);
        QCOMPARE(failed.size(), 2);
        QVERIFY(std::abs(m.current()["mean"].toDouble() - 200) < 6);
        QVERIFY(std::abs(m.current()["second"].toMap()["mean"].toDouble() - 100) < 6);
        // With the second closed, a pane is the first's whatever it says.
        m.clear();
        backend.closeSecond();
        QVERIFY(click(true));
        QVERIFY2(failed.size() == 3 && failed[2][0].toString() != "second", qPrintable(QString::number(failed.size())));

        // In the window, the second's pane says so.
        backend.openSecondPath(shown.dir.path() + "/second.nii");
        QTRY_VERIFY(backend.secondLoaded());
        backend.setCompareMode(0);
        backend.setProperty("slice", 20);
        QQuickItem *second = shown.find("second.view");
        QTRY_VERIFY(second && second->isVisible() && second->width() > 0);
        QTest::keyClick(shown.window, Qt::Key_G, Qt::ShiftModifier);
        QCOMPARE(shown.window->property("tool").toString(), QString("volume"));
        const QPoint at = second->mapToScene(QPointF(second->width() / 2, second->height() / 2)).toPoint();
        QTest::mouseClick(shown.window, Qt::LeftButton, {}, at);
        QTRY_COMPARE(shown.window->property("notice").toString(),
                     QString("A volume is measured in the first scan: click there, and the second scan's numbers come with it"));
        QVERIFY(!m.growing());
        QCOMPARE(m.count(), 0);
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void savedVolumesAreGrownAgainBehindTheWindow() {
        QTemporaryDir dir;
        const QString path = dir.path() + "/ball.nii";
        const Volume ball = ballsIn(40, 48, 32, {1, 1, 1}, 100, {{14, 30, 20, 7, 200}});
        QVERIFY(write(path, niftiOf(ball)));
        const auto found = scan::flood(ball, 14, 30, 20, 0);
        const auto grown = scan::grownAt(ball, *found, found->automatic);
        sidecar::Entry volume;
        volume.kind = 3;
        volume.plane = 0;
        volume.slice = 20;
        volume.seed[0] = 14, volume.seed[1] = 30, volume.seed[2] = 20;
        volume.tolerance = found->automatic;
        volume.voxels = grown->count;
        volume.shape = grown->shape;
        const sidecar::Entry ruler{0, 0, 20, {{1, 1}, {5, 5}}};
        QVERIFY(write(path + ".omari.json", sidecar::format({volume, ruler}, sidecar::gridOf(ball))));

        Backend backend;
        Measurements &m = *backend.measurements();
        // As the scan opens, the list is whole and saved, and the volume has
        // its place in it but no region yet: growing it is not waited for.
        QVariantList atOpening;
        QString tableAtOpening;
        bool unsavedAtOpening = true, maskAtOpening = true;
        bool removeAtOpening = false;
        connect(&m, &Measurements::opened, this, [&] {
            atOpening = m.items();
            tableAtOpening = m.table();
            unsavedAtOpening = m.unsaved();
            maskAtOpening = bool(grownMask(m));
            if (removeAtOpening)
                m.remove(0);
        });
        QSignalSpy grownChanged(&m, &Measurements::grownChanged);
        backend.openPath(path);
        QTRY_VERIFY(backend.loaded());
        QCOMPARE(atOpening.size(), 2);
        const QVariantMap pending = atOpening[0].toMap();
        QCOMPARE(pending["kind"].toString(), QString("volume"));
        QVERIFY(pending["pending"].toBool());
        QCOMPARE(pending["count"].toInt(), 0);
        QCOMPARE(pending["size"].toDouble(), 0.0);
        QCOMPARE(pending["seed"].toList(), QVariantList({14, 30, 20}));
        QCOMPARE(pending["tolerance"].toDouble(), found->automatic);
        QVERIFY(!atOpening[1].toMap().contains("pending"));
        QVERIFY(atOpening[1].toMap()["length"].toDouble() > 5);
        QVERIFY(!unsavedAtOpening);
        QVERIFY(!maskAtOpening);
        // Its row has no numbers to give yet.
        QVERIFY2(tableAtOpening.split('\n')[1].startsWith("volume\taxial\t21\t1\t\t\t\t\t\t\t\t\t"), qPrintable(tableAtOpening));
        QVERIFY2(tableAtOpening.split('\n')[1].endsWith("\t"), qPrintable(tableAtOpening));

        // Then it arrives: the same region as it was saved from, drawn, in
        // the mask, and still saved.
        QTRY_VERIFY(!m.items()[0].toMap().contains("pending"));
        QCOMPARE(m.count(), 2);
        QCOMPARE(m.items()[0].toMap()["count"].toInt(), int(grown->count));
        QVERIFY(std::abs(m.items()[0].toMap()["mean"].toDouble() - 200) < 6);
        QVERIFY(!m.cut(0, 0, 20).isEmpty());
        QVERIFY(!m.unsaved());
        QVERIFY(!m.canUndo());
        QCOMPARE(grownChanged.size(), 1);
        QVERIFY(grownMask(m) && grownMask(m)->at((qsizetype(20) * 48 + 30) * 40 + 14));
        QVERIFY(m.table().split('\n')[1].endsWith(QString::number(double(grown->count), 'f', 2)));

        // One removed before it arrived, and brought back, still gets its
        // region: undo keeps the volume, not a hole.
        removeAtOpening = true;
        backend.openPath(path);
        QTRY_COMPARE(m.count(), 1);
        QTRY_VERIFY(backend.loaded());
        QVERIFY(m.unsaved());
        QTest::qWait(300);
        m.undo();
        QCOMPARE(m.count(), 2);
        QTRY_VERIFY(!m.items()[0].toMap().contains("pending"));
        QCOMPARE(m.items()[0].toMap()["count"].toInt(), int(grown->count));
        QVERIFY(!m.unsaved());
        m.redo();
        m.undo();
        QCOMPARE(m.items()[0].toMap()["count"].toInt(), int(grown->count));
        // And one brought back at once, before anything could arrive.
        removeAtOpening = false;
        bool undone = false;
        const auto once = connect(&m, &Measurements::opened, this, [&] {
            m.remove(0);
            m.undo();
            undone = m.items()[0].toMap()["pending"].toBool();
        });
        backend.openPath(path);
        QTRY_VERIFY(undone);
        QTRY_VERIFY(!m.items()[0].toMap().contains("pending"));
        QCOMPARE(m.items()[0].toMap()["count"].toInt(), int(grown->count));
        disconnect(once);

        // Another scan opened while one is awaited gets none of it.
        QVERIFY(write(dir.path() + "/other.nii", niftiOf(grid(8, 6, 4, 1, 2, 3))));
        bool left = false;
        const auto leave = connect(&m, &Measurements::opened, this, [&] {
            if (backend.fileName() == "ball.nii" && !left) {
                left = true;
                backend.openPath(dir.path() + "/other.nii");
            }
        }, Qt::QueuedConnection);
        backend.openPath(path);
        QTRY_COMPARE(backend.fileName(), QString("other.nii"));
        QTest::qWait(300);
        QCOMPARE(m.count(), 0);
        QVERIFY(!grownMask(m));
        disconnect(leave);

        // A file holds no more volumes than it is worth growing, and no
        // tolerance beyond any scan's values: the rest is skipped, and the
        // file is then kept from being replaced unasked, as one read in part.
        const sidecar::Grid g = sidecar::gridOf(ball);
        QList<sidecar::Entry> many;
        for (int i = 0; i < sidecar::maxVolumes + 6; ++i)
            many << volume << ruler;
        const sidecar::Read kept = sidecar::parse(sidecar::format(many, g), g);
        QCOMPARE(kept.skipped, 6);
        QCOMPARE(kept.error, QString("partial"));
        QCOMPARE(kept.entries.size(), 2 * sidecar::maxVolumes + 6);
        QCOMPARE(kept.entries.last(), ruler);
        sidecar::Entry wide = volume;
        wide.tolerance = 1e30;
        QCOMPARE(sidecar::parse(sidecar::format({wide, ruler}, g), g).skipped, 1);
        wide.tolerance = sidecar::maxTolerance;
        QCOMPARE(sidecar::parse(sidecar::format({wide, ruler}, g), g).skipped, 0);
    }

    void aSavedVolumeOfAnotherScanIsNotShown() {
        QTemporaryDir dir;
        const QString path = dir.path() + "/ball.nii";
        // A volume and a ruler saved beside a scan, which is then replaced
        // by another on the same grid: the same patient at a later visit,
        // where the ball has shrunk.
        const Volume first = ballsIn(40, 48, 32, {1, 1, 1}, 100, {{14, 30, 20, 8, 200}});
        const Volume later = ballsIn(40, 48, 32, {1, 1, 1}, 100, {{14, 30, 20, 5, 200}});
        QVERIFY(write(path, niftiOf(first)));
        QByteArray saved;
        qint64 voxels = 0;
        {
            Backend backend;
            backend.openPath(path);
            QTRY_VERIFY(backend.loaded());
            Measurements &m = *backend.measurements();
            m.grow(0, 20, QPointF(14.5, 30.5));
            m.growEnd();
            QTRY_VERIFY(!m.growing());
            QCOMPARE(m.count(), 1);
            voxels = m.current()["count"].toLongLong();
            m.add("ruler", 0, 20, {QPointF(1, 1), QPointF(5, 5)});
            QCOMPARE(m.save(), QString("saved"));
            QFile file(m.file());
            QVERIFY(file.open(QIODevice::ReadOnly));
            saved = file.readAll();
            const QJsonObject kept = QJsonDocument::fromJson(saved).object()["measurements"].toArray()[0].toObject();
            QCOMPARE(kept["voxels"].toInteger(), voxels);
            QCOMPARE(kept["shape"].toString().size(), 16);
        }
        // Opened again as it is, the volume is the one that was saved.
        {
            Backend backend;
            Measurements &m = *backend.measurements();
            QSignalSpy unfitted(&m, &Measurements::unfitted);
            backend.openPath(path);
            QTRY_VERIFY(backend.loaded());
            QTRY_VERIFY(m.count() == 2 && !m.items()[0].toMap().contains("pending"));
            QCOMPARE(m.items()[0].toMap()["count"].toLongLong(), voxels);
            QVERIFY(unfitted.isEmpty() && m.problem().isEmpty() && !m.unsaved() && !m.guarded());
        }

        QVERIFY(write(path, niftiOf(later)));
        // The region grown from the same voxel in this scan is another, and
        // a third of the size. It is not shown as what was measured: it is
        // taken out as one that doesn't fit the scan, the window is told,
        // the ruler stays, and the file is kept as it is until it is
        // replaced on purpose.
        const qint64 now = scan::grow(later, 14, 30, 20, 0, scan::flood(first, 14, 30, 20, 0)->automatic)->count;
        QVERIFY2(now > 0 && now < voxels / 2, qPrintable(QString("%1 %2").arg(now).arg(voxels)));
        {
            Backend backend;
            Measurements &m = *backend.measurements();
            QSignalSpy unfitted(&m, &Measurements::unfitted);
            QSignalSpy discarded(&m, &Measurements::discarded);
            QList<qint64> sizesSeen;
            connect(&m, &Measurements::changed, this, [&] {
                for (const QVariant &item : m.items())
                    if (item.toMap()["kind"].toString() == "volume" && !item.toMap().contains("pending"))
                        sizesSeen << item.toMap()["count"].toLongLong();
            });
            backend.openPath(path);
            QTRY_VERIFY(backend.loaded());
            QTRY_COMPARE(unfitted.size(), 1);
            QCOMPARE(unfitted[0][0].toInt(), 1);
            // Whoever holds a place in the list is told which one went.
            QCOMPARE(discarded.size(), 1);
            QCOMPARE(discarded[0][0].toInt(), 0);
            // Never, for a moment, was it in the list with the new number.
            QVERIFY2(sizesSeen.isEmpty(), qPrintable(QString::number(sizesSeen.value(0))));
            QCOMPARE(m.count(), 1);
            QCOMPARE(m.items()[0].toMap()["kind"].toString(), QString("ruler"));
            QCOMPARE(m.problem(), QString("partial"));
            QCOMPARE(m.skipped(), 1);
            QVERIFY(m.guarded() && !m.unsaved() && !m.canUndo() && !grownMask(m));
            QCOMPARE(m.save(), QString("guarded"));
            QFile file(m.file());
            QVERIFY(file.open(QIODevice::ReadOnly));
            QCOMPARE(file.readAll(), saved);
        }
        // The terminal says the same, lists only the ruler, and draws no
        // outline of it on the slice.
        QByteArray out, errors;
        QCOMPARE(runOmari({"measurements", path, "--json"}, &out, &errors), 0);
        const QJsonObject listed = QJsonDocument::fromJson(out).object();
        QCOMPARE(listed["skipped"].toInt(), 1);
        QCOMPARE(listed["measurements"].toArray().size(), 1);
        QCOMPARE(listed["measurements"].toArray()[0].toObject()["kind"].toString(), QString("ruler"));
        QVERIFY2(errors.contains("1 of the measurements") && errors.contains("don't fit the scan"), errors.constData());
        QCOMPARE(runOmari({"measurements", path}, &out, &errors), 0);
        QVERIFY2(!out.contains("volume from voxel") && out.contains("ruler on axial slice 21"), out.constData());
        QCOMPARE(runOmari({"export", path, dir.path() + "/slice.png", "--slice", "21", "--annotate", "--json"}, &out, &errors), 0);
        QVERIFY2(errors.contains("don't fit the scan"), errors.constData());
        QCOMPARE(QJsonDocument::fromJson(out).object()["measurements"].toInt(), 1);
        // And what describes the scan counts the same.
        QCOMPARE(runOmari({"info", path, "--json"}, &out, &errors), 0);
        const QJsonObject described = QJsonDocument::fromJson(out).object()["measurements"].toObject();
        QCOMPARE(described["count"].toInt(), 1);
        QCOMPARE(described["error"].toString(), QString("partial"));

        // In the window it is said as any measurement that doesn't fit.
        Shown shown(niftiOf(later), "ball.nii");
        QVERIFY(write(shown.dir.path() + "/ball.nii.omari.json", saved));
        shown.backend.openPath(shown.dir.path() + "/other.nii");
        shown.backend.openPath(shown.dir.path() + "/ball.nii");
        QVERIFY(shown.ready());
        QTRY_COMPARE(shown.window->property("notice").toString(),
                     QString("1 saved measurement doesn't fit this scan and isn't shown."));
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void aThinThingAtTheEndOfTheScanIsNotGivenWhatLiesBesideIt() {
        // A sheet three voxels thick, of 100 in 500, right through the
        // scan: in the middle of it, and a voxel or two from its end, where
        // nothing lies beyond the voxels beside the sheet for them to be
        // held against. It is the sheet either way, and none of the 500.
        for (const int from : {10, 2, 1, 0, 25, 26, 27}) {
            Volume v = ballsIn(30, 30, 30, {1, 1, 1}, 500, {});
            for (int z = 0; z < 30; ++z)
                for (int y = 0; y < 30; ++y)
                    for (int x = from; x < from + 3; ++x)
                        v.voxels[(qsizetype(z) * 30 + y) * 30 + x] = 100;
            const auto flood = scan::flood(v, from + 1, 15, 15, 0);
            QVERIFY2(flood->automatic >= 0, qPrintable(QString::number(from)));
            const auto region = scan::grownAt(v, *flood, flood->automatic);
            const scan::RegionStats stats = scan::grownStats(v, *region, 0);
            QVERIFY2(region->count == 2700 && stats.max == 100,
                     qPrintable(QString("from %1: %2 voxels, max %3").arg(from).arg(region->count).arg(stats.max)));
        }
    }

    void aToleranceGrowsTheSameRegionHoweverItIsGiven() {
        // A box of 1 in -1, with a slab of 2 through it: steps of exactly
        // 1 and 2 between values, as a label map has. The steps a region
        // may cross are held as floats, and a tolerance a hair under one of
        // them as a double is that step as a float.
        Volume v = ballsIn(40, 40, 40, {1, 1, 1}, -1, {});
        for (int z = 7; z <= 32; ++z)
            for (int y = 7; y <= 32; ++y)
                for (int x = 7; x <= 32; ++x)
                    v.voxels[(qsizetype(z) * 40 + y) * 40 + x] = z >= 15 && z <= 24 ? 2 : 1;
        // The tolerance worked out, given back by hand, grows the region it
        // was worked out for: that is how a saved volume is grown again.
        for (const int z : {10, 20}) {
            const auto flood = scan::flood(v, 20, 20, z, 0);
            if (flood->automatic < 0)
                continue;
            const auto worked = scan::grownAt(v, *flood, flood->automatic);
            const auto again = scan::grow(v, 20, 20, z, 0, worked->tolerance);
            QCOMPARE(again->count, worked->count);
            QCOMPARE(again->shape, worked->shape);
            QCOMPARE(again->tolerance, worked->tolerance);
        }
        // And two numbers that are one float are one tolerance, whichever
        // way the region is come by.
        const auto whole = scan::flood(v, 20, 20, 10, 0);
        for (const double step : {0.125, 0.25, 0.5, 1.0}) {
            const double under = std::nextafter(step, 0.0);
            QCOMPARE(double(float(under)), step);
            const auto a = scan::grow(v, 20, 20, 10, 0, under), b = scan::grow(v, 20, 20, 10, 0, step);
            const auto c = scan::grownAt(v, *whole, under), d = scan::grownAt(v, *whole, step);
            QCOMPARE(a->count, b->count);
            QCOMPARE(c->count, b->count);
            QCOMPARE(d->count, b->count);
            QCOMPARE(a->shape, b->shape);
            QCOMPARE(c->shape, d->shape);
        }
    }

    void aMeasurementStartedWhileAVolumeIsSoughtIsLeftAlone() {
        QTemporaryDir dir;
        // A scan large enough that looking for a volume in it takes a while.
        QVERIFY(write(dir.path() + "/large.nii", niftiOf(ballsIn(96, 96, 96, {1, 1, 1}, 100, {{48, 48, 48, 34, 200}}))));
        Backend backend;
        backend.openPath(dir.path() + "/large.nii");
        QTRY_VERIFY(backend.loaded());
        Measurements &m = *backend.measurements();
        QSignalSpy failed(&m, &Measurements::growFailed);

        // A click for a volume, and before it is found, another tool: an
        // angle's first arm. The volume is given up. It doesn't arrive in
        // the middle of the angle, take the selection from it, and leave
        // one step of undo to take back both.
        m.grow(0, 48, QPointF(48.5, 48.5));
        QVERIFY(m.growing());
        const int angle = m.add("angle", 0, 48, {QPointF(10, 10), QPointF(20, 10)});
        m.setUnfinished(angle);
        QVERIFY(!m.growing());
        QTest::qWait(1500);
        QCOMPARE(m.count(), 1);
        QCOMPARE(m.unfinished(), angle);
        QCOMPARE(m.selected(), angle);
        QCOMPARE(failed.size(), 0);
        m.movePoint(angle, 2, QPointF(20, 20));
        m.setUnfinished(-1);
        QCOMPARE(m.current()["kind"].toString(), QString("angle"));
        QVERIFY(std::abs(m.current()["degrees"].toDouble() - 90) < 0.01);
        m.undo();
        QCOMPARE(m.count(), 0);
        m.redo();
        QCOMPARE(m.count(), 1);
        QVERIFY(std::abs(m.current()["degrees"].toDouble() - 90) < 0.01);

        // One that was found already, and is still held, stays as it is
        // when a ruler is started: each is a step of its own.
        m.clear();
        m.grow(0, 48, QPointF(48.5, 48.5));
        QTRY_COMPARE(m.count(), 1);
        QVERIFY(m.growing());
        const double size = m.current()["size"].toDouble();
        m.add("ruler", 0, 48, {QPointF(1, 1), QPointF(5, 5)});
        QVERIFY(!m.growing());
        QCOMPARE(m.count(), 2);
        QCOMPARE(m.current()["kind"].toString(), QString("ruler"));
        QTest::qWait(300);
        QCOMPARE(m.count(), 2);
        QCOMPARE(m.items()[0].toMap()["size"].toDouble(), size);
        m.undo();
        QCOMPARE(m.count(), 1);
        QCOMPARE(m.current()["kind"].toString(), QString("volume"));
        m.undo();
        QCOMPARE(m.count(), 0);
    }

    void aLargeVolumeIsDraggedWithoutHoldingTheWindow() {
        QTemporaryDir dir;
        // A ball of more voxels than are put together between two frames.
        QVERIFY(write(dir.path() + "/large.nii", niftiOf(ballsIn(96, 96, 96, {1, 1, 1}, 100, {{48, 48, 48, 34, 200}}))));
        Backend backend;
        backend.openPath(dir.path() + "/large.nii");
        QTRY_VERIFY(backend.loaded());
        Measurements &m = *backend.measurements();
        QSignalSpy grownChanged(&m, &Measurements::grownChanged);
        m.grow(0, 48, QPointF(48.5, 48.5));
        QTRY_COMPARE(m.count(), 1);
        QVERIFY(m.growing());
        const double worked = m.current()["tolerance"].toDouble();
        QVERIFY2(m.current()["count"].toLongLong() > Measurements::quickRegion, qPrintable(m.current()["count"].toString()));

        // The pointer moves three times before the window draws again: none
        // of them is waited for, and only the last is worth making.
        QSignalSpy changed(&m, &Measurements::changed);
        m.growTo(Measurements::growReach * 0.9);
        QCOMPARE(changed.size(), 0);
        QCOMPARE(m.current()["tolerance"].toDouble(), worked);
        m.growTo(Measurements::growReach * 0.8);
        m.growTo(Measurements::growReach * 0.7);
        QCOMPARE(changed.size(), 0);
        // Let go meanwhile, it ends where the pointer last was.
        m.growEnd();
        QVERIFY(m.growing());
        QTRY_VERIFY(!m.growing());
        QVERIFY(std::abs(m.current()["tolerance"].toDouble() - worked * 0.7) < 1e-6 * worked);
        QVERIFY2(changed.size() >= 1 && changed.size() <= 2, qPrintable(QString::number(changed.size())));
        QCOMPARE(m.count(), 1);
        // The whole press is one step to take back.
        m.undo();
        QCOMPARE(m.count(), 0);
        m.redo();
        QCOMPARE(m.count(), 1);

        // The mask of every voxel grown is as large as the scan, so it is
        // not made anew at each step of a drag: it changes when the press
        // is over, once.
        QCOMPARE(grownChanged.size(), 3);
        m.clear();

        // Let go, and something else done before the last region is there:
        // the press is brought to its end first, so that what is taken
        // back, saved or drawn next has the region that was asked for.
        auto letGo = [&](double part) {
            m.grow(0, 48, QPointF(48.5, 48.5));
            if (!QTest::qWaitFor([&] { return m.count() == 1; }))
                return false;
            m.growTo(Measurements::growReach * part);
            m.growEnd();
            return m.growing();
        };
        QVERIFY(letGo(0.5));
        m.undo();
        QVERIFY(!m.growing());
        QCOMPARE(m.count(), 0);
        m.redo();
        QCOMPARE(m.count(), 1);
        QVERIFY(std::abs(m.current()["tolerance"].toDouble() - worked * 0.5) < 1e-6 * worked);
        m.clear();
        QVERIFY(letGo(0.5));
        QCOMPARE(m.save(), QString("saved"));
        QVERIFY(!m.growing() && !m.unsaved());
        QVERIFY(std::abs(m.current()["tolerance"].toDouble() - worked * 0.5) < 1e-6 * worked);
        QTest::qWait(150);
        QVERIFY(!m.unsaved());
        m.clear();
        QVERIFY(letGo(0.5));
        const int ruler = m.add("ruler", 0, 48, {QPointF(10, 10), QPointF(20, 20)});
        QVERIFY(!m.growing());
        QCOMPARE(m.count(), 2);
        QVERIFY(std::abs(m.items()[0].toMap()["tolerance"].toDouble() - worked * 0.5) < 1e-6 * worked);
        // Drawn and let go, and then one end of it moved.
        m.settle();
        m.movePoint(ruler, 1, QPointF(30, 30));
        m.settle();
        // One step back is the ruler's end, and the volume is as it was.
        m.undo();
        QCOMPARE(m.count(), 2);
        QVERIFY(std::abs(m.items()[0].toMap()["tolerance"].toDouble() - worked * 0.5) < 1e-6 * worked);
        m.undo();
        QCOMPARE(m.count(), 1);
        m.undo();
        QCOMPARE(m.count(), 0);
        QFile::remove(m.file());
        m.clear();
        grownChanged.clear();
        grownChanged.clear();
        m.grow(0, 48, QPointF(48.5, 48.5));
        QTRY_COMPARE(m.count(), 1);
        for (double part : {0.9, 0.5, 0.8, 0.6}) {
            m.growTo(Measurements::growReach * part);
            QTest::qWait(60);
        }
        QTRY_VERIFY(std::abs(m.current()["tolerance"].toDouble() - worked * 0.6) < 1e-6 * worked);
        QCOMPARE(grownChanged.size(), 0);
        QVERIFY(!grownMask(m));
        m.growEnd();
        QTRY_VERIFY(!m.growing());
        QCOMPARE(grownChanged.size(), 1);
        QVERIFY(grownMask(m) && grownMask(m)->at((qsizetype(48) * 96 + 48) * 96 + 48));

        // A press dropped while its region is being put together leaves
        // nothing behind.
        m.clear();
        m.grow(0, 48, QPointF(48.5, 48.5));
        QTRY_COMPARE(m.count(), 1);
        m.growTo(Measurements::growReach * 0.9);
        m.clear();
        QVERIFY(!m.growing());
        QTest::qWait(400);
        QCOMPARE(m.count(), 0);
    }

    void theMaskIsOfTheScanThatShows() {
        QTemporaryDir dir;
        // Two scans of one size, each with a ball of the same size saved as
        // a volume, in different places.
        const QList<std::array<int, 3>> seeds{{14, 30, 20}, {26, 14, 10}};
        for (int i = 0; i < 2; ++i) {
            const auto &s = seeds[i];
            const Volume v = ballsIn(40, 48, 32, {1, 1, 1}, 100, {{double(s[0]), double(s[1]), double(s[2]), 7, 200}});
            const QString path = dir.path() + QString("/%1.nii").arg(i);
            QVERIFY(write(path, niftiOf(v)));
            sidecar::Entry volume;
            volume.kind = 3;
            volume.slice = s[2];
            std::copy_n(s.data(), 3, volume.seed);
            const auto found = scan::flood(v, s[0], s[1], s[2], 0);
            const auto grown = scan::grownAt(v, *found, found->automatic);
            volume.tolerance = found->automatic;
            volume.voxels = grown->count;
            volume.shape = grown->shape;
            QVERIFY(write(path + ".omari.json", sidecar::format({volume}, sidecar::gridOf(v))));
        }
        auto at = [](const std::array<int, 3> &s) { return (qsizetype(s[2]) * 48 + s[1]) * 40 + s[0]; };
        Backend backend;
        Measurements &m = *backend.measurements();
        // Whoever shows the mask takes it whenever it is said to have
        // changed, and has no other way to know.
        std::shared_ptr<const QVector<quint8>> taken;
        connect(&m, &Measurements::grownChanged, this, [&] { taken = grownMask(m); });
        for (int round = 0; round < 6; ++round) {
            const int i = round % 2;
            backend.openPath(dir.path() + QString("/%1.nii").arg(i));
            QTRY_COMPARE(backend.fileName(), QString("%1.nii").arg(i));
            QTRY_VERIFY(m.count() == 1 && !m.items()[0].toMap().contains("pending") && m.items()[0].toMap()["count"].toInt() > 900);
            QVERIFY2(taken && taken->at(at(seeds[i])) && !taken->at(at(seeds[1 - i])), qPrintable(QString::number(round)));
        }
    }

    void aPressThatNeverEndsIsOver() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/ball.nii", niftiOf(ballsIn(40, 48, 32, {1, 1, 1}, 100, {{14, 30, 20, 7, 200}}))));
        Backend backend;
        backend.openPath(dir.path() + "/ball.nii");
        QTRY_VERIFY(backend.loaded());
        Measurements &m = *backend.measurements();
        // A press with the volume tool, and then the panes change under it:
        // no release ever comes.
        m.grow(0, 20, QPointF(14.5, 30.5));
        QTRY_COMPARE(m.count(), 1);
        QVERIFY(m.growing());
        backend.setLayout(1);
        QVERIFY(!m.growing());
        QCOMPARE(m.count(), 1);
        // What is done next is a change of its own to take back.
        m.add("ruler", 0, 20, {QPointF(1, 1), QPointF(5, 5)});
        m.settle();
        m.undo();
        QCOMPARE(m.count(), 1);
        QCOMPARE(m.current()["kind"].toString(), QString("volume"));
        m.undo();
        QCOMPARE(m.count(), 0);
        // One still being worked out when the panes change is finished, not
        // lost, and the press is over then.
        m.grow(0, 20, QPointF(14.5, 30.5));
        backend.setLayout(0);
        QTRY_VERIFY(!m.growing());
        QCOMPARE(m.count(), 1);
        // And a measurement drawn after a press that never ended ends it.
        m.clear();
        m.grow(0, 20, QPointF(14.5, 30.5));
        QTRY_COMPARE(m.count(), 1);
        m.add("ruler", 0, 20, {QPointF(1, 1), QPointF(5, 5)});
        QVERIFY(!m.growing());
        m.growTo(200);
        QCOMPARE(m.count(), 2);
        QCOMPARE(m.items()[0].toMap()["kind"].toString(), QString("volume"));
    }
    // The measure command writes what the window saves: a ruler, a region
    // or a grown volume added to the file beside the scan, with a note.
    void theMeasureCommandAddsToTheFileBesideTheScan() {
        QTemporaryDir dir;
        const QString path = dir.path() + "/ball.nii";
        const Volume ball = ballsIn(40, 48, 32, {1, 1, 1}, 100, {{14, 30, 20, 7, 200}});
        const QByteArray scan = niftiOf(ball);
        QVERIFY(write(path, scan));
        const QString file = path + ".omari.json";
        const auto found = scan::flood(ball, 14, 30, 20, 0);
        const auto grown = scan::grownAt(ball, *found, found->automatic);

        QByteArray out, errors;
        QCOMPARE(runOmari({"measure", path, "--grow", "15,31,21", "--note", "A ball", "--json"}, &out, &errors), 0);
        QJsonObject said = QJsonDocument::fromJson(out).object();
        QCOMPARE(said["file"].toString(), file);
        QCOMPARE(said["count"].toInt(), 1);
        QJsonObject added = said["added"].toObject();
        QCOMPARE(added["kind"].toString(), QString("volume"));
        QCOMPARE(added["note"].toString(), QString("A ball"));
        QCOMPARE(added["number"].toInt(), 1);
        QCOMPARE(added["count"].toInt(), int(grown->count));
        QCOMPARE(added["volume_mm3"].toDouble(), grown->volume);
        // The file is the window's own, of the version that has notes, and
        // reads back as the region it was grown as.
        sidecar::Read read = sidecar::read(file, sidecar::gridOf(ball));
        QCOMPARE(read.error, QString());
        QCOMPARE(read.entries.size(), 1);
        QCOMPARE(read.entries[0].note, QString("A ball"));
        QVERIFY(sidecar::fits(read.entries[0], grown->count, grown->shape));
        QVERIFY(readFile(file).contains("\"version\": 3"));

        QCOMPARE(runOmari({"measure", path, "--slice", "21", "--ruler", "1,1,5,5"}, &out, &errors), 0);
        QVERIFY2(out.startsWith("Added ruler on axial slice 21: 5.66 mm as number 2 of 2"), out.constData());
        QCOMPARE(runOmari({"measure", path, "--plane", "coronal", "--slice", "31", "--center", "14.5,11.5", "--radius", "4,3",
                           "--note", "Inside it", "--json"}, &out, &errors), 0);
        added = QJsonDocument::fromJson(out).object()["added"].toObject();
        QCOMPARE(added["kind"].toString(), QString("region"));
        QCOMPARE(added["plane"].toString(), QString("coronal"));
        QVERIFY(std::abs(added["mean"].toDouble() - 200) < 6);
        QCOMPARE(runOmari({"measurements", path, "--json"}, &out), 0);
        QJsonArray listed = QJsonDocument::fromJson(out).object()["measurements"].toArray();
        QCOMPARE(listed.size(), 3);
        QCOMPARE(listed[0].toObject()["note"].toString(), QString("A ball"));
        QVERIFY(!listed[1].toObject().contains("note"));
        QCOMPARE(listed[2].toObject()["note"].toString(), QString("Inside it"));
        QCOMPARE(runOmari({"measurements", path}, &out), 0);
        QVERIFY2(out.contains("\nA ball: volume from voxel 15,31,21"), out.constData());

        // The saved volume shows in the 3D picture, and the note on a slice.
        const QString picture = dir.path() + "/ball.png";
        QCOMPARE(runOmari({"render", path, picture, "--style", "see-through", "--measured", "--json"}, &out, &errors), 0);
        said = QJsonDocument::fromJson(out).object();
        QCOMPARE(said["measured_volumes"].toInt(), 1);
        QCOMPARE(said["marked_voxels"].toInt(), int(grown->count));
        QCOMPARE(runOmari({"render", path, picture, "--measured", "--mark", path}, &out, &errors), 1);
        QCOMPARE(runOmari({"export", path, picture, "--slice", "21", "--annotate", "--json"}, &out, &errors), 0);
        QCOMPARE(QJsonDocument::fromJson(out).object()["measurements"].toInt(), 2);

        // What it can't do it says, and the file stays as it was.
        const QByteArray before = readFile(file);
        const QList<QStringList> refused{
            {"--grow", "15,31,21", "--ruler", "1,1,5,5"},
            {"--note", "Alone"},
            {"--center", "5,5"},
            {"--ruler", "1,1,5"},
            {"--ruler", "1,1,1,1"},
            {"--ruler", "1,1,5000,5"},
            {"--grow", "15,31,99"},
            {"--grow", "15,31,21", "--slice", "3"},
            {"--ruler", "1,1,5,5", "--tolerance", "3"},
            {"--ruler", "1,1,5,5", "--slice", "99"},
            {"--ruler", "1,1,5,5", "--note", QString(sidecar::maxNote + 1, 'a')},
            {"--ruler", "1,1,5,5", "--note", "Two\nlines"},
            {"--remove", "4"},
            {"--remove", "1", "--note", "Gone"},
            {"--clear", "--plane", "coronal"}};
        for (const QStringList &arguments : refused) {
            QCOMPARE(runOmari(QStringList{"measure", path} + arguments, &out, &errors), 1);
            QVERIFY2(errors.startsWith("omari: "), errors.constData());
            QCOMPARE(readFile(file), before);
        }

        QCOMPARE(runOmari({"measure", path, "--remove", "2", "--json"}, &out, &errors), 0);
        QCOMPARE(QJsonDocument::fromJson(out).object()["count"].toInt(), 2);
        read = sidecar::read(file, sidecar::gridOf(ball));
        QCOMPARE(read.entries.size(), 2);
        QCOMPARE(read.entries[1].note, QString("Inside it"));

        // A file it can't read whole is never written over, nor a link.
        QVERIFY(write(file, "{ not measurements"));
        QCOMPARE(runOmari({"measure", path, "--ruler", "1,1,5,5"}, &out, &errors), 1);
        QVERIFY2(errors.contains("left as it is"), errors.constData());
        QCOMPARE(runOmari({"measure", path, "--clear"}, &out, &errors), 1);
        QCOMPARE(readFile(file), QByteArray("{ not measurements"));
        QVERIFY(QFile::remove(file));
        QVERIFY(QFile::link(path, file));
        QCOMPARE(runOmari({"measure", path, "--ruler", "1,1,5,5"}, &out, &errors), 1);
        QVERIFY(QFile::remove(file));

        // Cleared, the file goes; and the scan was never touched.
        QCOMPARE(runOmari({"measure", path, "--ruler", "1,1,5,5"}, &out, &errors), 0);
        QVERIFY(readFile(file).contains("\"version\": 1"));
        QCOMPARE(runOmari({"measure", path, "--clear"}, &out, &errors), 0);
        QVERIFY(!QFileInfo::exists(file));
        QCOMPARE(readFile(path), scan);
    }

    // A note is a few words on one line, kept with any kind of measurement.
    void aNoteIsKeptWithItsMeasurement() {
        const sidecar::Grid g{8, 6, 4, 1, 2, 3};
        sidecar::Entry ruler{0, 0, 1, {{1, 1}, {5, 5}}};
        ruler.note = "Längs · 長さ";
        const QByteArray bytes = sidecar::format({ruler}, g);
        QCOMPARE(sidecar::parse(bytes, g).entries, QList<sidecar::Entry>{ruler});
        QVERIFY(sidecar::goodNote(QString(sidecar::maxNote, 'a')));
        QVERIFY(!sidecar::goodNote(QString(sidecar::maxNote + 1, 'a')));
        QVERIFY(!sidecar::goodNote("a\tb"));
        // One that isn't a note makes its measurement one that doesn't fit.
        QJsonObject object = QJsonDocument::fromJson(bytes).object();
        for (const QJsonValue &bad : {QJsonValue(3), QJsonValue("Two\nlines"), QJsonValue(QString(sidecar::maxNote + 1, 'a'))}) {
            QJsonArray list = object["measurements"].toArray();
            QJsonObject item = list[0].toObject();
            item["note"] = bad;
            list[0] = item;
            object["measurements"] = list;
            const sidecar::Read read = sidecar::parse(QJsonDocument(object).toJson(), g);
            QCOMPARE(read.error, QString("partial"));
            QCOMPARE(read.skipped, 1);
        }
    }

    // What the measure command adds while the scan is open shows in the
    // window, which goes to it; changes made here are never lost to it.
    void theWindowShowsWhatTheMeasureCommandAdds() {
        QTemporaryDir dir;
        const QString path = dir.path() + "/ball.nii";
        const Volume ball = ballsIn(40, 48, 32, {1, 1, 1}, 100, {{14, 30, 20, 7, 200}});
        QVERIFY(write(path, niftiOf(ball)));
        const QString file = path + ".omari.json";
        Backend backend;
        Measurements &m = *backend.measurements();
        backend.openPath(path);
        QTRY_VERIFY(backend.loaded());
        QSignalSpy arrived(&m, &Measurements::arrived);
        QSignalSpy outside(&m, &Measurements::changedOutside);
        // The window does what the signal asks of it.
        connect(&m, &Measurements::arrived, this, [&](int index) {
            if (index >= 0)
                m.show(index);
        });

        QByteArray out, errors;
        QCOMPARE(runOmari({"measure", path, "--grow", "15,31,21", "--plane", "coronal", "--note", "A ball"}, &out, &errors), 0);
        QTRY_COMPARE(arrived.size(), 1);
        QCOMPARE(arrived[0][0].toInt(), 0);
        QCOMPARE(arrived[0][1].toInt(), 1);
        QCOMPARE(m.count(), 1);
        QCOMPARE(m.selected(), 0);
        QCOMPARE(m.current()["note"].toString(), QString("A ball"));
        QVERIFY(!m.unsaved());
        QVERIFY(!m.canUndo());
        // On its plane, with all three planes through the voxel it grew from.
        QCOMPARE(backend.plane(), 1);
        QCOMPARE(backend.slice(), 30);
        QTRY_VERIFY(!m.items()[0].toMap().contains("pending"));
        const int voxels = m.items()[0].toMap()["count"].toInt();
        QVERIFY(voxels > 1000);

        // The next one arrives beside it: the volume isn't grown again.
        QCOMPARE(runOmari({"measure", path, "--slice", "21", "--ruler", "1,1,5,5"}, &out, &errors), 0);
        QTRY_COMPARE(arrived.size(), 2);
        QCOMPARE(m.count(), 2);
        QVERIFY(!m.items()[0].toMap().contains("pending"));
        QCOMPARE(m.items()[0].toMap()["count"].toInt(), voxels);
        QCOMPARE(m.selected(), 1);
        QCOMPARE(backend.plane(), 0);
        QCOMPARE(backend.slice(), 20);
        // N goes round them.
        m.showNext(1);
        QCOMPARE(m.selected(), 0);
        QCOMPARE(backend.plane(), 1);
        m.showNext(-1);
        QCOMPARE(m.selected(), 1);

        // Saving here isn't taken for a change from outside.
        m.add("ruler", 0, 20, {QPointF(2, 2), QPointF(9, 2)});
        QCOMPARE(m.save(), QString("saved"));
        QTest::qWait(400);
        QCOMPARE(arrived.size(), 2);
        QVERIFY(!m.outside());

        // With a change here that isn't saved, the file's change waits:
        // the list stays, and saving asks first.
        m.add("ruler", 0, 20, {QPointF(3, 3), QPointF(3, 9)});
        QVERIFY(m.unsaved());
        QCOMPARE(runOmari({"measure", path, "--slice", "21", "--ruler", "10,10,12,12"}, &out, &errors), 0);
        QTRY_COMPARE(outside.size(), 1);
        QVERIFY(m.outside());
        QCOMPARE(m.count(), 4);
        QCOMPARE(arrived.size(), 2);
        QVERIFY(m.guarded());
        QCOMPARE(m.save(), QString("guarded"));
        QCOMPARE(sidecar::read(file, sidecar::gridOf(ball)).entries.size(), 4);
        QCOMPARE(m.save(true), QString("saved"));
        QVERIFY(!m.outside());
        QVERIFY(!m.guarded());
        QCOMPARE(sidecar::read(file, sidecar::gridOf(ball)).entries.size(), 4);
        QCOMPARE(sidecar::read(file, sidecar::gridOf(ball)).entries[3].points[1], QPointF(3, 9));

        // One taken out, and all of them.
        QCOMPARE(runOmari({"measure", path, "--remove", "2"}, &out, &errors), 0);
        QTRY_COMPARE(m.count(), 3);
        QCOMPARE(arrived.last()[0].toInt(), -1);
        QVERIFY(!m.items()[0].toMap().contains("pending"));
        QCOMPARE(runOmari({"measure", path, "--clear"}, &out, &errors), 0);
        QTRY_COMPARE(m.count(), 0);
        QVERIFY(!m.unsaved());
        QVERIFY(!grownMask(m));
    }
};

QTEST_MAIN(OmariTests)
#include "omari_tests.moc"
