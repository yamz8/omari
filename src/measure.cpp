// Measures on a volume, and puts one scan on another's grid. Everything here
// works in the turned grid, whose axes run along the patient's left,
// posterior and superior.

#include "volume.h"

#include <QtConcurrent>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

namespace {

// What a pixel of a slice counts for in a measurement: its size in
// millimeters, or one pixel where the file doesn't give that both ways.
// Mixing the two would give a length in neither.
QSizeF unitSize(const Volume &volume, int plane) {
    return scan::inMillimeters(volume, plane) ? scan::pixelSize(volume, plane) : QSizeF(1, 1);
}

// A point on a slice, given in its pixels, in those units across and down.
QPointF measured(const Volume &volume, int plane, QPointF pixel) {
    const QSizeF size = unitSize(volume, plane);
    return {pixel.x() * size.width(), pixel.y() * size.height()};
}

// The grid's voxel steps in the patient: column a is how far, in
// millimeters along left, posterior and superior, one voxel along axis a goes.
using Matrix = std::array<std::array<double, 3>, 3>;

Matrix voxelSteps(const Volume &v) {
    const double spacing[3] = {v.sx, v.sy, v.sz};
    Matrix m;
    for (int b = 0; b < 3; ++b)
        for (int a = 0; a < 3; ++a)
            m[b][a] = v.axes[a][b] * spacing[a];
    return m;
}

// The inverse of a matrix, or nothing when it has none (axes that don't
// span the space, which no scan that reads has).
bool invert(const Matrix &m, Matrix *out) {
    const double det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1])
                       - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0])
                       + m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    if (!(std::abs(det) > 1e-12))
        return false;
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) {
            // The cofactor of (c, r), which the adjugate puts at (r, c).
            const int r1 = (c + 1) % 3, r2 = (c + 2) % 3, c1 = (r + 1) % 3, c2 = (r + 2) % 3;
            (*out)[r][c] = (m[r1][c1] * m[r2][c2] - m[r1][c2] * m[r2][c1]) / det;
        }
    return true;
}

// Between two values. A point right on a voxel takes it as it is, without
// mixing in its neighbour, which may be missing or not a number.
float mix(float a, float b, float weight) {
    return weight == 0 ? a : a + (b - a) * weight;
}

// Where along one axis of a scan a point falls: the two voxels around it and
// how far it is from the first.
struct Along {
    int from = 0, to = 0;
    float weight = 0;
};

Along along(double at, int size) {
    Along a;
    const double clamped = std::clamp(at, 0.0, double(size - 1));
    a.from = std::min(int(std::floor(clamped)), size - 1);
    a.to = std::min(a.from + 1, size - 1);
    a.weight = float(clamped - a.from);
    return a;
}

}

namespace scan {

std::array<double, 3> toPatient(const Volume &v, double x, double y, double z) {
    const Matrix m = voxelSteps(v);
    std::array<double, 3> mm;
    for (int b = 0; b < 3; ++b)
        mm[b] = v.origin[b] + m[b][0] * x + m[b][1] * y + m[b][2] * z;
    return mm;
}

std::array<double, 3> toVoxel(const Volume &v, const std::array<double, 3> &mm) {
    Matrix inverse;
    if (!invert(voxelSteps(v), &inverse))
        return {0, 0, 0};
    std::array<double, 3> voxel;
    for (int a = 0; a < 3; ++a)
        voxel[a] = inverse[a][0] * (mm[0] - v.origin[0]) + inverse[a][1] * (mm[1] - v.origin[1])
                   + inverse[a][2] * (mm[2] - v.origin[2]);
    return voxel;
}

RegionStats ellipseStats(const Volume &v, int plane, int slice, int time, double centerColumn, double centerRow,
                         double radiusColumns, double radiusRows) {
    RegionStats stats;
    if (slice < 0 || slice >= sliceCount(v, plane) || time < 0 || time >= v.nt || !(radiusColumns > 0)
        || !(radiusRows > 0))
        return stats;
    const QSizeF size = unitSize(v, plane);
    stats.area = M_PI * radiusColumns * size.width() * radiusRows * size.height();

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
    const QPointF d = measured(volume, plane, b) - measured(volume, plane, a);
    return std::hypot(d.x(), d.y());
}

double angle(const Volume &volume, int plane, QPointF a, QPointF vertex, QPointF b) {
    const QPointF at = measured(volume, plane, vertex);
    const QPointF u = measured(volume, plane, a) - at;
    const QPointF w = measured(volume, plane, b) - at;
    if ((u.x() == 0 && u.y() == 0) || (w.x() == 0 && w.y() == 0))
        return 0;
    // atan2 of the cross and dot products stays exact near 0 and 180
    // degrees, where acos of the dot product loses its digits.
    const double cross = u.x() * w.y() - u.y() * w.x();
    const double dot = u.x() * w.x() + u.y() * w.y();
    return std::atan2(std::abs(cross), dot) * 180 / M_PI;
}

Affine placement(const Volume &moving, const Volume &fixed, const Rigid *moved) {
    // Fixed voxel v falls at map * v in the moving scan's voxels. Placed in
    // the patient, that follows both grids' true directions, so two scans tilted differently
    // still meet where they should. Without both positions, the centres
    // meet and the grids are taken to run the same way.
    const int fixedSize[3] = {fixed.nx, fixed.ny, fixed.nz};
    const int movingSize[3] = {moving.nx, moving.ny, moving.nz};
    const double fixedSpacing[3] = {fixed.sx, fixed.sy, fixed.sz};
    const double movingSpacing[3] = {moving.sx, moving.sy, moving.sz};
    Affine map{};
    Matrix toMoving;
    if (fixed.located && moving.located && invert(voxelSteps(moving), &toMoving)) {
        const Matrix across = voxelSteps(fixed);
        for (int b = 0; b < 3; ++b) {
            for (int c = 0; c < 3; ++c)
                map[b][3] += toMoving[b][c] * (fixed.origin[c] - moving.origin[c]);
            for (int a = 0; a < 3; ++a)
                for (int c = 0; c < 3; ++c)
                    map[b][a] += toMoving[b][c] * across[c][a];
        }
    } else {
        for (int a = 0; a < 3; ++a) {
            map[a][a] = fixedSpacing[a] / movingSpacing[a];
            map[a][3] = (movingSize[a] - 1) / 2.0 - (fixedSize[a] - 1) / 2.0 * map[a][a];
        }
    }
    Matrix toFixed;
    if (!moved || !invert(voxelSteps(fixed), &toFixed))
        return map;
    // Moved, a fixed voxel goes to the patient, is moved there, comes back
    // to the fixed grid where the files would have it, and is placed as
    // above: map * toFixed * (moved * (steps * v + origin) - origin).
    const Matrix steps = voxelSteps(fixed);
    Affine inPatient{};
    for (int b = 0; b < 3; ++b) {
        for (int a = 0; a < 3; ++a)
            for (int c = 0; c < 3; ++c)
                inPatient[b][a] += moved->rotation[b][c] * steps[c][a];
        // Where voxel 0 goes: rotation * (origin - centre) + centre + shift.
        inPatient[b][3] = moved->centre[b] + moved->shift[b];
        for (int c = 0; c < 3; ++c)
            inPatient[b][3] += moved->rotation[b][c] * (fixed.origin[c] - moved->centre[c]);
    }
    Affine back{};
    for (int b = 0; b < 3; ++b)
        for (int a = 0; a < 4; ++a) {
            for (int c = 0; c < 3; ++c)
                back[b][a] += toFixed[b][c] * (inPatient[c][a] - (a == 3 ? fixed.origin[c] : 0));
        }
    Affine out{};
    for (int b = 0; b < 3; ++b)
        for (int a = 0; a < 4; ++a) {
            for (int c = 0; c < 3; ++c)
                out[b][a] += map[b][c] * back[c][a];
            if (a == 3)
                out[b][a] += map[b][3];
        }
    return out;
}

std::shared_ptr<const Volume> resample(const Volume &moving, const Volume &fixed, int time, qsizetype *covered,
                                       const Rigid *moved) {
    auto out = std::make_shared<Volume>();
    out->nx = fixed.nx;
    out->ny = fixed.ny;
    out->nz = fixed.nz;
    out->sx = fixed.sx;
    out->sy = fixed.sy;
    out->sz = fixed.sz;
    std::copy_n(fixed.sized, 3, out->sized);
    out->nt = 1;
    // How it shows is the moving scan's own; where it lies is the fixed one's.
    out->inverted = moving.inverted;
    out->windows = moving.windows;
    out->oriented = fixed.oriented;
    out->located = fixed.located;
    std::copy_n(fixed.origin, 3, out->origin);
    std::copy_n(&fixed.axes[0][0], 9, &out->axes[0][0]);
    out->description = moving.description;
    out->modality = moving.modality;
    out->details = moving.details;
    if (covered)
        *covered = 0;

    const int movingSize[3] = {moving.nx, moving.ny, moving.nz};
    const Affine map = placement(moving, fixed, moved);
    double start[3];
    double step[3][3];
    for (int b = 0; b < 3; ++b) {
        start[b] = map[b][3];
        for (int a = 0; a < 3; ++a)
            step[a][b] = map[b][a];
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
    // Where the moving scan doesn't reach there is no value at all, rather
    // than a made-up one such as its lowest, which would darken a gray
    // overlay there and read as a real voxel.
    const float outside = std::numeric_limits<float>::quiet_NaN();
    float *to = out->voxels.data();

    // Each slice of the new grid is filled on its own, side by side, and
    // counts the voxels it covers.
    QList<int> slices(out->nz);
    std::iota(slices.begin(), slices.end(), 0);
    QVector<qsizetype> inside(out->nz, 0);
    QtConcurrent::blockingMap(slices, [&](int z) {
        float *line = to + qsizetype(z) * out->ny * out->nx;
        for (int y = 0; y < out->ny; ++y) {
            for (int x = 0; x < out->nx; ++x, ++line) {
                double at[3];
                bool within = true;
                for (int b = 0; b < 3; ++b) {
                    at[b] = start[b] + x * step[0][b] + y * step[1][b] + z * step[2][b];
                    // A point a rounding error off a voxel is on it, so that
                    // it takes that voxel as it is.
                    const double nearest = std::round(at[b]);
                    if (std::abs(at[b] - nearest) < 1e-6)
                        at[b] = nearest;
                    // A voxel fills half a voxel either side of its centre,
                    // so a point that close to the edge is still inside, and
                    // takes the edge's value.
                    within = within && at[b] >= -0.5 && at[b] <= movingSize[b] - 0.5;
                }
                if (!within) {
                    *line = outside;
                    continue;
                }
                ++inside[z];
                const Along ax = along(at[0], moving.nx), ay = along(at[1], moving.ny), az = along(at[2], moving.nz);
                auto across = [&](int yi, int zi) {
                    const float *p = from + zi * plane + yi * row;
                    return mix(p[ax.from], p[ax.to], ax.weight);
                };
                auto down = [&](int zi) { return mix(across(ay.from, zi), across(ay.to, zi), ay.weight); };
                *line = mix(down(az.from), down(az.to), az.weight);
            }
        }
    });
    if (covered)
        *covered = std::accumulate(inside.begin(), inside.end(), qsizetype(0));
    measureRange(*out);
    return out;
}

}
