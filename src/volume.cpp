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

// Where the patient is in the grid: along each axis, from the first slab to
// the last in which more than a sliver of the voxels stand out from the
// background. Air is noisy, so a slab counts only once a part of it is well
// above the darkest values, and the box is given a little room around it.
void measureContent(Volume &volume) {
    const int n[3] = {volume.nx, volume.ny, volume.nz};
    for (int axis = 0; axis < 3; ++axis) {
        volume.content[axis][0] = 0;
        volume.content[axis][1] = std::max(0, n[axis] - 1);
    }
    // A picture that shows its lowest value white has a bright background.
    if (volume.inverted || volume.voxels.isEmpty() || n[0] < 16 || n[1] < 16 || n[2] < 1)
        return;
    const float threshold = volume.low + 0.15f * (volume.high - volume.low);
    // Every other voxel along each axis says as much as every one.
    const int step[3] = {n[0] >= 64 ? 2 : 1, n[1] >= 64 ? 2 : 1, n[2] >= 64 ? 2 : 1};
    QVector<int> bright[3] = {QVector<int>(n[0], 0), QVector<int>(n[1], 0), QVector<int>(n[2], 0)};
    for (int z = 0; z < n[2]; z += step[2])
        for (int y = 0; y < n[1]; y += step[1]) {
            const float *row = volume.voxels.constData() + (qsizetype(z) * n[1] + y) * n[0];
            for (int x = 0; x < n[0]; x += step[0])
                if (row[x] > threshold) {
                    ++bright[0][x];
                    ++bright[1][y];
                    ++bright[2][z];
                }
        }
    for (int axis = 0; axis < 3; ++axis) {
        const int a = (axis + 1) % 3, b = (axis + 2) % 3;
        // How many voxels of a slab were looked at, and the sliver of them.
        const double slab = double((n[a] + step[a] - 1) / step[a]) * ((n[b] + step[b] - 1) / step[b]);
        const double sliver = std::max(4.0, slab * 0.004);
        int first = -1, last = -1;
        for (int i = 0; i < n[axis]; ++i)
            if (bright[axis][i] > sliver) {
                if (first < 0)
                    first = i;
                last = i;
            }
        if (first < 0)
            continue;
        const int room = std::max(step[axis], int(std::lround(n[axis] * 0.02)));
        volume.content[axis][0] = std::max(0, first - room);
        volume.content[axis][1] = std::min(n[axis] - 1, last + room);
    }
    // A patient fills a fair part of the grid along every axis. A box much
    // smaller than that is around something bright in a patient who is dim
    // beside it (a vessel, an organ that took up a tracer), and fitting the
    // slice to it would cut the rest of the patient off: the whole grid is
    // shown then.
    for (int axis = 0; axis < 3; ++axis)
        if (n[axis] >= 16 && (volume.content[axis][1] - volume.content[axis][0] + 1) * 3 < n[axis]) {
            for (int each = 0; each < 3; ++each) {
                volume.content[each][0] = 0;
                volume.content[each][1] = std::max(0, n[each] - 1);
            }
            break;
        }
}

void measureRange(Volume &volume) {
    // The scan details and the limits on contrast need the full range,
    // including values that the sample for the display window may miss.
    const auto &voxels = volume.voxels;
    float lowest = INFINITY, highest = -INFINITY;
    for (float v : voxels) {
        if (!std::isfinite(v))
            continue;
        lowest = std::min(lowest, v);
        highest = std::max(highest, v);
    }
    if (!(lowest <= highest))
        lowest = 0, highest = 1;
    // One value throughout is given a range to show it in: one more, or
    // for a value so large that one more is the same float, the next step
    // a float takes that is well clear of it.
    if (highest <= lowest) {
        highest = lowest + 1;
        if (highest <= lowest)
            highest = float(double(lowest) + std::abs(double(lowest)) * 1e-5);
        if (!(highest > lowest) || !std::isfinite(highest))
            highest = lowest, lowest = float(double(highest) - std::abs(double(highest)) * 1e-5);
    }
    // Only the percentiles need a histogram. Rotate the sample within each
    // group so an even stride doesn't miss every other column.
    const qsizetype count = voxels.size();
    const qsizetype every = std::max<qsizetype>(1, count / 2000000);
    const int bins = 4096;
    QVector<qsizetype> histogram(bins, 0);
    qsizetype sampled = 0;
    // In doubles: the two ends may be further apart than a float holds.
    const double scale = (bins - 1) / (double(highest) - double(lowest));
    qsizetype offset = 0;
    for (qsizetype i = 0; i < count; i += every) {
        const float v = voxels[std::min(i + offset, count - 1)];
        if (++offset == every)
            offset = 0;
        if (!std::isfinite(v))
            continue;
        ++histogram[std::clamp(int((double(v) - double(lowest)) * scale), 0, bins - 1)];
        ++sampled;
    }
    auto percentile = [&](double fraction) {
        const qsizetype target = qsizetype(sampled * fraction);
        qsizetype seen = 0;
        for (int bin = 0; bin < bins; ++bin) {
            seen += histogram[bin];
            if (seen > target)
                return float(double(lowest) + bin / scale);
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
    measureContent(volume);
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
    if (!(finest > 0) || !std::isfinite(mm.width()) || !std::isfinite(mm.height()))
        return slice;
    // No larger than a picture can be: pixels a thousand times longer than
    // wide are a mistake in the file, and are shown as near to it as fits.
    const double most = 16384;
    const double wide = std::min(most, slice.width() * mm.width() / finest), tall = std::min(most, slice.height() * mm.height() / finest);
    const QSize size(std::max(1, qRound(wide)), std::max(1, qRound(tall)));
    return size == slice.size() ? slice : slice.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}

bool savePng(const QImage &image, const QString &path) {
    // A portal's file filter is only a suggestion. A scan can have any
    // name, and QSaveFile follows a symbolic link to its destination.
    const QFileInfo target(path);
    if (image.isNull() || !path.endsWith(".png", Qt::CaseInsensitive) || target.isSymLink())
        return false;
    if (target.exists()) {
        QFile previous(path);
        if (!target.isFile() || !previous.open(QIODevice::ReadOnly)
            || (!previous.atEnd() && previous.read(8) != "\x89PNG\r\n\x1a\n"))
            return false;
    }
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
