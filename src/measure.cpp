// Measures on a volume, and puts one scan on another's grid. Everything here
// works in the turned grid, whose axes run along the patient's left,
// posterior and superior.

#include "volume.h"

#include <QtConcurrent>

#include <algorithm>
#include <cmath>
#include <numeric>

namespace {

// A point on a slice, given in its pixels, in millimeters across and down.
QPointF millimeters(const Volume &volume, int plane, QPointF pixel) {
    const QSizeF mm = scan::pixelSize(volume, plane);
    return {pixel.x() * mm.width(), pixel.y() * mm.height()};
}

// Where each voxel of one axis of the new grid falls on the same axis of the
// scan being sampled: the two voxels around it and how far it is from the
// first. One that falls outside is marked so.
struct Step {
    int from = 0, to = 0;
    float weight = 0;
    bool inside = false;
};

// `start` is where the new grid's first voxel falls in the scan's voxels,
// and `stride` how many of the scan's voxels one of the new grid's spans.
QVector<Step> steps(int count, double start, double stride, int size) {
    QVector<Step> out(count);
    for (int i = 0; i < count; ++i) {
        const double at = start + i * stride;
        Step &step = out[i];
        // A voxel fills half a voxel either side of its centre, so a point
        // that close to the edge is still inside, and takes the edge's value.
        step.inside = at >= -0.5 && at <= size - 0.5;
        const double clamped = std::clamp(at, 0.0, double(size - 1));
        step.from = std::min(int(std::floor(clamped)), size - 1);
        step.to = std::min(step.from + 1, size - 1);
        step.weight = float(clamped - step.from);
    }
    return out;
}

// Between two values. A point right on a voxel takes it as it is, without
// reading its neighbour, which may be missing or not a number.
float mix(float a, float b, float weight) {
    return weight == 0 ? a : a + (b - a) * weight;
}

}

namespace scan {

std::array<double, 3> toPatient(const Volume &v, double x, double y, double z) {
    return {v.origin[0] + x * v.sx, v.origin[1] + y * v.sy, v.origin[2] + z * v.sz};
}

std::array<double, 3> toVoxel(const Volume &v, const std::array<double, 3> &mm) {
    return {(mm[0] - v.origin[0]) / v.sx, (mm[1] - v.origin[1]) / v.sy, (mm[2] - v.origin[2]) / v.sz};
}

RegionStats ellipseStats(const Volume &v, int plane, int slice, int time, double centerColumn, double centerRow,
                         double radiusColumns, double radiusRows) {
    RegionStats stats;
    if (slice < 0 || slice >= sliceCount(v, plane) || time < 0 || time >= v.nt || !(radiusColumns > 0)
        || !(radiusRows > 0))
        return stats;
    const QSizeF mm = pixelSize(v, plane);
    stats.areaMm2 = M_PI * radiusColumns * mm.width() * radiusRows * mm.height();

    const int width = plane == 2 ? v.ny : v.nx;
    const int height = plane == 0 ? v.ny : v.nz;
    // Only the pixels whose centres could lie inside are looked at.
    const int left = std::max(0, int(std::floor(centerColumn - radiusColumns)));
    const int right = std::min(width - 1, int(std::ceil(centerColumn + radiusColumns)));
    const int top = std::max(0, int(std::floor(centerRow - radiusRows)));
    const int bottom = std::min(height - 1, int(std::ceil(centerRow + radiusRows)));

    // Welford's running mean and spread, which stay accurate over many
    // voxels of large values where summing squares would not.
    double mean = 0, spread = 0;
    double lowest = INFINITY, highest = -INFINITY;
    for (int row = top; row <= bottom; ++row) {
        const double dy = (row + 0.5 - centerRow) / radiusRows;
        for (int column = left; column <= right; ++column) {
            const double dx = (column + 0.5 - centerColumn) / radiusColumns;
            if (dx * dx + dy * dy > 1)
                continue;
            // Laid out as renderSlice lays the slice out: the head at the top
            // of a coronal or sagittal one.
            const float value = plane == 0   ? v.at(column, row, slice, time)
                                : plane == 1 ? v.at(column, slice, v.nz - 1 - row, time)
                                             : v.at(slice, column, v.nz - 1 - row, time);
            if (!std::isfinite(value))
                continue;
            ++stats.count;
            const double delta = value - mean;
            mean += delta / stats.count;
            spread += delta * (value - mean);
            lowest = std::min(lowest, double(value));
            highest = std::max(highest, double(value));
        }
    }
    if (stats.count == 0)
        return stats;
    stats.mean = mean;
    stats.sd = stats.count > 1 ? std::sqrt(spread / (stats.count - 1)) : 0;
    stats.min = lowest;
    stats.max = highest;
    return stats;
}

double distance(const Volume &volume, int plane, QPointF a, QPointF b) {
    const QPointF d = millimeters(volume, plane, b) - millimeters(volume, plane, a);
    return std::hypot(d.x(), d.y());
}

double angle(const Volume &volume, int plane, QPointF a, QPointF vertex, QPointF b) {
    const QPointF at = millimeters(volume, plane, vertex);
    const QPointF u = millimeters(volume, plane, a) - at;
    const QPointF w = millimeters(volume, plane, b) - at;
    if ((u.x() == 0 && u.y() == 0) || (w.x() == 0 && w.y() == 0))
        return 0;
    // atan2 of the cross and dot products stays exact near 0 and 180
    // degrees, where acos of the dot product loses its digits.
    const double cross = u.x() * w.y() - u.y() * w.x();
    const double dot = u.x() * w.x() + u.y() * w.y();
    return std::atan2(std::abs(cross), dot) * 180 / M_PI;
}

std::shared_ptr<const Volume> resample(const Volume &moving, const Volume &fixed, int time) {
    auto out = std::make_shared<Volume>();
    out->nx = fixed.nx;
    out->ny = fixed.ny;
    out->nz = fixed.nz;
    out->sx = fixed.sx;
    out->sy = fixed.sy;
    out->sz = fixed.sz;
    out->nt = 1;
    out->oriented = fixed.oriented;
    out->located = fixed.located;
    std::copy_n(fixed.origin, 3, out->origin);
    out->description = moving.description;
    out->modality = moving.modality;
    out->details = moving.details;

    // Both grids run along the patient's axes, so each axis is worked out on
    // its own: where the fixed grid's first voxel falls in the moving one's,
    // and how far one step goes. Without both positions, the centres meet.
    const int fixedSize[3] = {fixed.nx, fixed.ny, fixed.nz};
    const int movingSize[3] = {moving.nx, moving.ny, moving.nz};
    const double fixedSpacing[3] = {fixed.sx, fixed.sy, fixed.sz};
    const double movingSpacing[3] = {moving.sx, moving.sy, moving.sz};
    const bool located = fixed.located && moving.located;
    QVector<Step> axis[3];
    for (int a = 0; a < 3; ++a) {
        const double first = located ? (fixed.origin[a] - moving.origin[a]) / movingSpacing[a]
                                     : (movingSize[a] - 1) / 2.0 - (fixedSize[a] - 1) / 2.0 * fixedSpacing[a] / movingSpacing[a];
        axis[a] = steps(fixedSize[a], first, fixedSpacing[a] / movingSpacing[a], movingSize[a]);
    }

    out->voxels.resize(qsizetype(out->nx) * out->ny * out->nz);
    if (moving.nx < 1 || moving.ny < 1 || moving.nz < 1 || moving.voxels.isEmpty()) {
        out->voxels.fill(0);
        measureRange(*out);
        return out;
    }
    const int t = std::clamp(time, 0, moving.nt - 1);
    const qsizetype row = moving.nx, plane = qsizetype(moving.nx) * moving.ny;
    const float *from = moving.voxels.constData() + t * plane * moving.nz;
    const float outside = moving.min;
    float *to = out->voxels.data();

    // Each slice of the new grid is filled on its own, side by side.
    QList<int> slices(out->nz);
    std::iota(slices.begin(), slices.end(), 0);
    QtConcurrent::blockingMap(slices, [&](int z) {
        const Step &sz = axis[2][z];
        float *line = to + qsizetype(z) * out->ny * out->nx;
        for (int y = 0; y < out->ny; ++y) {
            const Step &sy = axis[1][y];
            for (int x = 0; x < out->nx; ++x, ++line) {
                const Step &sx = axis[0][x];
                if (!sz.inside || !sy.inside || !sx.inside) {
                    *line = outside;
                    continue;
                }
                auto across = [&](int yi, int zi) {
                    const float *p = from + zi * plane + yi * row;
                    return mix(p[sx.from], p[sx.to], sx.weight);
                };
                auto down = [&](int zi) { return mix(across(sy.from, zi), across(sy.to, zi), sy.weight); };
                *line = mix(down(sz.from), down(sz.to), sz.weight);
            }
        }
    });
    measureRange(*out);
    return out;
}

}
