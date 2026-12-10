#include "volume.h"

#include <QFile>
#include <QFileInfo>

#include <algorithm>
#include <cmath>

namespace scan {

LoadResult failure(const QString &error, const QString &detail) {
    LoadResult result;
    result.error = error;
    result.detail = detail;
    return result;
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
    const qsizetype stride[3] = {1, in.nx, qsizetype(in.nx) * in.ny};
    out->nx = size[source[0]];
    out->ny = size[source[1]];
    out->nz = size[source[2]];
    out->sx = spacing[source[0]];
    out->sy = spacing[source[1]];
    out->sz = spacing[source[2]];
    out->nt = in.nt;
    out->oriented = oriented;
    out->description = in.description;
    out->modality = in.modality;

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

    // The display range comes from a histogram of a sample of the voxels: a
    // few very bright ones (fat, flow, noise spikes) would otherwise leave
    // the rest of the scan nearly black.
    const qsizetype count = out->voxels.size();
    const qsizetype every = std::max<qsizetype>(1, count / 2000000);
    float lowest = INFINITY, highest = -INFINITY;
    for (qsizetype i = 0; i < count; i += every) {
        const float v = out->voxels[i];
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
        const float v = out->voxels[i];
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
    out->min = lowest;
    out->max = highest;
    out->low = percentile(0.005);
    out->high = percentile(0.995);
    if (out->high <= out->low) {
        out->low = lowest;
        out->high = highest;
    }
    return out;
}

}

LoadResult loadScan(const QString &path, const QString &seriesId) {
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
