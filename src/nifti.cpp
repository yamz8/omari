// Reads NIfTI-1 volumes, plain or gzipped, in either byte order.

#include "volume.h"

#include <QtEndian>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <zlib.h>

namespace {

bool gzipped(const QByteArray &bytes) {
    return bytes.size() > 2 && uchar(bytes[0]) == 0x1f && uchar(bytes[1]) == 0x8b;
}

// Inflates a gzip stream, stopping at `limit` bytes when one is given, which
// is how the header is read without unpacking the whole file.
QByteArray gunzip(const QByteArray &bytes, qsizetype limit = -1) {
    z_stream stream;
    std::memset(&stream, 0, sizeof(stream));
    if (inflateInit2(&stream, 16 + MAX_WBITS) != Z_OK)
        return {};
    QByteArray out;
    stream.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(bytes.constData()));
    stream.avail_in = uInt(std::min<qsizetype>(bytes.size(), UINT_MAX));
    qsizetype consumed = stream.avail_in;
    char chunk[1 << 16];
    int status = Z_OK;
    while (status != Z_STREAM_END && (limit < 0 || out.size() < limit)) {
        if (stream.avail_in == 0 && consumed < bytes.size()) {
            const qsizetype more = std::min<qsizetype>(bytes.size() - consumed, UINT_MAX);
            stream.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(bytes.constData() + consumed));
            stream.avail_in = uInt(more);
            consumed += more;
        }
        stream.next_out = reinterpret_cast<Bytef *>(chunk);
        stream.avail_out = sizeof(chunk);
        status = inflate(&stream, Z_NO_FLUSH);
        if (status != Z_OK && status != Z_STREAM_END)
            break;
        const qsizetype made = sizeof(chunk) - stream.avail_out;
        if (made == 0 && stream.avail_in == 0)
            break;
        out.append(chunk, made);
    }
    inflateEnd(&stream);
    // A stream that ends early is a truncated file, unless only its start was asked for.
    if (status != Z_STREAM_END && limit < 0)
        return {};
    return out;
}

// A fixed-size text field of the header, which need not end in a zero.
QString field(const QByteArray &bytes, qsizetype at, qsizetype size) {
    const QByteArray raw = bytes.mid(at, size);
    return QString::fromLatin1(raw.constData(), qstrnlen(raw.constData(), raw.size())).trimmed();
}

QString typeName(int type) {
    switch (type) {
    case 2: return "uint8";
    case 256: return "int8";
    case 4: return "int16";
    case 512: return "uint16";
    case 8: return "int32";
    case 768: return "uint32";
    case 16: return "float32";
    case 64: return "float64";
    }
    return {};
}

// What the coordinates of a qform or sform code are relative to.
QString spaceName(int code) {
    switch (code) {
    case 1: return "scanner";
    case 2: return "aligned";
    case 3: return "talairach";
    case 4: return "mni";
    case 5: return "template";
    }
    return {};
}

bool headerLooksLikeNifti(const QByteArray &header) {
    if (header.size() < 348)
        return false;
    const QByteArray magic = header.mid(344, 3);
    return magic == "n+1" || magic == "ni1";
}

struct Reader {
    const char *data;
    bool swap;

    template <typename T> T get(qsizetype offset) const {
        T value;
        std::memcpy(&value, data + offset, sizeof(T));
        return swap ? qbswap(value) : value;
    }
    float real(qsizetype offset) const {
        const quint32 bits = get<quint32>(offset);
        float value;
        std::memcpy(&value, &bits, 4);
        return value;
    }
    double real64(qsizetype offset) const {
        const quint64 bits = get<quint64>(offset);
        double value;
        std::memcpy(&value, &bits, 8);
        return value;
    }
};

}

namespace scan {

bool looksLikeNifti(const QByteArray &start) {
    if (gzipped(start)) {
        // Only a NIfTI file is expected to arrive gzipped, and only part of
        // its first block is here, so the name of the format is settled when
        // the whole file is unpacked.
        return true;
    }
    return headerLooksLikeNifti(start) || start.mid(4, 3) == "n+2";
}

LoadResult loadNifti(const QByteArray &file) {
    // Check the shape before unpacking a series we cannot keep in memory.
    const bool compressed = gzipped(file);
    QByteArray bytes = compressed ? gunzip(file, 348) : file;
    if (bytes.size() >= 8 && bytes.mid(4, 3) == "n+2")
        return failure("unsupported", "NIfTI-2");
    if (!headerLooksLikeNifti(bytes))
        return failure("unknown");
    if (bytes.mid(344, 3) == "ni1")
        return failure("unsupported", "NIfTI .hdr/.img");

    Reader r{bytes.constData(), false};
    if (r.get<qint32>(0) != 348) {
        r.swap = true;
        if (r.get<qint32>(0) != 348)
            return failure("unknown");
    }

    const int dimensions = r.get<qint16>(40);
    if (dimensions < 2 || dimensions > 7)
        return failure("unsupported", "NIfTI");
    Volume volume;
    volume.nx = r.get<qint16>(42);
    volume.ny = r.get<qint16>(44);
    volume.nz = dimensions >= 3 ? r.get<qint16>(46) : 1;
    volume.nt = dimensions >= 4 ? r.get<qint16>(48) : 1;
    if (volume.nx < 1 || volume.ny < 1 || volume.nz < 0 || volume.nt < 0)
        return failure("truncated");
    // Some writers put zero in unused axes beyond the image's two sides.
    // A real extra component, though, would be silently left out.
    volume.nz = std::max(1, volume.nz);
    volume.nt = std::max(1, volume.nt);
    for (int axis = 5; axis <= dimensions; ++axis) {
        const int size = r.get<qint16>(40 + axis * 2);
        if (size < 0)
            return failure("truncated");
        if (size > 1)
            return failure("unsupported", QString("NIfTI %1D").arg(dimensions));
    }
    const int sform = r.get<qint16>(254), qform = r.get<qint16>(252);
    // Lengths are in the unit the header names, or in millimeters when it
    // names none: meters, or the microns of a small animal's scan.
    const int lengthUnit = uchar(bytes[123]) & 0x07;
    double toMm = lengthUnit == 1 ? 1000 : lengthUnit == 3 ? 0.001 : 1;
    // Some converters write millimeters and name meters. No voxel is ten
    // centimeters across, so one that large is taken as millimeters.
    if (lengthUnit == 1 && std::abs(r.real(80)) >= 0.1f)
        toMm = 1;
    double *const sizes[3] = {&volume.sx, &volume.sy, &volume.sz};
    for (int axis = 0; axis < 3; ++axis) {
        double size = std::abs(double(r.real(80 + axis * 4)));
        // Without a size of its own, a voxel is as large as the step the
        // sform takes along it.
        if (!(std::isfinite(size) && size > 1e-9) && sform > 0)
            size = std::hypot(double(r.real(280 + axis * 4)), double(r.real(296 + axis * 4)), double(r.real(312 + axis * 4)));
        volume.sized[axis] = std::isfinite(size) && size > 1e-9;
        *sizes[axis] = volume.sized[axis] ? size * toMm : 1;
    }
    volume.description = field(bytes, 148, 80);

    const int type = r.get<qint16>(70);
    int width = 0;
    switch (type) {
    case 2: case 256: width = 1; break;
    case 4: case 512: width = 2; break;
    case 8: case 768: case 16: width = 4; break;
    case 64: width = 8; break;
    default: return failure("unsupported", QString("NIfTI datatype %1").arg(type));
    }

    // Keep the whole series or report the limit. A shorter run would give
    // a different time curve without any sign that volumes were missing.
    const qsizetype count = qsizetype(volume.nx) * volume.ny * volume.nz * volume.nt;
    constexpr qsizetype maxSeriesVoxels = 500000000; // Two gigabytes of floats.
    if ((volume.nt > 1 && count > maxSeriesVoxels) || !fitsInMemory(count))
        return failure("too-large");
    if (compressed) {
        bytes = gunzip(file);
        if (bytes.isEmpty())
            return failure("truncated");
        r.data = bytes.constData();
    }
    const qsizetype offset = qsizetype(r.real(108));
    if (offset < 348 || count > (bytes.size() - offset) / width)
        return failure("truncated");

    float slope = r.real(112);
    float intercept = r.real(116);
    if (!std::isfinite(slope) || slope == 0 || !std::isfinite(intercept)) {
        slope = 1;
        intercept = 0;
    }

    // The range the header asks to be shown with, in the values as scaled.
    const double most = r.real(124), least = r.real(128);
    if (std::isfinite(most) && std::isfinite(least) && most > least)
        volume.windows << ValueWindow{{}, most - least, (most + least) / 2};

    volume.voxels.resize(count);
    float *to = volume.voxels.data();
    for (qsizetype i = 0; i < count; ++i) {
        const qsizetype at = offset + i * width;
        double v = 0;
        switch (type) {
        case 2: v = uchar(bytes[at]); break;
        case 256: v = qint8(bytes[at]); break;
        case 4: v = r.get<qint16>(at); break;
        case 512: v = r.get<quint16>(at); break;
        case 8: v = r.get<qint32>(at); break;
        case 768: v = r.get<quint32>(at); break;
        case 16: v = r.real(at); break;
        case 64: v = r.real64(at); break;
        }
        to[i] = float(v * slope + intercept);
    }

    // NIfTI's axes point right, anterior, superior; the viewer's point left,
    // posterior, superior, so the first two rows change sign.
    // The origin is the last column of the same transform, and changes sign
    // the same way.
    double directions[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    bool oriented = false;
    if (sform > 0) {
        for (int row = 0; row < 3; ++row) {
            for (int column = 0; column < 3; ++column)
                directions[row][column] = r.real(280 + row * 16 + column * 4) * (row < 2 ? -1 : 1);
            volume.origin[row] = r.real(280 + row * 16 + 12) * (row < 2 ? -1 : 1);
        }
        oriented = true;
    } else if (qform > 0) {
        const double b = r.real(256), c = r.real(260), d = r.real(264);
        const double a = std::sqrt(std::max(0.0, 1.0 - (b * b + c * c + d * d)));
        const double qfac = r.real(76) < 0 ? -1 : 1;
        const double rotation[3][3] = {
            {a * a + b * b - c * c - d * d, 2 * (b * c - a * d), 2 * (b * d + a * c)},
            {2 * (b * c + a * d), a * a + c * c - b * b - d * d, 2 * (c * d - a * b)},
            {2 * (b * d - a * c), 2 * (c * d + a * b), a * a + d * d - c * c - b * b}};
        for (int row = 0; row < 3; ++row)
            for (int column = 0; column < 3; ++column)
                directions[row][column] = rotation[row][column] * (column == 2 ? qfac : 1) * (row < 2 ? -1 : 1);
        for (int row = 0; row < 3; ++row)
            volume.origin[row] = r.real(268 + row * 4) * (row < 2 ? -1 : 1);
        oriented = true;
    }
    for (double &mm : volume.origin)
        mm *= toMm;
    volume.located = oriented && std::all_of(volume.origin, volume.origin + 3, [](double mm) { return std::isfinite(mm); });
    if (!volume.located)
        std::fill_n(volume.origin, 3, 0.0);

    // NIfTI says little about how the scan was made, but what it does say is
    // kept, in the order volume.h lists the keys.
    auto detail = [&](const QString &key, const QString &value) {
        if (!value.isEmpty())
            volume.details << Detail{key, value};
    };
    detail("description", volume.description);
    // The time between volumes is pixdim[4], in the unit the header names;
    // one that names none is taken to be in seconds, as FSL and SPM write it.
    const float step = r.real(92);
    const int timeUnit = uchar(bytes[123]) & 0x38;
    double toMs = timeUnit == 0 || timeUnit == 8 ? 1000 : timeUnit == 16 ? 1 : timeUnit == 24 ? 0.001 : 0;
    // Some converters write milliseconds and name seconds. No scan waits
    // minutes between volumes, so a step that long is taken as milliseconds.
    if (toMs == 1000 && step > 100)
        toMs = 1;
    if (volume.nt > 1 && std::isfinite(step) && step > 0 && toMs > 0)
        // A float holds about seven digits; more would print its rounding.
        detail("tr", QString::number(step * toMs, 'g', 7));
    detail("data-type", typeName(type));
    detail("space", spaceName(sform > 0 ? sform : qform));
    detail("intent", field(bytes, 328, 16));
    detail("aux-file", field(bytes, 228, 24));

    LoadResult result;
    result.volume = finish(std::move(volume), directions, oriented);
    return result;
}

}
