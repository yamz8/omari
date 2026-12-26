#include "render3d.h"

#include <QtConcurrent>

#include <algorithm>
#include <cmath>

namespace scan {

namespace {

// Runs work(0) to work(count - 1) across the global thread pool, and waits.
template <typename Work> void each(int count, Work work) {
    QVector<int> indices(count);
    for (int i = 0; i < count; ++i)
        indices[i] = i;
    QtConcurrent::blockingMap(indices, [&](int i) { work(i); });
}

struct Vec {
    float x = 0, y = 0, z = 0;
    float operator[](int axis) const { return axis == 0 ? x : axis == 1 ? y : z; }
};
inline Vec operator+(Vec a, Vec b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec operator-(Vec a, Vec b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec operator*(Vec a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec cross(Vec a, Vec b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline Vec unit(Vec a) {
    const float length = std::sqrt(dot(a, a));
    return length > 0 ? a * (1 / length) : Vec{0, 0, 1};
}
inline Vec mix(Vec a, Vec b, float t) { return a + (b - a) * t; }

// The eye's own axes in the patient: to its right, up, and from the scan
// towards it. The patient's left is x, the back y and the head z, so an eye
// in front of the patient has the patient's left on its right.
struct Frame {
    Vec right, up, toEye;
};
Frame frame(double azimuth, double elevation) {
    const double a = azimuth * M_PI / 180, e = elevation * M_PI / 180;
    Frame f;
    f.toEye = {float(std::cos(e) * std::sin(a)), float(-std::cos(e) * std::cos(a)), float(std::sin(e))};
    f.right = {float(std::cos(a)), float(std::sin(a)), 0};
    f.up = cross(f.toEye, f.right);
    return f;
}

// The distance from each cell to the nearest that holds 0, counted in cells
// with a diagonal step as one, up to 255. Two sweeps over the grid.
void spread(QVector<quint8> &cells, int nx, int ny, int nz) {
    auto sweep = [&](bool forward) {
        for (int k = 0; k < nz; ++k) {
            const int z = forward ? k : nz - 1 - k;
            for (int j = 0; j < ny; ++j) {
                const int y = forward ? j : ny - 1 - j;
                for (int i = 0; i < nx; ++i) {
                    const int x = forward ? i : nx - 1 - i;
                    quint8 &here = cells[(qsizetype(z) * ny + y) * nx + x];
                    if (here == 0)
                        continue;
                    int nearest = here;
                    // The neighbours already swept: the slice before, the
                    // row before, and the cell before.
                    for (int dz = -1; dz <= 0; ++dz)
                        for (int dy = -1; dy <= (dz < 0 ? 1 : 0); ++dy)
                            for (int dx = -1; dx <= (dz < 0 || dy < 0 ? 1 : -1); ++dx) {
                                const int ox = forward ? x + dx : x - dx, oy = forward ? y + dy : y - dy,
                                          oz = forward ? z + dz : z - dz;
                                if (ox < 0 || oy < 0 || oz < 0 || ox >= nx || oy >= ny || oz >= nz)
                                    continue;
                                nearest = std::min(nearest, cells[(qsizetype(oz) * ny + oy) * nx + ox] + 1);
                            }
                    here = quint8(std::min(nearest, 255));
                }
            }
        }
    };
    sweep(true);
    sweep(false);
}

// Smooths a grid of floats along one axis with the weights 1 4 6 4 1, in
// place. Along x a row at a time; along y and z whole rows are mixed, each
// from the two before it and the two after, which the processor does many
// values at a time. The work is shared out over the threads.
void smooth(QVector<float> &values, const int n[3], int axis) {
    const int length = n[axis];
    if (length < 3)
        return;
    const qsizetype slice = qsizetype(n[0]) * n[1];
    float *all = values.data();
    if (axis == 0) {
        each(n[2], [&](int z) {
            QVector<float> line(length);
            for (int y = 0; y < n[1]; ++y) {
                float *row = all + z * slice + qsizetype(y) * n[0];
                std::copy_n(row, length, line.data());
                for (int k = 0; k < length; ++k) {
                    const float m2 = line[std::max(k - 2, 0)], m1 = line[std::max(k - 1, 0)];
                    const float p1 = line[std::min(k + 1, length - 1)], p2 = line[std::min(k + 2, length - 1)];
                    row[k] = (m2 + p2 + 4 * (m1 + p1) + 6 * line[k]) * (1.0f / 16);
                }
            }
        });
        return;
    }
    // The rows along the axis are `step` apart, and there is a stack of
    // them for each of the other axis' places.
    const int across = n[0], other = axis == 1 ? n[2] : n[1];
    const qsizetype step = axis == 1 ? n[0] : slice, apart = axis == 1 ? slice : n[0];
    each(other, [&](int j) {
        // The two rows before the one being mixed, as they were.
        QVector<float> kept(3 * across);
        float *before2 = kept.data(), *before1 = before2 + across, *here = before1 + across;
        float *first = all + j * apart;
        std::copy_n(first, across, before2);
        std::copy_n(first, across, before1);
        for (int k = 0; k < length; ++k) {
            float *row = first + k * step;
            const float *after1 = first + std::min(k + 1, length - 1) * step, *after2 = first + std::min(k + 2, length - 1) * step;
            std::copy_n(row, across, here);
            for (int x = 0; x < across; ++x)
                row[x] = (before2[x] + after2[x] + 4 * (before1[x] + after1[x]) + 6 * here[x]) * (1.0f / 16);
            // The rows move up one: the oldest is written over next.
            float *oldest = before2;
            before2 = before1;
            before1 = here;
            here = oldest;
        }
    });
}

// Sets every cell within `reach` cells of a set one, a diagonal step
// counting as one: along each axis in turn, a line at a time.
void swell(QVector<quint8> &cells, const int n[3], int reach) {
    const qsizetype stride[3] = {1, n[0], qsizetype(n[0]) * n[1]};
    // Asked for once, here: a list that shares its cells with another takes
    // its own copy when asked, which the threads must not each do.
    quint8 *all = cells.data();
    for (int axis = 0; axis < 3; ++axis) {
        const int a = (axis + 1) % 3, b = (axis + 2) % 3, length = n[axis];
        each(n[b], [&](int j) {
            QVector<quint8> line(length);
            for (int i = 0; i < n[a]; ++i) {
                quint8 *first = all + j * stride[b] + i * stride[a];
                for (int k = 0; k < length; ++k)
                    line[k] = first[k * stride[axis]];
                // How far back, and then how far ahead, the nearest set one is.
                int since = reach + 1;
                for (int k = 0; k < length; ++k) {
                    since = line[k] ? 0 : since + 1;
                    if (since <= reach)
                        first[k * stride[axis]] = 1;
                }
                since = reach + 1;
                for (int k = length - 1; k >= 0; --k) {
                    since = line[k] ? 0 : since + 1;
                    if (since <= reach)
                        first[k * stride[axis]] = 1;
                }
            }
        });
    }
}

// A grid of bytes read between its cells, each coordinate held inside it.
inline float between(const quint8 *cells, const int n[3], float x, float y, float z) {
    x = std::clamp(x, 0.0f, float(n[0] - 1));
    y = std::clamp(y, 0.0f, float(n[1] - 1));
    z = std::clamp(z, 0.0f, float(n[2] - 1));
    const int ix = std::min(int(x), std::max(n[0] - 2, 0)), iy = std::min(int(y), std::max(n[1] - 2, 0)),
              iz = std::min(int(z), std::max(n[2] - 2, 0));
    const float fx = x - ix, fy = y - iy, fz = z - iz;
    const qsizetype dx = n[0] > 1 ? 1 : 0, dy = n[1] > 1 ? n[0] : 0, dz = n[2] > 1 ? qsizetype(n[0]) * n[1] : 0;
    const quint8 *p = cells + (qsizetype(iz) * n[1] + iy) * n[0] + ix;
    const float a = p[0] + (p[dx] - p[0]) * fx, b = p[dy] + (p[dy + dx] - p[dy]) * fx;
    const float c = p[dz] + (p[dz + dx] - p[dz]) * fx, e = p[dz + dy] + (p[dz + dy + dx] - p[dz + dy]) * fx;
    const float front = a + (b - a) * fy, back = c + (e - c) * fy;
    return front + (back - front) * fz;
}

// The part of a ray inside a box, as the distances along it; false when it
// misses.
inline bool clip(const float o[3], const float d[3], const float lo[3], const float hi[3], float *from, float *to) {
    float t0 = *from, t1 = *to;
    for (int a = 0; a < 3; ++a) {
        if (std::abs(d[a]) < 1e-9f) {
            if (o[a] < lo[a] || o[a] > hi[a])
                return false;
            continue;
        }
        float near = (lo[a] - o[a]) / d[a], far = (hi[a] - o[a]) / d[a];
        if (near > far)
            std::swap(near, far);
        t0 = std::max(t0, near);
        t1 = std::min(t1, far);
    }
    *from = t0;
    *to = t1;
    return t0 <= t1;
}

// The surface is where the smoothed values cross this, of 0 to 255.
const float edge = 128;
// The marked surface is where its field crosses this: below half, so that
// what is thin keeps its size. A marked voxel that smoothing has worn below
// it is put back at markKept, which between it and an empty voxel beside it
// crosses the surface half a voxel from its middle: where the voxel ends.
const quint8 markEdge = 96;
const quint8 markKept = 192;

}

// The marked voxels as a field that is smooth across their edge, so that
// they are drawn as a rounded surface and not as cubes, over the box that
// holds them and a little around.
class Marked {
public:
    struct Part {
        // The voxels as they were given.
        MarkBox box;
        // The field's box, which is the voxels' and room around: its first
        // voxel, which may lie off the scan, and its size in voxels.
        int first[3] = {0, 0, 0};
        int n[3] = {0, 0, 0};
        QVector<quint8> field;

        bool holds(int x, int y, int z) const {
            x -= box.from[0];
            y -= box.from[1];
            z -= box.from[2];
            return x >= 0 && y >= 0 && z >= 0 && x < box.size[0] && y < box.size[1] && z < box.size[2]
                   && box.mask[(qsizetype(z) * box.size[1] + y) * box.size[0] + x];
        }
    };
    std::vector<Part> parts;

    bool holds(int x, int y, int z) const {
        for (const Part &part : parts)
            if (part.holds(x, y, z))
                return true;
        return false;
    }
};

struct Solid::Data {
    std::shared_ptr<const Volume> volume;
    int time = 0;
    QString problem;
    // The scan's grid and the size of its voxels in millimeters, or 1 where
    // the file doesn't give it: a voxel is then drawn as a cube.
    int n[3] = {0, 0, 0};
    float s[3] = {1, 1, 1};
    // The surface's own grid: the scan's, or for a very large scan, a few
    // voxels to a cell along an axis. A point p of the patient, in
    // millimeters, is at p * scale + shift in it.
    int factor[3] = {1, 1, 1};
    int gn[3] = {0, 0, 0};
    float scale[3] = {1, 1, 1}, shift[3] = {0, 0, 0};
    // The smoothed values, with the edge of the patient at `edge`.
    QVector<quint8> density;
    // At half the surface's grid: 255 where a place the surface encloses is
    // dark (bone, fluid, a sinus), so that a cut shows it as part of the
    // slice and not as a hole to look through.
    int hn[3] = {0, 0, 0};
    QVector<quint8> enclosed;
    // At a quarter: how many cells away the nearest one with any surface in
    // it is, so that a ray crosses empty room in a few steps; and how much
    // of the room around is filled, which darkens the folds.
    int cn[3] = {0, 0, 0};
    QVector<quint8> away;
    QVector<quint8> filled;
    // The box around all that is drawn, in millimeters, and the smallest
    // ball around it, or nearly: its middle and how far the farthest is.
    float lo[3] = {0, 0, 0}, hi[3] = {0, 0, 0};
    float center[3] = {0, 0, 0};
    float radius = 0;

    void build(qint64 mostCells, const std::atomic_bool *cancel);
    // Where the eye is for a view, and how far apart at a distance of 1 the
    // rays of two pixels are. It looks at the middle of what is drawn, from
    // where the ball around all of it fits the pane with a little room to
    // spare, so that nothing leaves the pane and nothing changes size as
    // the scan turns; through a long lens, which keeps a face's proportions.
    Vec eyeFor(const View3D &view, float *perPixel) const {
        const float reach = radius * 1.04f;
        const float half = float(std::tan(12.0 * M_PI / 180));
        *perPixel = half / (std::min(std::max(1, view.size.width()), std::max(1, view.size.height())) / 2.0f) / float(std::max(0.05, view.zoom));
        return Vec{center[0], center[1], center[2]} + frame(view.azimuth, view.elevation).toEye * (reach / std::sin(std::atan(half)));
    }
    bool march(const float o[3], const float d[3], float from, float to, float *hit, bool *atStart) const;
    Vec normal(Vec g) const;
    Vec toGrid(Vec p) const { return {p.x * scale[0] + shift[0], p.y * scale[1] + shift[1], p.z * scale[2] + shift[2]}; }
    bool inside(Vec g) const {
        if (between(density.constData(), gn, g.x, g.y, g.z) >= edge)
            return true;
        return between(enclosed.constData(), hn, (g.x + 0.5f) / 2 - 0.5f, (g.y + 0.5f) / 2 - 0.5f, (g.z + 0.5f) / 2 - 0.5f) >= 128;
    }
};

Solid::Solid() : d(new Data) {}
Solid::~Solid() = default;
QString Solid::problem() const { return d->problem; }
const Volume &Solid::volume() const { return *d->volume; }

std::shared_ptr<const Solid> Solid::prepare(std::shared_ptr<const Volume> volume, int time, qint64 mostCells,
                                            const std::atomic_bool *cancel) {
    std::shared_ptr<Solid> solid(new Solid);
    Data &d = *solid->d;
    d.volume = volume;
    d.time = std::clamp(time, 0, std::max(0, volume->nt - 1));
    d.n[0] = volume->nx, d.n[1] = volume->ny, d.n[2] = volume->nz;
    d.s[0] = float(volume->sx), d.s[1] = float(volume->sy), d.s[2] = float(volume->sz);
    for (int a = 0; a < 3; ++a)
        if (!(d.s[a] > 0) || !volume->sized[a])
            d.s[a] = 1;
    if (std::min({d.n[0], d.n[1], d.n[2]}) < 8 || volume->voxels.size() < qsizetype(d.n[0]) * d.n[1] * d.n[2] * (d.time + 1))
        d.problem = "thin";
    else
        d.build(mostCells, cancel);
    return solid;
}

void Solid::Data::build(qint64 mostCells, const std::atomic_bool *cancel) {
    // Told to stop, it gives up between one step and the next, with
    // nothing to draw.
    const auto stopped = [&] {
        if (!cancel || !cancel->load())
            return false;
        problem = "stopped";
        return true;
    };
    const Volume &v = *volume;
    // A very large scan is drawn from a coarser grid, halved along its
    // finest axis until it is of a size a ray gets through in time. The cut
    // faces still show every voxel. Where an axis doesn't divide evenly,
    // its last cell holds the voxels that are left over, so that none of
    // the scan's far end is missing from the picture.
    for (int a = 0; a < 3; ++a)
        gn[a] = n[a];
    while (qint64(gn[0]) * gn[1] * gn[2] > std::max<qint64>(mostCells, 1)) {
        int finest = -1;
        for (int a = 0; a < 3; ++a)
            if (gn[a] >= 64 && (finest < 0 || s[a] * factor[a] < s[finest] * factor[finest]))
                finest = a;
        if (finest < 0)
            break;
        factor[finest] *= 2;
        gn[finest] = (n[finest] + factor[finest] - 1) / factor[finest];
    }
    for (int a = 0; a < 3; ++a) {
        scale[a] = 1 / (s[a] * factor[a]);
        shift[a] = 0.5f / factor[a] - 0.5f;
    }
    const qsizetype cells = qsizetype(gn[0]) * gn[1] * gn[2];
    const float *voxels = v.voxels.constData() + qsizetype(time) * n[0] * n[1] * n[2];
    // A picture that shows its lowest value white has its patient dark.
    const float sign = v.inverted ? -1 : 1;
    const float low = v.inverted ? -v.high : v.low, high = v.inverted ? -v.low : v.high;
    if (!(high > low)) {
        problem = "empty";
        return;
    }

    QVector<float> values(cells);
    each(gn[2], [&](int z) {
        float *to = values.data() + qsizetype(z) * gn[1] * gn[0];
        for (int y = 0; y < gn[1]; ++y)
            for (int x = 0; x < gn[0]; ++x) {
                float sum = 0;
                int count = 0;
                for (int k = 0; k < factor[2] && z * factor[2] + k < n[2]; ++k)
                    for (int j = 0; j < factor[1] && y * factor[1] + j < n[1]; ++j) {
                        const float *row = voxels + (qsizetype(z * factor[2] + k) * n[1] + y * factor[1] + j) * n[0] + x * factor[0];
                        for (int i = 0; i < factor[0] && x * factor[0] + i < n[0]; ++i)
                            if (std::isfinite(row[i])) {
                                sum += row[i];
                                ++count;
                            }
                    }
                // A voxel with no value, or an endless one, is air. The few
                // values far outside the range that shows would only blur
                // into their neighbours.
                const float mean = count > 0 ? sign * sum / count : low;
                *to++ = std::isfinite(mean) ? std::clamp(mean, low, high) : low;
            }
    });

    if (stopped())
        return;
    // Where the patient ends and the air begins: the values fall into two
    // heaps, and the edge is set between the two, nearer the air so that
    // dim skin is still inside. Otsu's split of a histogram finds the heaps.
    const int bins = 256;
    double histogram[bins] = {};
    const qsizetype every = std::max<qsizetype>(1, cells / 4000000);
    const float perBin = (bins - 1) / (high - low);
    for (qsizetype i = 0; i < cells; i += every)
        histogram[std::clamp(int((values[i] - low) * perBin), 0, bins - 1)] += 1;
    double total = 0, weighted = 0;
    for (int bin = 0; bin < bins; ++bin) {
        total += histogram[bin];
        weighted += histogram[bin] * bin;
    }
    double best = -1, below = 0, belowWeighted = 0, air = 0, tissue = 0;
    for (int bin = 0; bin < bins - 1; ++bin) {
        below += histogram[bin];
        belowWeighted += histogram[bin] * bin;
        if (below <= 0 || below >= total)
            continue;
        const double m0 = belowWeighted / below, m1 = (weighted - belowWeighted) / (total - below);
        const double apart = below * (total - below) * (m1 - m0) * (m1 - m0);
        if (apart > best) {
            best = apart;
            air = m0;
            tissue = m1;
        }
    }
    if (best <= 0 || tissue - air < 1) {
        problem = "empty";
        return;
    }
    const float airValue = low + float(air) / perBin, tissueValue = low + float(tissue) / perBin;
    // A fifth of the way: at more, the skin over the top of a head, faint
    // over its bright fat, is a layer full of holes over a second surface.
    const float threshold = airValue + 0.2f * (tissueValue - airValue);

    for (int axis = 0; axis < 3; ++axis)
        smooth(values, gn, axis);
    density.resize(cells);
    const float perValue = 200 / (tissueValue - airValue);
    each(gn[2], [&](int z) {
        const qsizetype start = qsizetype(z) * gn[1] * gn[0], end = start + qsizetype(gn[1]) * gn[0];
        for (qsizetype i = start; i < end; ++i)
            density[i] = quint8(std::clamp(edge + (values[i] - threshold) * perValue, 0.0f, 255.0f));
    });
    values = QVector<float>();

    if (stopped())
        return;
    // At half the grid, with room around it that counts as air: which cells
    // have any of the patient in them.
    for (int a = 0; a < 3; ++a)
        hn[a] = (gn[a] + 1) / 2;
    const float cellSize = std::min({s[0] * factor[0], s[1] * factor[1], s[2] * factor[2]}) * 2;
    // Air reaches the inside only through openings wider than this many
    // cells: a nostril or an ear is not a way into the skull's bone.
    const int reach = std::clamp(int(std::lround(3.5f / cellSize)), 1, 4);
    // The room around is wide enough that air beside the patient at the
    // grid's end is reached from it like any other.
    const int pad = 2 * reach + 1;
    const int pn[3] = {hn[0] + 2 * pad, hn[1] + 2 * pad, hn[2] + 2 * pad};
    const qsizetype padded = qsizetype(pn[0]) * pn[1] * pn[2];
    auto at = [&](int x, int y, int z) { return (qsizetype(z + pad) * pn[1] + y + pad) * pn[0] + x + pad; };
    QVector<quint8> body(padded, 0);
    each(hn[2], [&](int z) {
        for (int y = 0; y < hn[1]; ++y)
            for (int x = 0; x < hn[0]; ++x) {
                bool any = false;
                for (int k = 2 * z; k < std::min(2 * z + 2, gn[2]) && !any; ++k)
                    for (int j = 2 * y; j < std::min(2 * y + 2, gn[1]) && !any; ++j)
                        for (int i = 2 * x; i < std::min(2 * x + 2, gn[0]); ++i)
                            if (density[(qsizetype(k) * gn[1] + j) * gn[0] + i] >= edge) {
                                any = true;
                                break;
                            }
                body[at(x, y, z)] = any;
            }
    });

    if (stopped())
        return;
    // Noise in the air makes specks that float around the patient. Whatever
    // hangs together is kept if it is of a size to be a thing: the patient,
    // a hand beside it, a marker on the skin. The specks are put out.
    {
        QVector<int> group(padded, 0);
        QVector<qsizetype> sizes{0};
        QVector<qsizetype> stack;
        const qsizetype step[3] = {1, pn[0], qsizetype(pn[0]) * pn[1]};
        for (qsizetype start = 0; start < padded; ++start) {
            if (!body[start] || group[start])
                continue;
            const int id = int(sizes.size());
            qsizetype size = 0;
            group[start] = id;
            stack.push_back(start);
            while (!stack.isEmpty()) {
                const qsizetype cell = stack.takeLast();
                ++size;
                // The room around means no neighbour is off the grid.
                for (int dz = -1; dz <= 1; ++dz)
                    for (int dy = -1; dy <= 1; ++dy)
                        for (int dx = -1; dx <= 1; ++dx) {
                            const qsizetype other = cell + dx * step[0] + dy * step[1] + dz * step[2];
                            if (body[other] && !group[other]) {
                                group[other] = id;
                                stack.push_back(other);
                            }
                        }
            }
            sizes << size;
        }
        const qsizetype largest = *std::max_element(sizes.cbegin(), sizes.cend());
        if (largest == 0) {
            problem = "empty";
            return;
        }
        // In millimeters, about a fifth of a milliliter, and never less than
        // a thousandth of the largest; nor more than a twentieth of it,
        // which in a scan of something small, a specimen in microns, would
        // leave nothing at all.
        const float cellVolume = 8 * s[0] * factor[0] * s[1] * factor[1] * s[2] * factor[2];
        const double fifth = cellVolume > 0 ? 200.0 / cellVolume : 0;
        const qsizetype least = std::max<qsizetype>({qsizetype(std::min(fifth, largest / 20.0)), largest / 1000, 4});
        for (int z = 0; z < hn[2]; ++z)
            for (int y = 0; y < hn[1]; ++y)
                for (int x = 0; x < hn[0]; ++x) {
                    const qsizetype cell = at(x, y, z);
                    if (!body[cell] || sizes[group[cell]] >= least)
                        continue;
                    body[cell] = 0;
                    for (int k = 2 * z; k < std::min(2 * z + 2, gn[2]); ++k)
                        for (int j = 2 * y; j < std::min(2 * y + 2, gn[1]); ++j)
                            for (int i = 2 * x; i < std::min(2 * x + 2, gn[0]); ++i) {
                                quint8 &value = density[(qsizetype(k) * gn[1] + j) * gn[0] + i];
                                value = std::min<quint8>(value, 96);
                            }
                }
    }

    if (stopped())
        return;
    // The air outside is what is reached from the room around the grid
    // without squeezing through a narrow opening; dark cells it doesn't
    // reach are enclosed by the patient.
    {
        // Air that is more than `reach` cells from the patient.
        QVector<quint8> near = body;
        swell(near, pn, reach);
        QVector<quint8> outside(padded, 0);
        QVector<qsizetype> stack;
        const qsizetype step[3] = {1, pn[0], qsizetype(pn[0]) * pn[1]};
        // The first cell is in the room around, well clear of everything.
        outside[0] = 1;
        stack.push_back(0);
        while (!stack.isEmpty()) {
            const qsizetype cell = stack.takeLast();
            const int coordinate[3] = {int(cell % pn[0]), int(cell / pn[0] % pn[1]), int(cell / step[2])};
            for (int a = 0; a < 3; ++a)
                for (int way = -1; way <= 1; way += 2) {
                    if (coordinate[a] + way < 0 || coordinate[a] + way >= pn[a])
                        continue;
                    const qsizetype other = cell + way * step[a];
                    if (!outside[other] && !near[other]) {
                        outside[other] = 1;
                        stack.push_back(other);
                    }
                }
        }
        // And the air between it and the patient.
        swell(outside, pn, reach);
        enclosed.resize(qsizetype(hn[0]) * hn[1] * hn[2]);
        QVector<quint8> hole(padded, 0);
        for (qsizetype i = 0; i < padded; ++i)
            hole[i] = !body[i] && !outside[i];
        // A cell of the patient beside a hole counts with it, so that no
        // seam is left between the hole and its wall.
        each(hn[2], [&](int z) {
            for (int y = 0; y < hn[1]; ++y)
                for (int x = 0; x < hn[0]; ++x) {
                    const qsizetype cell = at(x, y, z);
                    bool in = hole[cell];
                    for (int dz = -1; dz <= 1 && !in && body[cell]; ++dz)
                        for (int dy = -1; dy <= 1 && !in; ++dy)
                            for (int dx = -1; dx <= 1 && !in; ++dx)
                                in = hole[cell + dx * step[0] + dy * step[1] + dz * step[2]];
                    enclosed[(qsizetype(z) * hn[1] + y) * hn[0] + x] = in ? 255 : 0;
                }
        });

        // How much of the room around a place is filled, for the shading.
        for (int a = 0; a < 3; ++a)
            cn[a] = (gn[a] - 1) / 4 + 1;
        const qsizetype coarse = qsizetype(cn[0]) * cn[1] * cn[2];
        QVector<float> full(coarse, 0);
        for (int z = 0; z < hn[2]; ++z)
            for (int y = 0; y < hn[1]; ++y)
                for (int x = 0; x < hn[0]; ++x) {
                    const qsizetype cell = at(x, y, z);
                    if (body[cell] || hole[cell])
                        full[(qsizetype(z / 2) * cn[1] + y / 2) * cn[0] + x / 2] += 255.0f / 8;
                }
        for (int axis = 0; axis < 3; ++axis)
            smooth(full, cn, axis);
        filled.resize(coarse);
        for (qsizetype i = 0; i < coarse; ++i)
            filled[i] = quint8(std::clamp(full[i], 0.0f, 255.0f));
    }

    // A value between the cells of a quarter-cell comes from the five cells
    // along each axis that it starts at, so a quarter-cell is empty when
    // none of those reaches the edge.
    away.resize(qsizetype(cn[0]) * cn[1] * cn[2]);
    int first[3] = {cn[0], cn[1], cn[2]}, last[3] = {-1, -1, -1};
    for (int z = 0; z < cn[2]; ++z)
        for (int y = 0; y < cn[1]; ++y)
            for (int x = 0; x < cn[0]; ++x) {
                bool any = false;
                for (int k = 4 * z; k <= std::min(4 * z + 4, gn[2] - 1) && !any; ++k)
                    for (int j = 4 * y; j <= std::min(4 * y + 4, gn[1] - 1) && !any; ++j) {
                        const quint8 *row = density.constData() + (qsizetype(k) * gn[1] + j) * gn[0];
                        for (int i = 4 * x; i <= std::min(4 * x + 4, gn[0] - 1); ++i)
                            if (row[i] >= edge) {
                                any = true;
                                break;
                            }
                    }
                away[(qsizetype(z) * cn[1] + y) * cn[0] + x] = any ? 0 : 255;
                if (!any)
                    continue;
                const int cell[3] = {x, y, z};
                for (int a = 0; a < 3; ++a) {
                    first[a] = std::min(first[a], cell[a]);
                    last[a] = std::max(last[a], cell[a]);
                }
            }
    if (last[0] < 0) {
        problem = "empty";
        return;
    }
    for (int a = 0; a < 3; ++a) {
        const float from = std::max(0.0f, first[a] * 4.0f), to = std::min(float(gn[a] - 1), last[a] * 4.0f + 4);
        lo[a] = (from - shift[a]) / scale[a];
        hi[a] = (to - shift[a]) / scale[a];
    }
    if (stopped())
        return;
    // The ball: the middles of the quarter-cells with any of the patient in
    // them, and a middle for the ball that is moved toward whichever is
    // farthest from it, by less each time, which settles close to the
    // middle of the smallest ball there is.
    QVector<Vec> places;
    float cellReach = 0;
    for (int a = 0; a < 3; ++a)
        cellReach += 4 / (scale[a] * scale[a]);
    cellReach = std::sqrt(cellReach);
    for (int z = first[2]; z <= last[2]; ++z)
        for (int y = first[1]; y <= last[1]; ++y)
            for (int x = first[0]; x <= last[0]; ++x)
                if (!away[(qsizetype(z) * cn[1] + y) * cn[0] + x])
                    places.push_back({(x * 4.0f + 2 - shift[0]) / scale[0], (y * 4.0f + 2 - shift[1]) / scale[1], (z * 4.0f + 2 - shift[2]) / scale[2]});
    Vec ball{(lo[0] + hi[0]) / 2, (lo[1] + hi[1]) / 2, (lo[2] + hi[2]) / 2};
    float farthest = 0;
    for (int round = 1; round <= 64; ++round) {
        Vec far = ball;
        farthest = 0;
        for (const Vec &place : places) {
            const Vec off = place - ball;
            const float squared = dot(off, off);
            if (squared > farthest) {
                farthest = squared;
                far = place;
            }
        }
        if (round < 64)
            ball = ball + (far - ball) * (1.0f / (round + 1));
    }
    center[0] = ball.x, center[1] = ball.y, center[2] = ball.z;
    // A quarter-cell reaches half its own width beyond its middle.
    radius = std::sqrt(farthest) + cellReach;
    spread(away, cn[0], cn[1], cn[2]);
}

// Follows a ray, given in the surface's grid, from one distance to another
// until it is inside the patient, and says how far that is. `atStart` is
// set when it was inside from the first.
bool Solid::Data::march(const float o[3], const float d[3], float from, float to, float *hit, bool *atStart) const {
    const float fastest = std::max({std::abs(d[0]), std::abs(d[1]), std::abs(d[2])});
    const float length = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (!(fastest > 0))
        return false;
    const float step = 1 / length;
    const quint8 *cells = density.constData();
    const quint8 *far = away.constData();
    const float most[3] = {float(gn[0] - 1), float(gn[1] - 1), float(gn[2] - 1)};
    float t = from, outside = from;
    bool first = true, last = false;
    *atStart = false;
    while (!last) {
        // The last look is at the very end, so that what ends there, at
        // the scan's own end, ends in a clean line.
        if (t >= to) {
            t = to;
            last = true;
        }
        const float x = std::clamp(o[0] + t * d[0], 0.0f, most[0]), y = std::clamp(o[1] + t * d[1], 0.0f, most[1]),
                    z = std::clamp(o[2] + t * d[2], 0.0f, most[2]);
        const int clear = far[(qsizetype(int(z) >> 2) * cn[1] + (int(y) >> 2)) * cn[0] + (int(x) >> 2)];
        if (clear >= 1) {
            // Nothing within this many cells, less the one the ray is in.
            outside = t;
            t += clear >= 2 ? (clear - 1) * 4 / fastest : step;
            first = false;
            continue;
        }
        if (between(cells, gn, x, y, z) >= edge) {
            if (first) {
                *hit = from;
                *atStart = true;
                return true;
            }
            // Halved down to a thirtieth of a cell.
            float in = t;
            for (int i = 0; i < 5; ++i) {
                const float middle = (outside + in) / 2;
                if (between(cells, gn, o[0] + middle * d[0], o[1] + middle * d[1], o[2] + middle * d[2]) >= edge)
                    in = middle;
                else
                    outside = middle;
            }
            *hit = (outside + in) / 2;
            return true;
        }
        outside = t;
        t += step;
        first = false;
    }
    return false;
}

// Which way the surface faces at a point of the grid, in the patient:
// towards where the values fall.
Vec Solid::Data::normal(Vec g) const {
    const quint8 *cells = density.constData();
    const Vec slope{(between(cells, gn, g.x + 1, g.y, g.z) - between(cells, gn, g.x - 1, g.y, g.z)) * scale[0],
                    (between(cells, gn, g.x, g.y + 1, g.z) - between(cells, gn, g.x, g.y - 1, g.z)) * scale[1],
                    (between(cells, gn, g.x, g.y, g.z + 1) - between(cells, gn, g.x, g.y, g.z - 1)) * scale[2]};
    return unit(slope * -1);
}

namespace {

// Smooths a grid of bytes along one axis with the weights 1 2 1, in place,
// a line at a time: a marked box is small beside the scan, or where it
// isn't, a float for each of its voxels would be most of what the scan
// itself takes.
void smoothBytes(QVector<quint8> &cells, const int n[3], int axis) {
    const int length = n[axis];
    if (length < 3)
        return;
    const qsizetype step = axis == 0 ? 1 : axis == 1 ? n[0] : qsizetype(n[0]) * n[1];
    const int across = axis == 0 ? n[1] : n[0], stacked = axis == 2 ? n[1] : n[2];
    const qsizetype acrossStep = axis == 0 ? n[0] : 1, stackedStep = axis == 2 ? n[0] : qsizetype(n[0]) * n[1];
    each(stacked, [&](int j) {
        QVector<quint8> line(length);
        for (int i = 0; i < across; ++i) {
            quint8 *start = cells.data() + j * stackedStep + i * acrossStep;
            bool any = false;
            for (int k = 0; k < length; ++k) {
                line[k] = start[k * step];
                any = any || line[k];
            }
            if (!any)
                continue;
            for (int k = 0; k < length; ++k)
                start[k * step] = quint8((line[std::max(k - 1, 0)] + 2 * line[k] + line[std::min(k + 1, length - 1)] + 2) / 4);
        }
    });
}

}

std::shared_ptr<const Marked> Solid::mark(const QList<MarkBox> &boxes) const {
    const int *n = d->n;
    if (!d->problem.isEmpty())
        return nullptr;
    auto marked = std::make_shared<Marked>();
    for (const MarkBox &given : boxes) {
        bool fits = given.mask.size() == qsizetype(given.size[0]) * given.size[1] * given.size[2];
        for (int a = 0; a < 3; ++a)
            fits = fits && given.size[a] > 0 && given.from[a] >= 0 && given.from[a] + given.size[a] <= n[a];
        if (!fits || std::all_of(given.mask.cbegin(), given.mask.cend(), [](quint8 inside) { return !inside; }))
            continue;
        Marked::Part part;
        part.box = given;
        // Room around for the field to fall to nothing in.
        const int room = 5;
        for (int a = 0; a < 3; ++a) {
            part.first[a] = given.from[a] - room;
            part.n[a] = given.size[a] + 2 * room;
        }
        const int *m = part.n;
        part.field.fill(0, qsizetype(m[0]) * m[1] * m[2]);
        const quint8 *in = given.mask.constData();
        for (int z = 0; z < given.size[2]; ++z)
            for (int y = 0; y < given.size[1]; ++y) {
                quint8 *to = part.field.data() + (qsizetype(z + room) * m[1] + y + room) * m[0] + room;
                for (int x = 0; x < given.size[0]; ++x, ++in)
                    to[x] = *in ? 255 : 0;
            }
        // Four times: a region grown voxel by voxel has a rough edge, which
        // less leaves lumpy.
        for (int pass = 0; pass < 4; ++pass)
            for (int axis = 0; axis < 3; ++axis)
                smoothBytes(part.field, m, axis);
        // Smoothing wears away what is thin: a voxel by itself, a sheet one
        // slice thick, the tip of a spur. A marked voxel that it has taken
        // below the surface is put back above it, as large as a voxel is,
        // so that what was measured shows however small it is.
        in = given.mask.constData();
        for (int z = 0; z < given.size[2]; ++z)
            for (int y = 0; y < given.size[1]; ++y) {
                quint8 *to = part.field.data() + (qsizetype(z + room) * m[1] + y + room) * m[0] + room;
                for (int x = 0; x < given.size[0]; ++x, ++in)
                    if (*in && to[x] < markEdge)
                        to[x] = markKept;
            }
        marked->parts.push_back(std::move(part));
    }
    if (marked->parts.empty())
        return nullptr;
    return marked;
}

std::shared_ptr<const Marked> Solid::mark(const std::shared_ptr<const QVector<quint8>> &mask) const {
    const int *n = d->n;
    if (!mask || !d->problem.isEmpty() || mask->size() != qsizetype(n[0]) * n[1] * n[2])
        return nullptr;
    int first[3] = {n[0], n[1], n[2]}, last[3] = {-1, -1, -1};
    const quint8 *in = mask->constData();
    for (int z = 0; z < n[2]; ++z)
        for (int y = 0; y < n[1]; ++y) {
            const quint8 *row = in + (qsizetype(z) * n[1] + y) * n[0];
            for (int x = 0; x < n[0]; ++x)
                if (row[x]) {
                    first[0] = std::min(first[0], x), last[0] = std::max(last[0], x);
                    first[1] = std::min(first[1], y), last[1] = std::max(last[1], y);
                    first[2] = std::min(first[2], z), last[2] = std::max(last[2], z);
                }
        }
    if (last[0] < 0)
        return nullptr;
    MarkBox box;
    for (int a = 0; a < 3; ++a) {
        box.from[a] = first[a];
        box.size[a] = last[a] - first[a] + 1;
    }
    box.mask.resize(qsizetype(box.size[0]) * box.size[1] * box.size[2]);
    quint8 *to = box.mask.data();
    for (int z = first[2]; z <= last[2]; ++z)
        for (int y = first[1]; y <= last[1]; ++y, to += box.size[0])
            std::copy_n(in + (qsizetype(z) * n[1] + y) * n[0] + first[0], box.size[0], to);
    return mark(QList<MarkBox>{box});
}

namespace {

// What a ray met first, for telling where the picture has an edge.
enum Kind { Nothing, Skin, Face, Mark };

struct Seen {
    Vec color;
    Kind kind = Nothing;
    float depth = 0;
};

}

QImage Solid::render(const View3D &view, const Marked *marked, const std::atomic_bool *cancel) const {
    const int width = std::max(1, view.size.width()), height = std::max(1, view.size.height());
    QImage image(width, height, QImage::Format_RGB32);
    image.fill(view.background);
    if (!d->problem.isEmpty())
        return image;
    const Data &data = *d;
    const Volume &v = *data.volume;
    const float *voxels = v.voxels.constData() + qsizetype(data.time) * data.n[0] * data.n[1] * data.n[2];

    const Frame eyes = frame(view.azimuth, view.elevation);
    float perPixel = 0;
    const Vec eye = data.eyeFor(view, &perPixel);

    // The cut: on the eye's side of the point along each axis.
    const float point[3] = {float(view.point[0]) * data.s[0], float(view.point[1]) * data.s[1], float(view.point[2]) * data.s[2]};
    const float side[3] = {eye.x >= point[0] ? 1.0f : -1.0f, eye.y >= point[1] ? 1.0f : -1.0f, eye.z >= point[2] ? 1.0f : -1.0f};

    const auto channel = [](const QColor &c) { return Vec{float(c.redF()), float(c.greenF()), float(c.blueF())}; };
    const Vec background = channel(view.background), highlight = channel(view.highlight);
    const bool light = 0.2126f * background.x + 0.7152f * background.y + 0.0722f * background.z > 0.5f;
    // A neutral, slightly warm plaster, a shade darker where the room is
    // light so that its lit side still stands off it.
    const Vec plaster = light ? Vec{0.80f, 0.79f, 0.77f} : Vec{0.90f, 0.89f, 0.87f};
    // One soft lamp over the eye's left shoulder, and a weaker one from the
    // right to open the shadows. They turn with the eye, so the head is lit
    // the same from every side.
    const Vec key = unit(eyes.right * -0.5f + eyes.up * 0.6f + eyes.toEye * 0.65f);
    const Vec fill = unit(eyes.right * 0.8f + eyes.up * -0.1f + eyes.toEye * 0.5f);

    const float low = float(view.level - view.width / 2), perGray = float(1 / view.width);

    // The gray a slice shows at a place between voxels: each voxel's own
    // gray, as renderSlice has it, mixed as a slice's pixels are when it is
    // drawn larger.
    const auto gray = [&](float x, float y, float z) {
        const int *n = data.n;
        x = std::clamp(x, 0.0f, float(n[0] - 1));
        y = std::clamp(y, 0.0f, float(n[1] - 1));
        z = std::clamp(z, 0.0f, float(n[2] - 1));
        const int ix = std::min(int(x), n[0] - 2), iy = std::min(int(y), n[1] - 2), iz = std::min(int(z), n[2] - 2);
        const float fx = x - ix, fy = y - iy, fz = z - iz;
        float sum = 0;
        for (int k = 0; k < 2; ++k)
            for (int j = 0; j < 2; ++j)
                for (int i = 0; i < 2; ++i) {
                    const float weight = (i ? fx : 1 - fx) * (j ? fy : 1 - fy) * (k ? fz : 1 - fz);
                    if (weight <= 0)
                        continue;
                    const float value = voxels[(qsizetype(iz + k) * n[1] + iy + j) * n[0] + ix + i];
                    const float shown = std::clamp((value - low) * perGray, 0.0f, 1.0f);
                    // A voxel with no value is black, as on a slice; so is
                    // one the window can make nothing of.
                    sum += weight * (!std::isfinite(shown) ? 0 : v.inverted ? 1 - shown : shown);
                }
        return sum;
    };
    // How much of a place between voxels is marked, from 0 to 1.
    const auto markedAt = [&](float x, float y, float z) {
        if (!marked)
            return 0.0f;
        const int *n = data.n;
        x = std::clamp(x, 0.0f, float(n[0] - 1));
        y = std::clamp(y, 0.0f, float(n[1] - 1));
        z = std::clamp(z, 0.0f, float(n[2] - 1));
        const int ix = std::min(int(x), n[0] - 2), iy = std::min(int(y), n[1] - 2), iz = std::min(int(z), n[2] - 2);
        const float fx = x - ix, fy = y - iy, fz = z - iz;
        float sum = 0;
        for (int k = 0; k < 2; ++k)
            for (int j = 0; j < 2; ++j)
                for (int i = 0; i < 2; ++i)
                    if (marked->holds(ix + i, iy + j, iz + k))
                        sum += (i ? fx : 1 - fx) * (j ? fy : 1 - fy) * (k ? fz : 1 - fz);
        return sum;
    };

    // A lit surface of a color, facing `normal`, seen along `ray`.
    const auto lit = [&](Vec color, Vec normal, Vec ray, float open) {
        const float towardKey = dot(normal, key);
        // Wrapped a little around the edge of the shadow, which keeps it soft.
        const float wrapped = std::clamp((towardKey + 0.35f) / 1.35f, 0.0f, 1.0f);
        const float towardFill = std::max(0.0f, dot(normal, fill));
        const float facing = std::max(0.0f, -dot(normal, ray));
        const Vec halfway = unit(key - ray);
        const float shine = std::pow(std::max(0.0f, dot(normal, halfway)), 30.0f) * 0.10f * open;
        // A surface seen edge on falls off against a light room and catches
        // a little light against a dark one, so the outline always reads.
        const float grazing = std::pow(1 - facing, 3.0f);
        const float brightness = (0.22f + 0.78f * wrapped * std::sqrt(wrapped) + 0.12f * towardFill) * open;
        const float rim = light ? 1 - 0.35f * grazing : 1 + 0.25f * grazing * open;
        const Vec shaded = color * (brightness * rim) + Vec{shine, shine, shine};
        return Vec{std::min(shaded.x, 1.0f), std::min(shaded.y, 1.0f), std::min(shaded.z, 1.0f)};
    };
    // How open the room in front of a point of the surface is: less in a
    // fold or a hollow, which is darker for it, as under an overcast sky.
    const auto openness = [&](Vec place, Vec normal) {
        const Vec g = data.toGrid(place + normal * (data.s[0] * data.factor[0] * 5));
        const float full = between(data.filled.constData(), data.cn, (g.x + 0.5f) / 4 - 0.5f, (g.y + 0.5f) / 4 - 0.5f, (g.z + 0.5f) / 4 - 0.5f) / 255;
        return 1 - std::clamp((full - 0.16f) * 1.5f, 0.0f, 0.62f);
    };

    // The first place along a ray where the field of a marked part is
    // crossed: the nearest of them all.
    const auto marchMark = [&](Vec origin, Vec ray, float from, float to, float *hit) {
        if (!marked)
            return false;
        const float dir[3] = {ray.x / data.s[0], ray.y / data.s[1], ray.z / data.s[2]};
        const float step = 0.5f / std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
        bool met = false;
        for (const Marked::Part &part : marked->parts) {
            const float o[3] = {origin.x / data.s[0] - part.first[0], origin.y / data.s[1] - part.first[1], origin.z / data.s[2] - part.first[2]};
            const float none[3] = {0, 0, 0}, most[3] = {float(part.n[0] - 1), float(part.n[1] - 1), float(part.n[2] - 1)};
            // No further than the nearest found so far.
            float start = from, end = met ? std::min(to, *hit) : to;
            if (!clip(o, dir, none, most, &start, &end))
                continue;
            const quint8 *field = part.field.constData();
            float outside = start;
            for (float t = start; t <= end; t += step) {
                if (between(field, part.n, o[0] + t * dir[0], o[1] + t * dir[1], o[2] + t * dir[2]) < markEdge) {
                    outside = t;
                    continue;
                }
                float in = t;
                for (int i = 0; i < 4 && in > outside; ++i) {
                    const float middle = (outside + in) / 2;
                    if (between(field, part.n, o[0] + middle * dir[0], o[1] + middle * dir[1], o[2] + middle * dir[2]) >= markEdge)
                        in = middle;
                    else
                        outside = middle;
                }
                if (!met || in < *hit)
                    *hit = in;
                met = true;
                break;
            }
        }
        return met;
    };
    // Which way the marked surface faces at a place on it: that of the part
    // whose field is strongest there.
    const auto markNormal = [&](Vec place) {
        const float at[3] = {place.x / data.s[0], place.y / data.s[1], place.z / data.s[2]};
        const Marked::Part *nearest = &marked->parts.front();
        float most = -1;
        for (const Marked::Part &part : marked->parts) {
            const float x = at[0] - part.first[0], y = at[1] - part.first[1], z = at[2] - part.first[2];
            if (x < 0 || y < 0 || z < 0 || x > part.n[0] - 1 || y > part.n[1] - 1 || z > part.n[2] - 1)
                continue;
            const float here = between(part.field.constData(), part.n, x, y, z);
            if (here > most) {
                most = here;
                nearest = &part;
            }
        }
        const float x = at[0] - nearest->first[0], y = at[1] - nearest->first[1], z = at[2] - nearest->first[2];
        const quint8 *field = nearest->field.constData();
        const int *n = nearest->n;
        return unit(Vec{(between(field, n, x - 1, y, z) - between(field, n, x + 1, y, z)) / data.s[0],
                        (between(field, n, x, y - 1, z) - between(field, n, x, y + 1, z)) / data.s[1],
                        (between(field, n, x, y, z - 1) - between(field, n, x, y, z + 1)) / data.s[2]});
    };
    // The marked surface is the highlight color itself, lit, and a little
    // lighter than paint so that it glows inside the shell.
    const auto markColor = [&](Vec place, Vec ray) {
        const Vec normal = markNormal(place);
        const Vec shaded = lit(highlight, normal, ray, 1);
        return mix(shaded, highlight, 0.35f);
    };

    // A flat face where the scan is cut, by the point's planes or by its
    // own end: the slice's gray, tinted where it is marked.
    const auto face = [&](Vec place, int axis, bool onPoint) {
        float x = place.x / data.s[0], y = place.y / data.s[1], z = place.z / data.s[2];
        // Exactly the slice through the point, whatever the ray's rounding.
        if (onPoint)
            (axis == 0 ? x : axis == 1 ? y : z) = float(view.point[axis]);
        const float shown = gray(x, y, z);
        const float tint = markedAt(x, y, z) * 0.36f;
        return mix(Vec{shown, shown, shown}, highlight, tint);
    };

    const float boxLow[3] = {0, 0, 0}, boxHigh[3] = {float(data.gn[0] - 1), float(data.gn[1] - 1), float(data.gn[2] - 1)};

    const auto trace = [&](float px, float py) {
        Seen seen;
        seen.color = background;
        const Vec ray = unit(eyes.toEye * -1 + eyes.right * ((px - width / 2.0f) * perPixel) + eyes.up * ((height / 2.0f - py) * perPixel));
        const Vec origin = data.toGrid(eye);
        const float o[3] = {origin.x, origin.y, origin.z};
        const float dir[3] = {ray.x * data.scale[0], ray.y * data.scale[1], ray.z * data.scale[2]};
        float from = 0, to = 1e9f;
        if (!clip(o, dir, boxLow, boxHigh, &from, &to))
            return seen;
        // Which face of the scan's own box the ray comes in through.
        int entry = 0;
        float nearest = 1e9f;
        const Vec in = data.toGrid(eye + ray * from);
        for (int a = 0; a < 3; ++a) {
            const float off = std::min(std::abs(in[a] - boxLow[a]), std::abs(in[a] - boxHigh[a]));
            if (off < nearest) {
                nearest = off;
                entry = a;
            }
        }
        bool onPoint = false;
        if (view.cut) {
            // The eye is in the part taken away, and a ray leaves that part
            // once, through one of the point's three planes.
            float leaves = 1e9f;
            int through = 0;
            for (int a = 0; a < 3; ++a) {
                if (ray[a] * side[a] >= 0)
                    continue;
                const float t = (point[a] - eye[a]) / ray[a];
                if (t < leaves) {
                    leaves = t;
                    through = a;
                }
            }
            if (leaves >= to)
                return seen;
            if (leaves > from) {
                from = leaves;
                entry = through;
                onPoint = true;
            }
        }

        const Vec start = eye + ray * from;
        const bool within = data.inside(data.toGrid(start));
        // Through glass, only the cut is a face: where the scan itself ends
        // inside the patient, the shell is open, and the inside shows.
        if (within && (onPoint || !view.glass)) {
            seen.color = face(start, entry, onPoint);
            seen.kind = Face;
            seen.depth = from;
            return seen;
        }
        float skin = 0;
        bool atStart = false;
        const bool met = !within && data.march(o, dir, from, to, &skin, &atStart);
        float spot = 0;
        const bool metMark = marchMark(eye, ray, from, met && !view.glass ? skin + 2 : to, &spot);

        if (!view.glass) {
            if (!met && !metMark)
                return seen;
            if (metMark && (!met || spot <= skin)) {
                seen.color = markColor(eye + ray * spot, ray);
                seen.kind = Mark;
                seen.depth = spot;
                return seen;
            }
            const Vec place = eye + ray * skin;
            const Vec normal = data.normal(data.toGrid(place));
            // Skin that is itself marked takes the highlight.
            const float tint = markedAt(place.x / data.s[0], place.y / data.s[1], place.z / data.s[2]);
            seen.color = lit(mix(plaster, highlight, tint), normal, ray, openness(place, normal));
            seen.kind = Skin;
            seen.depth = skin;
            return seen;
        }

        // A shell of glass: faint where it faces the eye and stronger where
        // it turns away, which draws the outline. The far side shows through
        // the near one, and what is marked shows through both.
        const Vec glass = light ? Vec{0.30f, 0.32f, 0.36f} : Vec{0.86f, 0.89f, 0.94f};
        const auto veil = [&](Vec under, float at, float strength) {
            const Vec place = eye + ray * at;
            const Vec normal = data.normal(data.toGrid(place));
            const float facing = std::abs(dot(normal, ray));
            const float wrapped = std::clamp((dot(normal, key) + 0.5f) / 1.5f, 0.0f, 1.0f);
            const float alpha = std::clamp(strength * (0.10f + 0.80f * std::pow(1 - facing, 2.2f)), 0.0f, 1.0f);
            return mix(under, glass * (0.75f + 0.25f * wrapped), alpha);
        };
        if (!met && !metMark && !within)
            return seen;
        // Where the shell is open it is not left bare, which reads as a hole
        // torn in the patient: it has the haze of glass seen face on, with
        // no outline of its own, so the flat end still draws no box.
        const float ajar = 0.12f;
        Vec color = background;
        if (met || within) {
            // The far side: the first skin a ray coming back the other way
            // meets. Where the patient goes on beyond the scan's end there
            // is none: the shell is open there, at either side, since a
            // veil over the flat end reads as a box around the patient.
            const Vec end = data.toGrid(eye + ray * to);
            const float back[3] = {end.x, end.y, end.z}, reverse[3] = {-dir[0], -dir[1], -dir[2]};
            float far = 0;
            bool open = false;
            if (data.march(back, reverse, 0, to - (met ? skin + 1 : from), &far, &open))
                color = open ? mix(color, glass * 0.85f, 0.55f * ajar) : veil(color, to - far, 0.55f);
        }
        if (metMark)
            color = markColor(eye + ray * spot, ray);
        if (met && (!metMark || skin < spot))
            color = veil(color, skin, 1);
        else if (within && (!metMark || from < spot))
            color = mix(color, glass * 0.85f, ajar);
        seen.color = color;
        seen.kind = metMark ? Mark : met ? Skin : Nothing;
        seen.depth = metMark ? spot : met ? skin : 0;
        return seen;
    };

    QVector<Seen> all(qsizetype(width) * height);
    const int band = 8, bands = (height + band - 1) / band;
    each(bands, [&](int index) {
        if (cancel && cancel->load())
            return;
        for (int y = index * band; y < std::min(height, (index + 1) * band); ++y)
            for (int x = 0; x < width; ++x)
                all[qsizetype(y) * width + x] = trace(x + 0.5f, y + 0.5f);
    });
    if (cancel && cancel->load())
        return {};

    // Where one thing ends against another, a pixel is part one and part
    // the other: those are looked at through four rays more.
    each(bands, [&](int index) {
        if (cancel && cancel->load())
            return;
        for (int y = index * band; y < std::min(height, (index + 1) * band); ++y) {
            QRgb *line = reinterpret_cast<QRgb *>(image.scanLine(y));
            for (int x = 0; x < width; ++x) {
                const Seen &here = all[qsizetype(y) * width + x];
                Vec color = here.color;
                bool onEdge = false;
                for (int side = 0; side < 4 && view.smooth && !onEdge; ++side) {
                    const int ox = x + (side == 0 ? -1 : side == 1 ? 1 : 0), oy = y + (side == 2 ? -1 : side == 3 ? 1 : 0);
                    if (ox < 0 || oy < 0 || ox >= width || oy >= height)
                        continue;
                    const Seen &other = all[qsizetype(oy) * width + ox];
                    onEdge = other.kind != here.kind || (here.kind != Nothing && std::abs(other.depth - here.depth) > 4 * perPixel * here.depth + 1.5f);
                }
                if (onEdge) {
                    static const float spots[4][2] = {{0.375f, 0.125f}, {0.875f, 0.375f}, {0.125f, 0.625f}, {0.625f, 0.875f}};
                    Vec sum;
                    for (const auto &at : spots)
                        sum = sum + trace(x + at[0], y + at[1]).color;
                    color = sum * 0.25f;
                }
                line[x] = qRgb(int(std::lround(std::clamp(color.x, 0.0f, 1.0f) * 255)), int(std::lround(std::clamp(color.y, 0.0f, 1.0f) * 255)),
                               int(std::lround(std::clamp(color.z, 0.0f, 1.0f) * 255)));
            }
        }
    });
    if (cancel && cancel->load())
        return {};
    return image;
}

QPointF Solid::project(const View3D &view, double x, double y, double z) const {
    const int width = std::max(1, view.size.width()), height = std::max(1, view.size.height());
    if (!d->problem.isEmpty())
        return {width / 2.0, height / 2.0};
    const Data &data = *d;
    const Frame eyes = frame(view.azimuth, view.elevation);
    float perPixel = 0;
    const Vec eye = data.eyeFor(view, &perPixel);
    const Vec to = Vec{float(x) * data.s[0], float(y) * data.s[1], float(z) * data.s[2]} - eye;
    const float ahead = std::max(1e-3f, -dot(to, eyes.toEye));
    return {width / 2.0 + dot(to, eyes.right) / ahead / perPixel, height / 2.0 - dot(to, eyes.up) / ahead / perPixel};
}

Compass compass(double azimuth, double elevation) {
    const Frame eyes = frame(azimuth, elevation);
    const auto seen = [&](Vec axis) {
        return std::array<double, 3>{dot(axis, eyes.right), dot(axis, eyes.up), dot(axis, eyes.toEye)};
    };
    return {seen({1, 0, 0}), seen({0, 1, 0}), seen({0, 0, 1})};
}

}
