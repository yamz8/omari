#include "volume.h"

#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

#include <algorithm>
#include <cmath>
#include <new>
#include <unistd.h>

namespace scan {

LoadResult failure(const QString &error, const QString &detail) {
    LoadResult result;
    result.error = error;
    result.detail = detail;
    return result;
}

void measureRange(Volume &volume) {
    // The display range comes from a histogram of a sample of the voxels: a
    // few very bright ones (fat, flow, noise spikes) would otherwise leave
    // the rest of the scan nearly black.
    const qsizetype count = volume.voxels.size();
    const qsizetype every = std::max<qsizetype>(1, count / 2000000);
    float lowest = INFINITY, highest = -INFINITY;
    for (qsizetype i = 0; i < count; i += every) {
        const float v = volume.voxels[i];
        if (!std::isfinite(v))
            continue;
        lowest = std::min(lowest, v);
        highest = std::max(highest, v);
    }
    if (!(lowest <= highest))
        lowest = 0, highest = 1;
    if (highest <= lowest)
        highest = lowest + 1;
    const int bins = 4096;
    QVector<qsizetype> histogram(bins, 0);
    qsizetype sampled = 0;
    const double scale = (bins - 1) / double(highest - lowest);
    for (qsizetype i = 0; i < count; i += every) {
        const float v = volume.voxels[i];
        if (!std::isfinite(v))
            continue;
        ++histogram[int((v - lowest) * scale)];
        ++sampled;
    }
    auto percentile = [&](double fraction) {
        const qsizetype target = qsizetype(sampled * fraction);
        qsizetype seen = 0;
        for (int bin = 0; bin < bins; ++bin) {
            seen += histogram[bin];
            if (seen > target)
                return float(lowest + bin / scale);
        }
        return highest;
    };
    volume.min = lowest;
    volume.max = highest;
    volume.low = percentile(0.005);
    volume.high = percentile(0.995);
    if (volume.high <= volume.low) {
        volume.low = lowest;
        volume.high = highest;
    }
}

std::shared_ptr<const Volume> finish(Volume in, const double directions[3][3], bool oriented) {
    // Give each patient axis the voxel axis that runs most along it, taking
    // the strongest pairs first so that an oblique scan still uses each once.
    int source[3] = {0, 1, 2};
    bool flip[3] = {false, false, false};
    if (oriented) {
        bool axisTaken[3] = {false, false, false};
        bool voxelTaken[3] = {false, false, false};
        for (int round = 0; round < 3; ++round) {
            double best = -1;
            int bestAxis = 0, bestVoxel = 0;
            for (int a = 0; a < 3; ++a) {
                for (int v = 0; v < 3; ++v) {
                    if (axisTaken[a] || voxelTaken[v])
                        continue;
                    if (std::abs(directions[a][v]) > best) {
                        best = std::abs(directions[a][v]);
                        bestAxis = a;
                        bestVoxel = v;
                    }
                }
            }
            axisTaken[bestAxis] = voxelTaken[bestVoxel] = true;
            source[bestAxis] = bestVoxel;
            flip[bestAxis] = directions[bestAxis][bestVoxel] < 0;
        }
    }

    auto out = std::make_shared<Volume>();
    const int size[3] = {in.nx, in.ny, in.nz};
    const double spacing[3] = {in.sx, in.sy, in.sz};
    const int count[3] = {in.nx, in.ny, in.nz};
    // Along an axis with no known size there is no telling where the scan
    // lies, unless it is a single voxel across.
    bool placeable = true;
    for (int v = 0; v < 3; ++v)
        placeable = placeable && (in.sized[v] || count[v] == 1);
    const qsizetype stride[3] = {1, in.nx, qsizetype(in.nx) * in.ny};
    out->nx = size[source[0]];
    out->ny = size[source[1]];
    out->nz = size[source[2]];
    out->sx = spacing[source[0]];
    out->sy = spacing[source[1]];
    out->sz = spacing[source[2]];
    for (int a = 0; a < 3; ++a)
        out->sized[a] = in.sized[source[a]];
    out->nt = in.nt;
    out->oriented = oriented;
    out->inverted = in.inverted;
    out->windows = std::move(in.windows);
    out->description = in.description;
    out->modality = in.modality;
    out->details = std::move(in.details);

    // A flipped axis starts from the file's last voxel along it, so the
    // origin moves to that end. The file's own direction is followed there,
    // so the corner is where it truly lies even in an oblique scan.
    out->located = in.located && oriented && placeable;
    std::copy_n(in.origin, 3, out->origin);
    // Each turned axis keeps the way its file axis truly runs, flipped with it.
    for (int a = 0; a < 3 && oriented; ++a) {
        const int v = source[a];
        const double length = std::hypot(directions[0][v], directions[1][v], directions[2][v]);
        if (length <= 0)
            continue;
        for (int b = 0; b < 3; ++b)
            out->axes[a][b] = directions[b][v] / length * (flip[a] ? -1 : 1);
    }
    for (int a = 0; a < 3 && out->located; ++a) {
        if (!flip[a])
            continue;
        const int v = source[a];
        const double length = std::hypot(directions[0][v], directions[1][v], directions[2][v]);
        if (length <= 0)
            continue;
        for (int b = 0; b < 3; ++b)
            out->origin[b] += directions[b][v] / length * spacing[v] * (size[v] - 1);
    }

    const bool unchanged = source[0] == 0 && source[1] == 1 && source[2] == 2 && !flip[0] && !flip[1] && !flip[2];
    if (unchanged) {
        out->voxels = std::move(in.voxels);
    } else {
        out->voxels.resize(in.voxels.size());
        qsizetype base = 0;
        qsizetype step[3];
        for (int a = 0; a < 3; ++a) {
            step[a] = flip[a] ? -stride[source[a]] : stride[source[a]];
            if (flip[a])
                base += (size[source[a]] - 1) * stride[source[a]];
        }
        float *to = out->voxels.data();
        for (int t = 0; t < in.nt; ++t) {
            const float *from = in.voxels.constData() + t * stride[2] * in.nz;
            for (int z = 0; z < out->nz; ++z) {
                for (int y = 0; y < out->ny; ++y) {
                    const float *p = from + base + z * step[2] + y * step[1];
                    for (int x = 0; x < out->nx; ++x, p += step[0])
                        *to++ = *p;
                }
            }
        }
    }

    measureRange(*out);
    return out;
}


int sliceCount(const Volume &v, int plane) {
    return plane == 0 ? v.nz : plane == 1 ? v.ny : v.nx;
}

QSizeF pixelSize(const Volume &v, int plane) {
    return plane == 0 ? QSizeF(v.sx, v.sy) : plane == 1 ? QSizeF(v.sx, v.sz) : QSizeF(v.sy, v.sz);
}

bool inMillimeters(const Volume &v, int plane) {
    return v.sized[plane == 2 ? 1 : 0] && v.sized[plane == 0 ? 1 : 2];
}

bool fitsInMemory(qint64 voxels) {
    const long pages = sysconf(_SC_PHYS_PAGES), size = sysconf(_SC_PAGESIZE);
    return pages <= 0 || size <= 0 || voxels <= qint64(pages) * size / qint64(sizeof(float));
}

QImage renderSlice(const Volume &v, int plane, int at, int time, double level, double width) {
    const int w = plane == 2 ? v.ny : v.nx;
    const int h = plane == 0 ? v.ny : v.nz;
    QImage image(w, h, QImage::Format_Grayscale8);
    const double low = level - width / 2;
    const double scale = 255.0 / width;
    for (int row = 0; row < h; ++row) {
        uchar *line = image.scanLine(row);
        for (int column = 0; column < w; ++column) {
            // The head is at the top of a coronal or sagittal slice, so those
            // read the volume from its last z down.
            const float value = plane == 0   ? v.at(column, row, at, time)
                                : plane == 1 ? v.at(column, at, v.nz - 1 - row, time)
                                             : v.at(at, column, v.nz - 1 - row, time);
            // A voxel with no value, such as where a resampled scan doesn't
            // reach, is black.
            const double gray = (value - low) * scale;
            const double shown = std::clamp(gray, 0.0, 255.0);
            line[column] = std::isnan(gray) ? 0 : uchar(v.inverted ? 255.0 - shown : shown);
        }
    }
    return image;
}

QImage squarePixels(const Volume &volume, int plane, const QImage &slice) {
    // The finer of the two spacings sets the pixel, so nothing is thrown away.
    const QSizeF mm = pixelSize(volume, plane);
    const double finest = std::min(mm.width(), mm.height());
    const QSize size(qRound(slice.width() * mm.width() / finest), qRound(slice.height() * mm.height() / finest));
    return size == slice.size() ? slice : slice.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}

bool savePng(const QImage &image, const QString &path) {
    QSaveFile file(path);
    // Where no temporary file can be written, fail rather than write over
    // whatever is there in place.
    file.setDirectWriteFallback(false);
    return file.open(QIODevice::WriteOnly) && image.save(&file, "PNG") && file.commit();
}

}

namespace {

LoadResult readScan(const QString &path, const QString &seriesId) {
    const QFileInfo info(path);
    if (!info.exists() || !info.isReadable())
        return scan::failure("missing", info.fileName());
    if (info.isDir())
        return scan::loadDicom(path, true, seriesId);

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return scan::failure("missing", info.fileName());
    const QByteArray start = file.peek(352);
    if (scan::looksLikeNifti(start))
        return scan::loadNifti(file.readAll());
    file.close();
    return scan::loadDicom(path, false, seriesId);
}

}

LoadResult loadScan(const QString &path, const QString &seriesId) {
    // A scan larger than the memory left, or a damaged file claiming to be
    // one, is reported like any other that can't be read.
    try {
        return readScan(path, seriesId);
    } catch (const std::bad_alloc &) {
        return scan::failure("too-large", QFileInfo(path).fileName());
    }
}
