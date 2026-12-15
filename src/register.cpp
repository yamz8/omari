// Fits a second scan onto the first by moving it as one rigid piece, for a
// patient who moved between the two. How alike the two pictures are is
// judged by normalized mutual information: how well the value of one says
// the value of the other, whatever the mapping between them, so a T2 fits a
// T1 though dark and bright are swapped. Everything works in the first
// scan's patient space and through scan::placement, so oblique grids, voxels
// that aren't square, and scans that don't say where they lie are followed
// as resample follows them.

#include "register.h"

#include <QElapsedTimer>
#include <QtConcurrent>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <vector>

namespace {

// How finely each scan's values are told apart. Few enough that each bin
// of the joint histogram is well filled by the samples a level takes.
constexpr int bins = 32;
// How far the search looks from where the files place the second. Between
// two sessions a head is rarely more than a few centimeters and a few tens
// of degrees off; a best fit at these edges is a sign it found nothing real.
constexpr double maxShift = 50;
constexpr double maxTurn = 30 * M_PI / 180;
// The samples taken at a level, at most: enough to judge the fit to well
// under a voxel, few enough to try hundreds of placements in a second or two.
constexpr qsizetype maxSamples = 200000;
// Below this the joint histogram is too thin to say anything.
constexpr qsizetype minSamples = 1000;
// The pictures must share at least this much more than two unrelated
// pictures do (whose measure is 1, and a little above from chance) to be
// called a fit. Matching heads give 1.1 or more, any contrast; noise against
// a head gives under 1.005.
constexpr double minShared = 0.02;
// At least this part of the first must lie inside the second, as fitted.
constexpr double minOverlap = 0.1;

// A smaller, smoother copy of one volume. Voxel X of it covers the
// original's voxels factor * X to factor * X + factor - 1 along each axis,
// so its centre lies at factor * X + (factor - 1) / 2 of the original's.
struct Level {
    int nx = 0, ny = 0, nz = 0;
    int factor[3] = {1, 1, 1};
    std::vector<float> voxels;
    float at(int x, int y, int z) const { return voxels[(size_t(z) * ny + y) * nx + x]; }
};

// The original's voxels averaged in blocks of `factor`, leaving out those
// with no value (a block mostly without stays without), then smoothed by
// one binomial step along each axis, so that what lies between samples
// changes gradually as the search moves.
Level shrink(const Volume &v, const int factor[3]) {
    Level level;
    std::copy_n(factor, 3, level.factor);
    level.nx = std::max(1, v.nx / factor[0]);
    level.ny = std::max(1, v.ny / factor[1]);
    level.nz = std::max(1, v.nz / factor[2]);
    level.voxels.assign(size_t(level.nx) * level.ny * level.nz, 0);
    const float nothing = std::numeric_limits<float>::quiet_NaN();
    QList<int> slices(level.nz);
    std::iota(slices.begin(), slices.end(), 0);
    QtConcurrent::blockingMap(slices, [&](int Z) {
        for (int Y = 0; Y < level.ny; ++Y)
            for (int X = 0; X < level.nx; ++X) {
                double sum = 0;
                int count = 0, all = 0;
                for (int z = Z * factor[2]; z < std::min(v.nz, (Z + 1) * factor[2]); ++z)
                    for (int y = Y * factor[1]; y < std::min(v.ny, (Y + 1) * factor[1]); ++y)
                        for (int x = X * factor[0]; x < std::min(v.nx, (X + 1) * factor[0]); ++x) {
                            const float value = v.at(x, y, z);
                            ++all;
                            if (std::isfinite(value)) {
                                sum += value;
                                ++count;
                            }
                        }
                level.voxels[(size_t(Z) * level.ny + Y) * level.nx + X] =
                    count * 2 >= all && count > 0 ? float(sum / count) : nothing;
            }
    });
    // 1 2 1 along each axis in turn, twice; a voxel without a value stays
    // without, and its neighbours are smoothed by the others alone.
    const int size[3] = {level.nx, level.ny, level.nz};
    const qsizetype stride[3] = {1, level.nx, qsizetype(level.nx) * level.ny};
    std::vector<float> from;
    for (int pass = 0; pass < 2 * 3; ++pass) {
        const int axis = pass % 3;
        if (size[axis] < 3)
            continue;
        from = level.voxels;
        const qsizetype step = stride[axis];
        const int n = size[axis];
        QtConcurrent::blockingMap(slices, [&](int z) {
            for (int y = 0; y < level.ny; ++y) {
                const qsizetype row = (qsizetype(z) * level.ny + y) * level.nx;
                const int along0 = axis == 1 ? y : axis == 2 ? z : 0;
                for (int x = 0; x < level.nx; ++x) {
                    const qsizetype i = row + x;
                    const float centre = from[i];
                    if (!std::isfinite(centre))
                        continue;
                    const int along = axis == 0 ? x : along0;
                    float sum = 2 * centre, weight = 2;
                    if (along > 0 && std::isfinite(from[i - step]))
                        sum += from[i - step], weight += 1;
                    if (along < n - 1 && std::isfinite(from[i + step]))
                        sum += from[i + step], weight += 1;
                    level.voxels[i] = sum / weight;
                }
            }
        });
    }
    return level;
}

// The two voxels around a point along one axis, and how far it is from the
// first; false when it lies outside the grid.
inline bool around(float at, int size, int *from, float *weight, float margin) {
    if (!(at >= margin - 0.5f && at <= size - 0.5f - margin))
        return false;
    const float clamped = std::clamp(at, 0.0f, float(size - 1));
    *from = std::min(int(clamped), std::max(0, size - 2));
    *weight = clamped - *from;
    return true;
}

// Between the voxels of a level, or nothing outside it or next to a voxel
// without a value.
inline bool sample(const Level &l, float x, float y, float z, float *value, float margin = 0) {
    int ix, iy, iz;
    float wx, wy, wz;
    if (!around(x, l.nx, &ix, &wx, l.nx > 8 ? margin : 0) || !around(y, l.ny, &iy, &wy, l.ny > 8 ? margin : 0)
        || !around(z, l.nz, &iz, &wz, l.nz > 8 ? margin : 0))
        return false;
    // The eight voxels around, from the first, along x, y and z; a grid one
    // voxel thick along an axis repeats it.
    const qsizetype row = l.nx, plane = qsizetype(l.nx) * l.ny;
    const float *c = l.voxels.data() + (iz * plane + iy * row + ix);
    const qsizetype ox = l.nx > 1 ? 1 : 0, oy = l.ny > 1 ? row : 0, oz = l.nz > 1 ? plane : 0;
    const float a = c[0] + (c[ox] - c[0]) * wx, b = c[oy] + (c[oy + ox] - c[oy]) * wx;
    const float d = c[oz] + (c[oz + ox] - c[oz]) * wx, e = c[oz + oy] + (c[oz + oy + ox] - c[oz + oy]) * wx;
    const float near = a + (b - a) * wy, far = d + (e - d) * wy;
    const float v = near + (far - near) * wz;
    if (!std::isfinite(v))
        return false;
    *value = v;
    return true;
}

// A number from 0 to 1 that looks random but is the same every run, from a
// voxel's place and what it is for.
double hashed(quint64 a, quint64 b, quint64 c, quint64 salt) {
    quint64 h = a * 0x9E3779B97F4A7C15ull ^ b * 0xC2B2AE3D27D4EB4Full ^ c * 0x165667B19E3779F9ull ^ salt * 0xD6E8FEB86659FD93ull;
    h ^= h >> 33;
    h *= 0xff51afd7ed558ccdull;
    h ^= h >> 33;
    h *= 0xc4ceb9fe1a85ec53ull;
    h ^= h >> 33;
    return double(h >> 11) / double(1ull << 53);
}

// One point of the first scan the fit is judged at, in a level's voxels, and
// the bin of the first's value there.
struct Point {
    float x, y, z;
    // Where it is looked up in the second is nudged by this much of the
    // second's voxels, independently of where it lies in the first: see
    // pointsOf.
    float dx, dy, dz;
    int bin;
};

// The range of a scan's values the bins span: what shows most of the scan
// well, or all of it when that is empty.
struct Range {
    double low = 0, scale = 0;
    int bin(double value) const { return std::clamp(int((value - low) * scale), 0, bins - 1); }
};

Range rangeOf(const Volume &v) {
    double low = v.low, high = v.high;
    if (!(high > low))
        low = v.min, high = v.max;
    Range r;
    r.low = low;
    r.scale = high > low ? bins / (high - low) : 0;
    return r;
}

// The first's points at a level: at most maxSamples, picked and nudged
// within their voxels the same way every run. Each is also looked up in the
// second a random fraction of a voxel off, its own for each point. Without
// that, a point would fall at the same place between voxels in both grids
// whenever the two grids line up voxel for voxel, so both would be
// interpolated alike and agree better than anywhere between: the fit would
// snap to whole voxels, up to a millimeter off. With it, how far between
// voxels a point falls in one says nothing of the other for any placement,
// and the nudges, as often one way as the other, move the best fit nowhere.
std::vector<Point> pointsOf(const Level &fixed, const Range &range, int salt) {
    const qsizetype count = qsizetype(fixed.voxels.size());
    const double keep = std::min(1.0, double(maxSamples) / std::max<qsizetype>(1, count));
    // Each slice's points on their own, side by side, then in order.
    std::vector<std::vector<Point>> slices(fixed.nz);
    QList<int> zs(fixed.nz);
    std::iota(zs.begin(), zs.end(), 0);
    QtConcurrent::blockingMap(zs, [&](int z) {
        std::vector<Point> &points = slices[z];
        for (int y = 0; y < fixed.ny; ++y)
            for (int x = 0; x < fixed.nx; ++x) {
                if (keep < 1 && hashed(x, y, z, salt) >= keep)
                    continue;
                const double px = x + hashed(x, y, z, salt + 1) - 0.5;
                const double py = y + hashed(x, y, z, salt + 2) - 0.5;
                const double pz = z + hashed(x, y, z, salt + 3) - 0.5;
                float value;
                if (!sample(fixed, std::clamp(px, 0.0, fixed.nx - 1.0), std::clamp(py, 0.0, fixed.ny - 1.0),
                            std::clamp(pz, 0.0, fixed.nz - 1.0), &value))
                    continue;
                points.push_back({float(px), float(py), float(pz), float(hashed(x, y, z, salt + 4) - 0.5),
                                  float(hashed(x, y, z, salt + 5) - 0.5), float(hashed(x, y, z, salt + 6) - 0.5),
                                  range.bin(value)});
            }
    });
    std::vector<Point> points;
    for (const auto &slice : slices)
        points.insert(points.end(), slice.begin(), slice.end());
    return points;
}

struct Score {
    double nmi = 1;
    // The part of the points that fall inside the second.
    double overlap = 0;
    qsizetype inside = 0;
};

// The rotation of the six numbers the search moves: turns about x, then y,
// then z.
void rotation(const double turn[3], double out[3][3]) {
    const double ca = std::cos(turn[0]), sa = std::sin(turn[0]);
    const double cb = std::cos(turn[1]), sb = std::sin(turn[1]);
    const double cc = std::cos(turn[2]), sc = std::sin(turn[2]);
    const double rx[3][3] = {{1, 0, 0}, {0, ca, -sa}, {0, sa, ca}};
    const double ry[3][3] = {{cb, 0, sb}, {0, 1, 0}, {-sb, 0, cb}};
    const double rz[3][3] = {{cc, -sc, 0}, {sc, cc, 0}, {0, 0, 1}};
    double yx[3][3];
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) {
            yx[r][c] = 0;
            for (int k = 0; k < 3; ++k)
                yx[r][c] += ry[r][k] * rx[k][c];
        }
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) {
            out[r][c] = 0;
            for (int k = 0; k < 3; ++k)
                out[r][c] += rz[r][k] * yx[k][c];
        }
}

class Problem {
public:
    Problem(const Volume &moving, const Volume &fixed, const std::atomic_bool *cancel)
        : m_moving(moving), m_fixed(fixed), m_cancel(cancel), m_movingRange(rangeOf(moving)) {
        m_centre = scan::toPatient(fixed, (fixed.nx - 1) / 2.0, (fixed.ny - 1) / 2.0, (fixed.nz - 1) / 2.0);
        // A turn is searched as the distance it moves a point this far from
        // the centre, so that a step means about as much for a turn as for
        // a shift: well inside a head.
        const double half = (fixed.nx * fixed.sx + fixed.ny * fixed.sy + fixed.nz * fixed.sz) / 6;
        m_radius = std::clamp(half * 0.6, 20.0, 100.0);
        // A fixed number of chunks, whatever the machine, so that the sums
        // and so the answer are the same on every one.
        m_chunks = 16;
    }

    bool stopped() const { return m_stopped; }
    int evaluations() const { return m_evaluations; }
    double radius() const { return m_radius; }

    // Works at a level of these factors from here on.
    void use(const int fixedFactor[3], const int movingFactor[3], int salt) {
        m_fixedLevel = shrink(m_fixed, fixedFactor);
        m_movingLevel = shrink(m_moving, movingFactor);
        m_points = pointsOf(m_fixedLevel, rangeOf(m_fixed), salt);
        m_floor = 0;
    }
    // From here on, placements that leave less than this part of the points
    // inside the second are out of the question, so that the search can't
    // win by sliding the second off the first to where little of either is
    // left to disagree.
    void setFloor(double overlap) { m_floor = overlap; }

    Rigid rigid(const double x[6]) const {
        Rigid moved;
        const double turn[3] = {x[3] / m_radius, x[4] / m_radius, x[5] / m_radius};
        rotation(turn, moved.rotation);
        for (int b = 0; b < 3; ++b) {
            moved.centre[b] = m_centre[b];
            moved.shift[b] = x[b];
        }
        return moved;
    }

    bool within(const double x[6]) const {
        for (int i = 0; i < 3; ++i)
            if (std::abs(x[i]) > maxShift || std::abs(x[i + 3] / m_radius) > maxTurn)
                return false;
        return true;
    }

    Score score(const double x[6]) {
        ++m_evaluations;
        if (m_cancel && m_cancel->load()) {
            m_stopped = true;
            return {};
        }
        // From the first's level voxels to the second's: the full grids'
        // placement, with each level's voxels counted in the full ones.
        const Rigid moved = rigid(x);
        const scan::Affine full = scan::placement(m_moving, m_fixed, &moved);
        double map[3][4];
        for (int b = 0; b < 3; ++b) {
            const double m = m_movingLevel.factor[b];
            map[b][3] = full[b][3] - (m - 1) / 2;
            for (int a = 0; a < 3; ++a) {
                const double f = m_fixedLevel.factor[a];
                map[b][a] = full[b][a] * f / m;
                map[b][3] += full[b][a] * (f - 1) / 2;
            }
            map[b][3] /= m;
        }
        // In single precision from here, which is a thousandth of a voxel
        // across any grid a scan has, and twice as quick.
        float fm[3][4];
        for (int b = 0; b < 3; ++b)
            for (int a = 0; a < 4; ++a)
                fm[b][a] = float(map[b][a]);
        const float low = float(m_movingRange.low), scale = float(m_movingRange.scale);
        // Each chunk of points fills its own histogram; adding them in order
        // gives the same sum however the threads ran.
        const qsizetype total = qsizetype(m_points.size());
        std::vector<std::vector<double>> joints(m_chunks, std::vector<double>(bins * bins, 0));
        std::vector<qsizetype> inside(m_chunks, 0);
        QList<int> chunks(m_chunks);
        std::iota(chunks.begin(), chunks.end(), 0);
        QtConcurrent::blockingMap(chunks, [&](int chunk) {
            std::vector<double> &joint = joints[chunk];
            const qsizetype from = total * chunk / m_chunks, to = total * (chunk + 1) / m_chunks;
            for (qsizetype i = from; i < to; ++i) {
                const Point &p = m_points[i];
                const float mx = fm[0][0] * p.x + fm[0][1] * p.y + fm[0][2] * p.z + fm[0][3] + p.dx;
                const float my = fm[1][0] * p.x + fm[1][1] * p.y + fm[1][2] * p.z + fm[1][3] + p.dy;
                const float mz = fm[2][0] * p.x + fm[2][1] * p.y + fm[2][2] * p.z + fm[2][3] + p.dz;
                float value;
                if (!sample(m_movingLevel, mx, my, mz, &value, m_margin))
                    continue;
                ++inside[chunk];
                // Shared between the two nearest bins, so that the measure
                // changes smoothly as a value crosses from one to the next.
                const float t = std::clamp((value - low) * scale - 0.5f, 0.0f, bins - 1.0f);
                const int under = std::min(int(t), bins - 2);
                const float w = t - under;
                joint[p.bin * bins + under] += 1 - w;
                joint[p.bin * bins + under + 1] += w;
            }
        });
        Score s;
        std::vector<double> joint(bins * bins, 0);
        for (int c = 0; c < m_chunks; ++c) {
            s.inside += inside[c];
            for (int i = 0; i < bins * bins; ++i)
                joint[i] += joints[c][i];
        }
        s.overlap = total > 0 ? double(s.inside) / total : 0;
        if (s.inside < minSamples)
            return s;
        double rows[bins] = {}, columns[bins] = {};
        for (int f = 0; f < bins; ++f)
            for (int m = 0; m < bins; ++m) {
                rows[f] += joint[f * bins + m];
                columns[m] += joint[f * bins + m];
            }
        auto entropy = [&](const double *p, int n) {
            double h = 0;
            for (int i = 0; i < n; ++i)
                if (p[i] > 0) {
                    const double q = p[i] / s.inside;
                    h -= q * std::log(q);
                }
            return h;
        };
        const double together = entropy(joint.data(), bins * bins);
        s.nmi = together > 0 ? (entropy(rows, bins) + entropy(columns, bins)) / together : 1;
        return s;
    }

    // What the search minimizes: the measure turned over, or nothing at all
    // where the placement is out of the question.
    double cost(const double x[6]) {
        if (!within(x))
            return INFINITY;
        const Score s = score(x);
        if (m_stopped || s.inside < minSamples || s.overlap < m_floor)
            return INFINITY;
        return -s.nmi;
    }

    // A pattern search: each of the six numbers in turn is tried a step
    // either way and kept where it does better, a sweep that moved is
    // tried again as a whole, and the step halves when nothing does better,
    // down to `smallest`. It looks at the same placements in the same order
    // every time, so it always gives the same answer.
    void search(double x[6], double step, double smallest) {
        double best = cost(x);
        while (step >= smallest && !m_stopped) {
            double before[6];
            std::copy_n(x, 6, before);
            bool moved = false;
            for (int i = 0; i < 6 && !m_stopped; ++i)
                for (const double sign : {1.0, -1.0}) {
                    double y[6];
                    std::copy_n(x, 6, y);
                    y[i] += sign * step;
                    const double c = cost(y);
                    if (c < best) {
                        best = c;
                        std::copy_n(y, 6, x);
                        moved = true;
                        break;
                    }
                }
            if (!moved) {
                step /= 2;
                continue;
            }
            double further[6];
            for (int i = 0; i < 6; ++i)
                further[i] = x[i] + (x[i] - before[i]);
            const double c = cost(further);
            if (c < best) {
                best = c;
                std::copy_n(further, 6, x);
            }
        }
    }

private:
    const Volume &m_moving;
    const Volume &m_fixed;
    const std::atomic_bool *m_cancel;
    Range m_movingRange;
    std::array<double, 3> m_centre;
    double m_radius = 60;
    int m_chunks = 1;
    Level m_fixedLevel, m_movingLevel;
    std::vector<Point> m_points;
    double m_floor = 0;
    // The second's outermost voxel is left out: smoothing reaches it from
    // one side only, so it is unlike the same place in the first, and a
    // slab that ends inside the head would be pulled to tilt by it.
    float m_margin = 1;
    bool m_stopped = false;
    int m_evaluations = 0;
};

// How many of a scan's voxels make up one of a level's along each axis, for
// voxels about `size` millimeters across, though never fewer than four of
// them across the scan.
void factorsFor(const Volume &v, double size, int out[3]) {
    const int n[3] = {v.nx, v.ny, v.nz};
    const double s[3] = {v.sx, v.sy, v.sz};
    for (int a = 0; a < 3; ++a)
        out[a] = std::clamp(int(std::lround(size / s[a])), 1, std::max(1, n[a] / 4));
}

// Whether the first volume of a scan holds more than one value.
bool varies(const Volume &v) {
    const qsizetype count = qsizetype(v.nx) * v.ny * v.nz;
    float first = NAN;
    for (qsizetype i = 0; i < count && i < v.voxels.size(); ++i) {
        const float value = v.voxels[i];
        if (!std::isfinite(value))
            continue;
        if (std::isnan(first))
            first = value;
        else if (value != first)
            return true;
    }
    return false;
}

}

namespace scan {

Fit fitRigid(const Volume &moving, const Volume &fixed, const std::atomic_bool *cancel) {
    QElapsedTimer clock;
    clock.start();
    Fit fit;
    auto done = [&](const QString &failure, int evaluations) {
        fit.failure = failure;
        fit.evaluations = evaluations;
        fit.seconds = clock.nsecsElapsed() / 1e9;
        if (!failure.isEmpty()) {
            fit.moved = Rigid();
            std::fill_n(fit.shift, 3, 0.0);
            std::fill_n(fit.degrees, 3, 0.0);
            fit.distance = fit.angle = 0;
        }
        return fit;
    };
    if (moving.nx < 2 || moving.ny < 2 || moving.nz < 1 || fixed.nx < 2 || fixed.ny < 2 || fixed.nz < 1
        || !varies(moving) || !varies(fixed))
        return done("flat", 0);

    Problem problem(moving, fixed, cancel);
    // Coarse to fine: at 8 mm the pictures are smooth enough for the search
    // to find its way from well off, and at 2 mm (or the scan's own voxels,
    // when coarser) it settles to a fraction of a millimeter.
    const double sizes[] = {8, 4, 2};
    double x[6] = {0, 0, 0, 0, 0, 0};
    const double none[6] = {0, 0, 0, 0, 0, 0};
    int lastFixed[3] = {0, 0, 0}, lastMoving[3] = {0, 0, 0};
    int levels = 0;
    for (const double size : sizes) {
        int fixedFactor[3], movingFactor[3];
        factorsFor(fixed, size, fixedFactor);
        factorsFor(moving, size, movingFactor);
        // A level no finer than the last is skipped.
        if (levels > 0 && std::equal(fixedFactor, fixedFactor + 3, lastFixed)
            && std::equal(movingFactor, movingFactor + 3, lastMoving))
            continue;
        std::copy_n(fixedFactor, 3, lastFixed);
        std::copy_n(movingFactor, 3, lastMoving);
        problem.use(fixedFactor, movingFactor, levels * 7 + 1);
        const Score start = problem.score(x);
        if (problem.stopped())
            return done("cancelled", problem.evaluations());
        if (levels == 0 && (start.inside < minSamples || start.overlap < minOverlap))
            return done("overlap", problem.evaluations());
        problem.setFloor(start.overlap / 2);
        // The first level searches from a whole level's voxel away; the
        // finer ones refine from half of theirs, down to a twentieth.
        problem.search(x, levels == 0 ? size : size / 2, levels == 0 ? size / 8 : size / 20);
        if (problem.stopped())
            return done("cancelled", problem.evaluations());
        ++levels;
    }

    // Judged at the finest level, the same way where the files place them
    // and as fitted.
    problem.setFloor(0);
    const Score before = problem.score(none);
    const Score after = problem.score(x);
    if (problem.stopped())
        return done("cancelled", problem.evaluations());
    fit.before = before.nmi;
    fit.after = after.nmi;
    fit.overlap = after.overlap;
    fit.moved = problem.rigid(x);
    for (int a = 0; a < 3; ++a) {
        fit.shift[a] = x[a];
        fit.degrees[a] = x[a + 3] / problem.radius() * 180 / M_PI;
    }
    fit.distance = std::sqrt(x[0] * x[0] + x[1] * x[1] + x[2] * x[2]);
    const double trace = fit.moved.rotation[0][0] + fit.moved.rotation[1][1] + fit.moved.rotation[2][2];
    fit.angle = std::acos(std::clamp((trace - 1) / 2, -1.0, 1.0)) * 180 / M_PI;

    bool atEdge = false;
    for (int a = 0; a < 3; ++a)
        atEdge = atEdge || std::abs(x[a]) > maxShift - 0.5 || std::abs(x[a + 3] / problem.radius()) > maxTurn - 0.01;
    if (atEdge)
        return done("bounds", problem.evaluations());
    if (after.inside < minSamples || after.overlap < minOverlap)
        return done("overlap", problem.evaluations());
    if (after.nmi - 1 < minShared)
        return done("unrelated", problem.evaluations());
    if (!(after.nmi > before.nmi + 1e-4))
        return done("no-gain", problem.evaluations());
    return done(QString(), problem.evaluations());
}

}
