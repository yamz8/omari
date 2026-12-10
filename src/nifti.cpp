// Reads NIfTI-1 volumes, plain or gzipped, in either byte order.

#include "volume.h"

#include <QtEndian>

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
    QByteArray bytes = file;
    if (gzipped(file)) {
        const QByteArray start = gunzip(file, 348);
        if (start.mid(4, 3) == "n+2")
            return failure("unsupported", "NIfTI-2");
        if (!headerLooksLikeNifti(start))
            return failure("unknown");
        bytes = gunzip(file);
        if (bytes.isEmpty())
            return failure("truncated");
    }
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
    volume.nz = dimensions >= 3 ? std::max<int>(1, r.get<qint16>(46)) : 1;
    if (volume.nx < 1 || volume.ny < 1)
        return failure("unsupported", "NIfTI");
    auto size = [](float mm) { return std::isfinite(mm) && std::abs(mm) > 1e-6f ? double(std::abs(mm)) : 1.0; };
    volume.sx = size(r.real(80));
    volume.sy = size(r.real(84));
    volume.sz = size(r.real(88));
    const QByteArray description = bytes.mid(148, 80);
    volume.description = QString::fromLatin1(description.constData(), qstrnlen(description.constData(), description.size())).trimmed();

    const int type = r.get<qint16>(70);
    int width = 0;
    switch (type) {
    case 2: case 256: width = 1; break;
    case 4: case 512: width = 2; break;
    case 8: case 768: case 16: width = 4; break;
    case 64: width = 8; break;
    default: return failure("unsupported", QString("NIfTI datatype %1").arg(type));
    }

    // A time series or a diffusion set holds several volumes. All of them
    // are kept, up to about two gigabytes of voxels, so stepping between
    // them is instant.
    const qsizetype perVolume = qsizetype(volume.nx) * volume.ny * volume.nz;
    if (dimensions >= 4)
        volume.nt = std::clamp<qsizetype>(r.get<qint16>(48), 1, std::max<qsizetype>(1, 500000000 / perVolume));
    const qsizetype count = perVolume * volume.nt;
    const qsizetype offset = qsizetype(r.real(108));
    if (offset < 348 || count > (bytes.size() - offset) / width)
        return failure("truncated");

    float slope = r.real(112);
    float intercept = r.real(116);
    if (!std::isfinite(slope) || slope == 0 || !std::isfinite(intercept)) {
        slope = 1;
        intercept = 0;
    }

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
    double directions[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    bool oriented = false;
    if (r.get<qint16>(254) > 0) {
        for (int row = 0; row < 3; ++row)
            for (int column = 0; column < 3; ++column)
                directions[row][column] = r.real(280 + row * 16 + column * 4) * (row < 2 ? -1 : 1);
        oriented = true;
    } else if (r.get<qint16>(252) > 0) {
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
        oriented = true;
    }

    LoadResult result;
    result.volume = finish(std::move(volume), directions, oriented);
    return result;
}

}
