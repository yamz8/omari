#include "grow.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <queue>
#include <vector>

namespace {

// How far around the voxel that was pointed at the flood starts from, in
// millimeters: far enough to be around a speck, and well inside anything
// worth measuring.
constexpr double seedReach = 1.5;
// The tolerances tried are a ladder, each rung this much above the last.
const double rung = std::pow(2.0, 1.0 / 8);
// A region that has grown by this much is no longer the same thing: more
// than its rim joining little by little, it has broken into what lies
// around it.
constexpr double leak = 1.5;
// Fewer voxels than this are a speck, not something to measure.
constexpr qsizetype fewest = 10;
// A thing holds its size over at least this many rungs. Voxels that merely
// happen to be alike, as in noise, gather and break out within fewer, and
// so does a whole brain's gray matter, which is no one thing to measure.
constexpr qsizetype steady = 5;
// A voxel beside the region belongs to it when its own value is within this
// many of the scan's noise of the region's value there.
constexpr double rimNoise = 3;

// The scan lightly smoothed, each voxel with its 26 neighbours weighted 1 2 1
// along every axis, which takes most of the noise out of the step from one
// voxel to the next and leaves an edge where it is. Worked out where it is
// asked for and kept in blocks, since a flood sees a small part of a scan.
class Smoothed {
public:
    Smoothed(const Volume &v, const float *voxels)
        : m_nx(v.nx), m_ny(v.ny), m_nz(v.nz), m_voxels(voxels), m_across((v.nx + side - 1) / side),
          m_down((v.ny + side - 1) / side), m_blocks(size_t(m_across) * m_down * ((v.nz + side - 1) / side)) {}

    float at(int x, int y, int z) {
        std::unique_ptr<float[]> &block = m_blocks[(size_t(z / side) * m_down + y / side) * m_across + x / side];
        if (!block) {
            block.reset(new float[side * side * side]);
            std::fill_n(block.get(), side * side * side, float(NAN));
        }
        float &kept = block[((z % side) * side + y % side) * side + x % side];
        if (std::isnan(kept))
            kept = smooth(x, y, z);
        return kept;
    }
    float at(quint32 index) { return at(int(index % m_nx), int(index / m_nx % m_ny), int(index / (quint32(m_nx) * m_ny))); }

private:
    static constexpr int side = 16;

    float smooth(int x, int y, int z) const {
        // Voxels off the scan, or without a value, are left out, and the
        // rest weigh as much more.
        double sum = 0, weight = 0;
        for (int dz = -1; dz <= 1; ++dz) {
            if (z + dz < 0 || z + dz >= m_nz)
                continue;
            for (int dy = -1; dy <= 1; ++dy) {
                if (y + dy < 0 || y + dy >= m_ny)
                    continue;
                const float *line = m_voxels + (qsizetype(z + dz) * m_ny + y + dy) * m_nx;
                const int k = (2 - std::abs(dz)) * (2 - std::abs(dy));
                for (int dx = -1; dx <= 1; ++dx) {
                    if (x + dx < 0 || x + dx >= m_nx || !std::isfinite(line[x + dx]))
                        continue;
                    sum += k * (2 - std::abs(dx)) * double(line[x + dx]);
                    weight += k * (2 - std::abs(dx));
                }
            }
        }
        return weight > 0 ? float(sum / weight) : 0.0f;
    }

    int m_nx, m_ny, m_nz;
    const float *m_voxels;
    int m_across, m_down;
    std::vector<std::unique_ptr<float[]>> m_blocks;
};

// Where a flood starts: the voxels close around the one pointed at that
// are most like each other, the half nearest their middle value. A speck or
// a vessel under the pointer is then not taken for the thing it lies in:
// from one voxel alone, the flood would be shut in by it until the
// tolerance was past what holds the thing together.
std::vector<quint32> typicalVoxels(const Volume &v, const float *voxels, const int at[3], Smoothed &smoothed) {
    const double spacing[3] = {v.sx, v.sy, v.sz};
    const int size[3] = {v.nx, v.ny, v.nz};
    const double finest = std::min({v.sx, v.sy, v.sz});
    // As many voxels along each axis as the reach holds, and at least the
    // neighbour along the axes the scan is fine in: thick slices lie too
    // far apart to say what is around a voxel.
    int reach[3];
    for (int a = 0; a < 3; ++a) {
        const int within = spacing[a] > 0 ? int(std::floor(seedReach / spacing[a])) : 1;
        reach[a] = std::clamp(std::max(within, spacing[a] <= 1.5 * finest ? 1 : 0), 0, 3);
    }
    std::vector<quint32> near;
    std::vector<float> values;
    for (int dz = -reach[2]; dz <= reach[2]; ++dz)
        for (int dy = -reach[1]; dy <= reach[1]; ++dy)
            for (int dx = -reach[0]; dx <= reach[0]; ++dx) {
                const int d[3] = {dx, dy, dz};
                double far = 0;
                bool inside = true;
                for (int a = 0; a < 3; ++a) {
                    far += d[a] * d[a] / ((reach[a] + 0.5) * (reach[a] + 0.5));
                    inside = inside && at[a] + d[a] >= 0 && at[a] + d[a] < size[a];
                }
                const quint32 index = quint32((qsizetype(at[2] + dz) * v.ny + at[1] + dy) * v.nx + at[0] + dx);
                if (!inside || far > 1 || !std::isfinite(voxels[index]))
                    continue;
                near.push_back(index);
                values.push_back(smoothed.at(at[0] + dx, at[1] + dy, at[2] + dz));
            }
    auto median = [](std::vector<float> list) {
        const auto middle = list.begin() + list.size() / 2;
        std::nth_element(list.begin(), middle, list.end());
        return *middle;
    };
    const float centre = median(values);
    std::vector<float> away;
    for (const float value : values)
        away.push_back(std::abs(value - centre));
    const float within = median(away);
    std::vector<quint32> typical;
    for (size_t i = 0; i < near.size(); ++i)
        if (away[i] <= within)
            typical.push_back(near[i]);
    return typical;
}

// Finds the tolerance at which the region is one thing. As the tolerance
// rises, a region gathers what is alike around the seed, holds its size
// while the tolerance is more than the unevenness inside the thing and less
// than the step at its edge, and then breaks into what lies around it. The
// thing is the region that holds its size over the longest run of
// tolerances, and the tolerance for it the largest of that run, just before
// the break. `stopped` says the flood ended with voxels left to take, and
// `starts` how many voxels it started from: they are a region before any
// tolerance, which holds its size without being anything. `grain` is the
// least by which the values around the seed differ, and none where they are
// exactly alike, as in a drawn or a masked scan.
void findAutomatic(scan::Flood *flood, bool stopped, qsizetype starts, double grain) {
    const QVector<float> &cost = flood->cost;
    const qsizetype reached = cost.size();
    const qsizetype fewest = std::max(::fewest, 3 * starts);
    const auto positive = std::upper_bound(cost.cbegin(), cost.cend(), 0.0f);
    if (positive == cost.cend()) {
        // Everything it took is exactly alike, and it was never stopped: all
        // of one thing, walled in by voxels that hold no value.
        if (!stopped && reached >= fewest)
            flood->automatic = 0;
        else
            flood->failure = reached >= fewest ? "unbounded" : "small";
        return;
    }
    // How many voxels each rung of the ladder takes. The rungs are the same
    // whatever the seed, so that two clicks in one thing find it alike.
    // Something exactly flat holds its size over every tolerance below the
    // first step there is, so its ladder starts a run below that. Values
    // that come in steps, as whole numbers do, are smoothed into steps too,
    // and a tolerance of a few of those takes the same voxels as the next by
    // arithmetic, not by anything in the scan: the ladder starts above them,
    // or every patch of quiet tissue would be a thing.
    const double last = std::min(double(cost.constLast()), flood->limit);
    std::vector<double> rungs;
    std::vector<qsizetype> counts;
    qsizetype at = 0;
    double lowest = std::floor(std::log(double(*positive)) / std::log(rung)) - (grain > 0 ? 0 : steady);
    if (grain > 0)
        lowest = std::max(lowest, std::ceil(std::log(grain / 4) / std::log(rung)));
    for (double t = std::pow(rung, lowest); t <= last * rung; t *= rung) {
        while (at < reached && cost[at] <= t)
            ++at;
        rungs.push_back(t);
        counts.push_back(at);
    }
    const qsizetype levels = qsizetype(rungs.size());
    qsizetype best = -1, longest = 0;
    for (qsizetype from = 0, to = 0; from < levels; ++from) {
        if (counts[from] < fewest)
            continue;
        to = std::max(from, to);
        while (to + 1 < levels && counts[to + 1] < leak * counts[from])
            ++to;
        // A run that ends where the flood stopped ends in a break only if
        // the flood took enough for one; where the flood ran out of voxels,
        // nothing is left to break into.
        const bool ended = to + 1 < levels || !stopped || reached >= leak * counts[from];
        if (ended && to - from > longest) {
            longest = to - from;
            best = to;
        }
    }
    if (best >= 0 && longest >= steady)
        flood->automatic = std::min(rungs[best], flood->limit);
    else
        flood->failure = reached < 2 * fewest ? "small" : "unbounded";
}

}

namespace scan {

qsizetype floodLimit(const Volume &v) {
    // A third of the scan is more than any one thing in it, and this many
    // voxels are what can be gone through while a click waits.
    const qsizetype all = qsizetype(v.nx) * v.ny * v.nz;
    return std::max<qsizetype>(1, std::min<qsizetype>(all / 3, 1500000));
}

std::shared_ptr<const Flood> flood(const Volume &v, int x, int y, int z, int time, double mostCost,
                                   qsizetype mostVoxels, const std::atomic_bool *cancel) {
    auto out = std::make_shared<Flood>();
    out->nx = v.nx;
    out->ny = v.ny;
    out->nz = v.nz;
    out->seed[0] = x;
    out->seed[1] = y;
    out->seed[2] = z;
    out->time = time;
    const qsizetype all = qsizetype(v.nx) * v.ny * v.nz;
    if (x < 0 || y < 0 || z < 0 || x >= v.nx || y >= v.ny || z >= v.nz || time < 0 || time >= v.nt
        || all > qsizetype(0xffffffffu) || v.voxels.size() < all * v.nt) {
        out->failure = "outside";
        return out;
    }
    const float *voxels = v.voxels.constData() + qsizetype(time) * all;
    if (!std::isfinite(voxels[(qsizetype(z) * v.ny + y) * v.nx + x])) {
        out->failure = "outside";
        return out;
    }
    Smoothed smoothed(v, voxels);
    const std::vector<quint32> starts = typicalVoxels(v, voxels, out->seed, smoothed);
    const qsizetype most = mostVoxels > 0 ? mostVoxels : floodLimit(v);

    // The voxel that costs least to reach is taken next, so they come out in
    // the order of their costs. A voxel no more unlike the one it is reached
    // from than the way there already cost is reached as cheaply as anything
    // can be now: it is taken for good and waits in a plain list. The rest
    // wait in order, perhaps several times over, and only the cheapest way
    // to each counts.
    struct Reached {
        float cost;
        quint32 at;
        bool operator>(const Reached &other) const { return cost > other.cost; }
    };
    std::priority_queue<Reached, std::vector<Reached>, std::greater<Reached>> dearer;
    std::vector<quint32> same;
    std::vector<quint64> taken(size_t(all + 63) / 64, 0);
    auto isTaken = [&](quint32 at) { return (taken[at >> 6] >> (at & 63)) & 1; };
    auto take = [&](quint32 at) { taken[at >> 6] |= quint64(1) << (at & 63); };
    for (const quint32 start : starts) {
        take(start);
        same.push_back(start);
    }
    float cost = 0;
    const quint32 row = quint32(v.nx), slab = quint32(v.nx) * quint32(v.ny);
    bool stopped = false;
    while (true) {
        while (same.empty() && !dearer.empty() && isTaken(dearer.top().at))
            dearer.pop();
        if (same.empty() && dearer.empty())
            break;
        const float next = same.empty() ? dearer.top().cost : cost;
        if ((mostCost >= 0 && next > mostCost) || out->order.size() >= most) {
            // The region of any tolerance below the next voxel's cost is
            // whole; of that cost itself it may not be.
            stopped = true;
            out->limit = std::nextafter(next, -1.0f);
            break;
        }
        quint32 at;
        if (!same.empty()) {
            at = same.back();
            same.pop_back();
        } else {
            at = dearer.top().at;
            dearer.pop();
            take(at);
            cost = next;
        }
        out->order.append(at);
        out->cost.append(cost);
        if (cancel && (out->order.size() & 4095) == 0 && cancel->load())
            return out;
        const int ax = int(at % row), ay = int(at / row % quint32(v.ny)), az = int(at / slab);
        const float value = smoothed.at(ax, ay, az);
        auto reach = [&](quint32 to, int tx, int ty, int tz) {
            // What holds no value is no part of anything.
            if (isTaken(to) || !std::isfinite(voxels[to]))
                return;
            const float step = std::abs(smoothed.at(tx, ty, tz) - value);
            if (step <= cost) {
                take(to);
                same.push_back(to);
            } else {
                dearer.push({step, to});
            }
        };
        if (ax > 0)
            reach(at - 1, ax - 1, ay, az);
        if (ax + 1 < v.nx)
            reach(at + 1, ax + 1, ay, az);
        if (ay > 0)
            reach(at - row, ax, ay - 1, az);
        if (ay + 1 < v.ny)
            reach(at + row, ax, ay + 1, az);
        if (az > 0)
            reach(at - slab, ax, ay, az - 1);
        if (az + 1 < v.nz)
            reach(at + slab, ax, ay, az + 1);
    }
    if (!stopped)
        out->limit = mostCost >= 0 ? mostCost : INFINITY;
    if (mostCost < 0) {
        // The least difference between the values beside the seed.
        std::vector<float> beside;
        for (int dz = -1; dz <= 1; ++dz)
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const int bx = x + dx, by = y + dy, bz = z + dz;
                    if (bx < 0 || by < 0 || bz < 0 || bx >= v.nx || by >= v.ny || bz >= v.nz)
                        continue;
                    const float value = voxels[(qsizetype(bz) * v.ny + by) * v.nx + bx];
                    if (std::isfinite(value))
                        beside.push_back(value);
                }
        std::sort(beside.begin(), beside.end());
        double grain = 0;
        for (size_t i = 1; i < beside.size(); ++i)
            if (beside[i] > beside[i - 1] && (grain == 0 || beside[i] - beside[i - 1] < grain))
                grain = double(beside[i]) - beside[i - 1];
        findAutomatic(out.get(), stopped, qsizetype(starts.size()), grain);
    }
    return out;
}

std::shared_ptr<const Grown> grownAt(const Volume &v, const Flood &flood, double tolerance) {
    auto out = std::make_shared<Grown>();
    out->nx = flood.nx;
    out->ny = flood.ny;
    out->nz = flood.nz;
    std::copy_n(flood.seed, 3, out->seed);
    out->time = flood.time;
    out->tolerance = std::clamp(tolerance, 0.0, std::max(0.0, flood.limit));
    out->millimeters = v.sized[0] && v.sized[1] && v.sized[2];
    const qsizetype all = qsizetype(v.nx) * v.ny * v.nz;
    if (flood.order.isEmpty() || v.nx != flood.nx || v.ny != flood.ny || v.nz != flood.nz || flood.time >= v.nt
        || v.voxels.size() < all * v.nt)
        return out;
    const qsizetype taken = std::upper_bound(flood.cost.cbegin(), flood.cost.cend(), float(out->tolerance)) - flood.cost.cbegin();
    const float *voxels = v.voxels.constData() + qsizetype(flood.time) * all;

    const quint32 row = quint32(flood.nx), slab = quint32(flood.nx) * quint32(flood.ny);
    const int size[3] = {flood.nx, flood.ny, flood.nz};
    int low[3] = {flood.nx, flood.ny, flood.nz}, high[3] = {-1, -1, -1};
    for (qsizetype i = 0; i < taken; ++i) {
        const quint32 at = flood.order[i];
        const int p[3] = {int(at % row), int(at / row % quint32(flood.ny)), int(at / slab)};
        for (int a = 0; a < 3; ++a) {
            low[a] = std::min(low[a], p[a]);
            high[a] = std::max(high[a], p[a]);
        }
    }
    // Worked out in a box two voxels wider all round: one for the rim the
    // region gains below, and one that stays outside it, so that what is
    // outside the region is in one piece around it.
    const int margin = 2;
    const int wide = high[0] - low[0] + 1 + 2 * margin, tall = high[1] - low[1] + 1 + 2 * margin,
              deep = high[2] - low[2] + 1 + 2 * margin;
    const qsizetype line = wide, sheet = qsizetype(wide) * tall;
    enum : quint8 { Unknown, Inside, Rim, Outside };
    QVector<quint8> box(sheet * deep, Unknown);
    auto cell = [&](int x, int y, int z) { return (z - low[2] + margin) * sheet + (y - low[1] + margin) * line + x - low[0] + margin; };
    for (qsizetype i = 0; i < taken; ++i) {
        const quint32 at = flood.order[i];
        box[cell(int(at % row), int(at / row % quint32(flood.ny)), int(at / slab))] = Inside;
    }

    // The flood stops a voxel short of an edge: smoothing spreads the edge
    // into the voxels on either side, so the last voxel of the thing is
    // already a step away from the one before it. It is still the thing's
    // own in the scan as it is, so a voxel beside the region joins it where
    // its value is, within the scan's noise, what the region holds there.
    Smoothed smoothed(v, voxels);
    std::vector<float> noise;
    for (qsizetype i = 0, stride = std::max<qsizetype>(1, taken / 4096); i < taken; i += stride)
        noise.push_back(std::abs(voxels[flood.order[i]] - smoothed.at(flood.order[i])));
    const auto middle = noise.begin() + noise.size() / 2;
    std::nth_element(noise.begin(), middle, noise.end());
    // A normal spread's median distance from its middle is this much below
    // its standard deviation, and smoothing took a tenth of it besides.
    const double allowed = rimNoise * 1.4826 * 1.1 * double(*middle);
    std::vector<qsizetype> rim;
    for (qsizetype i = 0; i < taken; ++i) {
        const quint32 at = flood.order[i];
        const int p[3] = {int(at % row), int(at / row % quint32(flood.ny)), int(at / slab)};
        for (int dz = -1; dz <= 1; ++dz)
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const int x = p[0] + dx, y = p[1] + dy, z = p[2] + dz;
                    const qsizetype beside = cell(x, y, z);
                    if (box[beside] != Unknown || x < 0 || y < 0 || z < 0 || x >= size[0] || y >= size[1] || z >= size[2])
                        continue;
                    // Looked at once, whatever comes of it.
                    box[beside] = Outside;
                    const float value = voxels[(qsizetype(z) * size[1] + y) * size[0] + x];
                    if (!std::isfinite(value))
                        continue;
                    // What the region holds around it: the smoothed value of
                    // its voxels that touch this one.
                    double sum = 0;
                    int touching = 0;
                    for (int ez = -1; ez <= 1; ++ez)
                        for (int ey = -1; ey <= 1; ++ey)
                            for (int ex = -1; ex <= 1; ++ex)
                                if (box[cell(x + ex, y + ey, z + ez)] == Inside) {
                                    sum += smoothed.at(x + ex, y + ey, z + ez);
                                    ++touching;
                                }
                    const double held = sum / touching;
                    if (std::abs(value - held) <= allowed + 1e-4 * (std::abs(held) + 1))
                        rim.push_back(beside);
                }
    }
    for (qsizetype i = 0; i < box.size(); ++i)
        if (box[i] == Outside)
            box[i] = Unknown;
    for (const qsizetype at : rim)
        box[at] = Rim;

    // Whatever can't be reached from the corner without crossing the region
    // is enclosed by it.
    std::vector<qsizetype> open{0};
    box[0] = Outside;
    while (!open.empty()) {
        const qsizetype at = open.back();
        open.pop_back();
        const int x = int(at % line), y = int(at / line % tall), z = int(at / sheet);
        auto reach = [&](qsizetype next) {
            if (box[next] != Unknown)
                return;
            box[next] = Outside;
            open.push_back(next);
        };
        if (x > 0)
            reach(at - 1);
        if (x + 1 < wide)
            reach(at + 1);
        if (y > 0)
            reach(at - line);
        if (y + 1 < tall)
            reach(at + line);
        if (z > 0)
            reach(at - sheet);
        if (z + 1 < deep)
            reach(at + sheet);
    }
    // The rim may have widened the region by a voxel on any side.
    int first[3] = {wide, tall, deep}, last[3] = {-1, -1, -1};
    for (int z = 0; z < deep; ++z)
        for (int y = 0; y < tall; ++y)
            for (int x = 0; x < wide; ++x)
                if (box[z * sheet + y * line + x] != Outside) {
                    const int p[3] = {x, y, z};
                    for (int a = 0; a < 3; ++a) {
                        first[a] = std::min(first[a], p[a]);
                        last[a] = std::max(last[a], p[a]);
                    }
                }
    for (int a = 0; a < 3; ++a) {
        out->from[a] = low[a] - margin + first[a];
        out->size[a] = last[a] - first[a] + 1;
    }
    out->mask.resize(qsizetype(out->size[0]) * out->size[1] * out->size[2]);
    quint8 *to = out->mask.data();
    for (int z = first[2]; z <= last[2]; ++z)
        for (int y = first[1]; y <= last[1]; ++y) {
            const quint8 *in = box.constData() + z * sheet + y * line + first[0];
            for (int x = 0; x < out->size[0]; ++x, ++to) {
                *to = in[x] != Outside;
                out->count += *to;
            }
        }
    out->volume = out->millimeters ? out->count * v.sx * v.sy * v.sz : double(out->count);
    return out;
}

std::shared_ptr<const Grown> grow(const Volume &volume, int x, int y, int z, int time, double tolerance,
                                  const std::atomic_bool *cancel) {
    const auto found = flood(volume, x, y, z, time, std::max(0.0, tolerance), 0, cancel);
    if (cancel && cancel->load())
        return std::make_shared<Grown>();
    return grownAt(volume, *found, tolerance);
}

RegionStats grownStats(const Volume &v, const Grown &grown, int time) {
    RegionStats stats;
    if (grown.mask.isEmpty() || v.nx != grown.nx || v.ny != grown.ny || v.nz != grown.nz || time < 0 || time >= v.nt)
        return stats;
    const float *voxels = v.voxels.constData() + qsizetype(time) * v.nx * v.ny * v.nz;
    const quint8 *in = grown.mask.constData();
    // Welford's running mean and spread, as for an ellipse.
    double mean = 0, spread = 0;
    double lowest = INFINITY, highest = -INFINITY;
    for (int z = 0; z < grown.size[2]; ++z)
        for (int y = 0; y < grown.size[1]; ++y) {
            const float *line = voxels + (qsizetype(z + grown.from[2]) * v.ny + y + grown.from[1]) * v.nx + grown.from[0];
            for (int x = 0; x < grown.size[0]; ++x, ++in) {
                if (!*in || !std::isfinite(line[x]))
                    continue;
                const double value = line[x];
                ++stats.count;
                const double delta = value - mean;
                mean += delta / stats.count;
                spread += delta * (value - mean);
                lowest = std::min(lowest, value);
                highest = std::max(highest, value);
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

Section section(const Grown &g, int plane, int slice) {
    Section out;
    // The axis the plane cuts across, and those that run across and down it.
    const int cut = plane == 0 ? 2 : plane == 1 ? 1 : 0;
    const int across = plane == 2 ? 1 : 0, down = plane == 0 ? 1 : 2;
    if (g.mask.isEmpty() || plane < 0 || plane > 2 || slice < g.from[cut] || slice >= g.from[cut] + g.size[cut])
        return out;
    out.seeded = slice == g.seed[cut];
    const qsizetype step[3] = {1, g.size[0], qsizetype(g.size[0]) * g.size[1]};
    const quint8 *start = g.mask.constData() + (slice - g.from[cut]) * step[cut];
    // The box around what is inside on this slice, which may be far smaller
    // than the region's own.
    int left = g.size[across], right = -1, top = g.size[down], bottom = -1;
    for (int d = 0; d < g.size[down]; ++d)
        for (int a = 0; a < g.size[across]; ++a)
            if (start[a * step[across] + d * step[down]]) {
                left = std::min(left, a);
                right = std::max(right, a);
                top = std::min(top, d);
                bottom = std::max(bottom, d);
            }
    if (right < 0)
        return out;
    out.width = right - left + 1;
    out.height = bottom - top + 1;
    out.mask.resize(qsizetype(out.width) * out.height);
    // The head is at the top of a coronal or sagittal slice, so z runs up.
    const bool turned = plane != 0;
    for (int r = 0; r < out.height; ++r) {
        const int d = turned ? bottom - r : top + r;
        for (int c = 0; c < out.width; ++c)
            out.mask[qsizetype(r) * out.width + c] = start[(left + c) * step[across] + d * step[down]];
    }
    out.left = g.from[across] + left;
    const int size[3] = {g.nx, g.ny, g.nz};
    out.top = turned ? size[2] - 1 - (g.from[2] + bottom) : g.from[1] + top;
    return out;
}

}
