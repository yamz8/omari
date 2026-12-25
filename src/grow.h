#pragma once

#include <QString>
#include <QVector>

#include <atomic>
#include <memory>

#include "volume.h"

// Measuring a whole thing rather than a slice of it: from one voxel inside,
// a region is grown through its neighbours for as long as each is like the
// one before, and its volume is the voxels it took. Everything here works in
// the turned grid and knows nothing of the window.
namespace scan {

// What spreading out from a voxel found: every voxel it reached, in the
// order it reached them, each with what it cost to reach. Going from a voxel
// to one beside it costs the step between their values, in the scan lightly
// smoothed so that noise is no step; reaching a voxel costs the largest step
// on the way to it, along the way that keeps that smallest. So the voxels
// that cost no more than a tolerance are those joined to the seed without
// crossing an edge stronger than it: the first so many of the list. One
// flood answers for every tolerance up to `limit`.
//
// Steps between neighbours, not distance from the seed's own value, since a
// thing in a scan is seldom one value throughout: a tumor shades across by
// more than the difference between it and the gray matter beside it, and is
// still told from it by the edge between them.
struct Flood {
    int nx = 0, ny = 0, nz = 0;
    // The voxel that was pointed at. The flood starts from the voxels
    // closest around it that are alike, which all cost nothing.
    int seed[3] = {0, 0, 0};
    int time = 0;
    // Voxels as places in one volume, x fastest, and their costs, which
    // never fall along the list.
    QVector<quint32> order;
    QVector<float> cost;
    // The largest tolerance the flood knows the whole region of: it stopped
    // there, at the most voxels it would take or the cost it was told to.
    // Below 0 where it was stopped among voxels that cost nothing, as in a
    // scan whose background is one value throughout: it then knows the
    // whole region of no tolerance at all, and the voxels it took are only
    // the ones it happened to come to first.
    double limit = 0;
    // Whether it stopped at the most voxels it would take, with more left
    // that it would have taken.
    bool capped = false;
    // The tolerance at which the region is itself rather than a part of it
    // or it and what lies around; below 0 when none is. `failure` then says
    // why, as a code:
    //   outside     the seed isn't a voxel of the scan, or holds no value
    //   small       nothing alike around the seed but a few voxels
    //   unbounded   whatever is there runs on into what surrounds it
    double automatic = -1;
    QString failure;
};

// The most voxels a flood takes: beyond it, it is no longer one thing in
// the scan that is being measured.
qsizetype floodLimit(const Volume &volume);

// Spreads out from a voxel of volume `time`, six neighbours at a time. It
// stops after `mostVoxels` (floodLimit when 0), or once everything left
// costs more than `mostCost`, which a caller that knows the tolerance gives
// to be done sooner; `automatic` is only looked for without it. `cancel`,
// when given and set, stops it early, and what it returns is then of no use.
std::shared_ptr<const Flood> flood(const Volume &volume, int x, int y, int z, int time, double mostCost = -1,
                                   qsizetype mostVoxels = 0, const std::atomic_bool *cancel = nullptr);

// The region of a flood at one tolerance: the voxels that cost no more, the
// voxels within two of them that are more like them than like what lies
// beyond (the flood stops short of an edge, see grow.cpp), and what all
// those wholly enclose, since a vessel or a speck inside a thing is part of
// its volume. Kept as a box of the grid and a byte per voxel of the box.
//
// Its volume is an estimate. A voxel on the edge of a thing holds part of it
// and counts whole or not at all, by which it holds more of; over an edge
// these even out, to within a tenth or so for something a few voxels across
// and closer for something larger, in a clean scan and a noisy one alike.
struct Grown {
    int nx = 0, ny = 0, nz = 0;
    int seed[3] = {0, 0, 0};
    int time = 0;
    double tolerance = 0;
    // The first voxel of the box along x, y and z, and how many it holds.
    int from[3] = {0, 0, 0};
    int size[3] = {0, 0, 0};
    // size[0] * size[1] * size[2] bytes, x fastest, nonzero inside.
    QVector<quint8> mask;
    qsizetype count = 0;
    // In cubic millimeters, or in voxels where the file doesn't give the
    // voxel's size along every axis.
    double volume = 0;
    bool millimeters = true;
    // Sixteen hex digits made of the region's voxels: the same for the same
    // voxels, and as good as never for others. Kept with a saved volume, so
    // that one grown again from a scan that has changed, or by an Omari that
    // grows otherwise, is known for another region than the one saved.
    // Empty for no voxels.
    QString shape;
    // Whether more was asked for than a flood takes. The region is then the
    // one of `tolerance`, which is less than was asked; or, where the flood
    // knows the whole region of no tolerance (see Flood::limit), no voxels
    // at all, rather than a part of something passed off as it.
    bool capped = false;

    bool holds(int x, int y, int z) const {
        x -= from[0];
        y -= from[1];
        z -= from[2];
        return x >= 0 && y >= 0 && z >= 0 && x < size[0] && y < size[1] && z < size[2]
               && mask[(qsizetype(z) * size[1] + y) * size[0] + x];
    }
};
// A tolerance beyond the flood's limit gives the region at the limit, and
// says so in `capped` where the flood stopped for being full.
std::shared_ptr<const Grown> grownAt(const Volume &volume, const Flood &flood, double tolerance);
// The same without a flood to ask: from the seed, in volume `time`. Told to
// stop through `cancel`, it gives up early, and what it returns is no region.
std::shared_ptr<const Grown> grow(const Volume &volume, int x, int y, int z, int time, double tolerance,
                                  const std::atomic_bool *cancel = nullptr);

// What the voxels of a region hold in volume `time` of a scan on the same
// grid: the one it was grown in, another volume of it, or a second scan.
// The area is left at 0.
RegionStats grownStats(const Volume &values, const Grown &grown, int time);

// Where a region crosses one slice of a plane, in the slice's pixels as
// renderSlice lays them out: the box around it there and a byte per pixel
// of the box, nonzero inside. Empty, with no width, where it doesn't cross.
struct Section {
    int left = 0, top = 0, width = 0, height = 0;
    QVector<quint8> mask;
    // Whether the slice is the one through the seed.
    bool seeded = false;
};
Section section(const Grown &grown, int plane, int slice);

}
