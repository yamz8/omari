#pragma once

#include <QColor>
#include <QImage>
#include <QList>
#include <QPointF>
#include <QSize>
#include <QString>
#include <QVector>

#include <array>
#include <atomic>
#include <memory>

#include "volume.h"

namespace scan {

// How a scan is looked at in 3D: from where, how it is drawn, and on what.
struct View3D {
    // The picture's size in pixels.
    QSize size{640, 640};
    // Where the eye is, in degrees around the scan's middle: at azimuth 0 it
    // faces the patient, and a larger one takes it round to the patient's
    // left; elevation lifts it towards the head. The head stays upright.
    double azimuth = 35, elevation = 15;
    // 1 fits the whole scan in the picture.
    double zoom = 1;
    // Whether the part between the eye and the point is taken away: the
    // octant bounded by the three planes through the point, on the eye's
    // side of each. The faces left show the scan's own values in gray.
    bool cut = true;
    // Whether the surface is a faint shell rather than solid, so that what
    // is marked inside shows.
    bool glass = false;
    // The point the cut goes through, a voxel of the scan.
    double point[3] = {0, 0, 0};
    // The range of values the cut faces show, as renderSlice takes it.
    double level = 0.5, width = 1;
    QColor background = Qt::black;
    // What is marked is drawn in this color.
    QColor highlight = QColor("#ffd60a");
    // Whether edges are drawn again more finely: for a picture that stays,
    // not for one of many while the view turns.
    bool smooth = true;
};

// Which way the patient's axes run in a picture, each as a unit vector: how
// far along the picture's right, its top, and towards the eye a step to the
// patient's left, back and head goes.
struct Compass {
    std::array<double, 3> left, back, head;
};
Compass compass(double azimuth, double elevation);

// Voxels to draw in the highlight color: a box of the scan's grid, by its
// first voxel and its size, and a byte for each voxel of the box, x fastest,
// nonzero where marked. As scan::Grown keeps a region.
struct MarkBox {
    int from[3] = {0, 0, 0};
    int size[3] = {0, 0, 0};
    QVector<quint8> mask;
};
// They made ready for drawing.
class Marked;

// One volume of a scan made ready for drawing in 3D, once: its surface, the
// edge of the patient against the air, smoothed so that noise doesn't show
// as a rough skin, with what a ray needs to find it quickly. It keeps the
// scan, whose own values the cut faces show.
class Solid {
public:
    // Safe off the GUI thread; it hands parts of its work to the global
    // thread pool and waits for them, so it must not run on that pool.
    // A scan of more voxels than `mostCells` is drawn from a coarser grid
    // (see render3d.cpp); the default is what a ray gets through in time.
    // Told to stop through `cancel`, it gives up soon, and what it returns
    // has the problem "stopped" and is of no use.
    static std::shared_ptr<const Solid> prepare(std::shared_ptr<const Volume> volume, int time = 0, qint64 mostCells = 24000000,
                                                const std::atomic_bool *cancel = nullptr);
    ~Solid();

    // Why there is nothing to draw: "thin" for a scan of fewer than 8 voxels
    // along an axis, "empty" for one with no patient to tell from the air,
    // "stopped" for one whose making ready was told to stop. Empty when
    // there is a picture.
    QString problem() const;
    const Volume &volume() const;

    // The voxels of the boxes made ready for drawing, each box by itself:
    // what it takes is by the size of each, not of the scan, however far
    // apart they lie. Null where no box of them lies in the scan with a
    // voxel marked.
    std::shared_ptr<const Marked> mark(const QList<MarkBox> &boxes) const;
    // The same for the voxels of `mask` (the scan's grid, x fastest, nonzero
    // inside), as one box around them all. Null for a mask of another size
    // or with nothing in it.
    std::shared_ptr<const Marked> mark(const std::shared_ptr<const QVector<quint8>> &mask) const;

    // The picture. Rows are drawn across the global thread pool, as prepare
    // does. Told to stop through `cancel`, it returns a null image soon.
    QImage render(const View3D &view, const Marked *marked = nullptr, const std::atomic_bool *cancel = nullptr) const;

    // Where a voxel of the scan falls in the picture, in its pixels.
    QPointF project(const View3D &view, double x, double y, double z) const;

private:
    Solid();
    struct Data;
    std::unique_ptr<Data> d;
};

}
