#include "measurements.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QtConcurrent>

#include <algorithm>
#include <cmath>

#include "backend.h"
#include "picture.h"

namespace {

const char *kindNames[] = {"ruler", "angle", "region", "volume"};
const char *planeNames[] = {"axial", "coronal", "sagittal"};

// A point from QML: a point value, or anything with x and y.
QPointF toPoint(const QVariant &value) {
    if (value.canConvert<QPointF>())
        return value.toPointF();
    const QVariantMap map = value.toMap();
    return {map.value("x").toDouble(), map.value("y").toDouble()};
}

QPointF boundedPoint(QPointF point, const QRectF &bounds) {
    return {std::clamp(point.x(), bounds.left(), bounds.right()),
            std::clamp(point.y(), bounds.top(), bounds.bottom())};
}

// A region's corner by number, going round its bounding box from the first
// point: 0 is the first point, 2 the second, 1 and 3 the other two.
QPointF corner(const QList<QPointF> &points, int which) {
    const QPointF &a = points[0], &b = points[1];
    switch (which) {
    case 0: return a;
    case 1: return {b.x(), a.y()};
    case 2: return b;
    default: return {a.x(), b.y()};
    }
}

QVariantList variants(const QList<QPointF> &points) {
    QVariantList list;
    for (const QPointF &point : points)
        list << point;
    return list;
}

// More steps back than anyone takes, and few enough to weigh nothing.
constexpr int maxSteps = 200;

// A number for a spreadsheet: C-locale, with as many digits as it has.
QString cell(double value) {
    return QString::number(value, 'g', 10);
}

}

Measurements::Measurements(Backend *backend) : QObject(backend), m_backend(backend) {
    m_pool.setMaxThreadCount(1);
    m_savedPool.setMaxThreadCount(1);
    connect(this, &Measurements::changed, this, &Measurements::noteGrown);
    // The file beside the scan can be written by something else while the
    // scan is open, as by the measure command: the window follows it.
    m_look.setSingleShot(true);
    m_look.setInterval(120);
    connect(&m_look, &QTimer::timeout, this, &Measurements::lookAgain);
    connect(&m_watch, &QFileSystemWatcher::directoryChanged, &m_look, qOverload<>(&QTimer::start));
    connect(&m_watch, &QFileSystemWatcher::fileChanged, &m_look, qOverload<>(&QTimer::start));
    // A measurement is of the scan it was drawn on, so another scan or series
    // starts with those saved beside it, or without any.
    connect(backend, &Backend::scanChanged, this, &Measurements::reload);
    // A region shows what the volume on screen holds, so it follows [ and ].
    connect(backend, &Backend::viewChanged, this, [this] {
        dropStrayAngle();
        if (m_backend->volume() == m_time)
            return;
        m_time = m_backend->volume();
        recomputeRegions();
    });
    // A second scan opened, replaced or closed changes what a region holds
    // in it.
    connect(backend, &Backend::secondChanged, this, &Measurements::recomputeRegions);
    connect(backend, &Backend::pointChanged, this, &Measurements::dropStrayAngle);
    // The panes the angle was being placed in are gone.
    // So is the pane a press was growing a volume in, which will never say
    // that the press ended.
    connect(backend, &Backend::layoutChanged, this, [this] {
        if (m_unfinished >= 0)
            cancel();
        growEnd();
    });
}

Measurements::~Measurements() {
    // The pool waits for a flood still running, which then stops at once.
    if (m_growCancel)
        m_growCancel->store(true);
    if (m_savedCancel)
        m_savedCancel->store(true);
}

void Measurements::recomputeRegions() {
    bool regions = false;
    for (Measurement &m : m_list) {
        if (m.kind == Kind::Region || m.kind == Kind::Volume) {
            compute(m);
            regions = true;
        }
    }
    if (regions)
        emit changed();
}

void Measurements::dropStrayAngle() {
    if (m_unfinished < 0)
        return;
    const Measurement &m = m_list[m_unfinished];
    if (!m_backend->shows(m.plane) || m_backend->m_slice[m.plane] != m.slice)
        cancel();
}

QSizeF Measurements::pixelSize(int plane) const {
    return m_backend->m_volume ? scan::pixelSize(*m_backend->m_volume, plane) : QSizeF(1, 1);
}

void Measurements::compute(Measurement &m) const {
    m.length = m.degrees = 0;
    m.stats = m.second = {};
    if (!m_backend->m_volume)
        return;
    const Volume &v = *m_backend->m_volume;
    const QList<QPointF> &p = m.points;
    switch (m.kind) {
    case Kind::Ruler:
        m.length = scan::distance(v, m.plane, p[0], p[1]);
        break;
    case Kind::Angle:
        m.degrees = scan::angle(v, m.plane, p[0], p[1], p[2]);
        break;
    case Kind::Region: {
        const QPointF center = (p[0] + p[1]) / 2;
        const double across = std::abs(p[1].x() - p[0].x()) / 2, down = std::abs(p[1].y() - p[0].y()) / 2;
        m.stats = scan::ellipseStats(v, m.plane, m.slice, m_time, center.x(), center.y(), across, down);
        // The second is on the first's grid, so the same pixels are the same
        // place in it; it has one volume.
        if (const Volume *second = m_backend->second())
            m.second = scan::ellipseStats(*second, m.plane, m.slice, 0, center.x(), center.y(), across, down);
        break;
    }
    case Kind::Volume:
        // The region is of the volume it was grown in, and stays; what it
        // holds is of the volume that shows, as an ellipse's numbers are.
        // One still awaited holds nothing yet.
        m.stats = scan::grownStats(v, *m.grown, m_time);
        if (const Volume *second = m_backend->second())
            m.second = scan::grownStats(*second, *m.grown, 0);
        break;
    }
}

QVariantMap Measurements::map(int index) const {
    const Measurement &m = m_list[index];
    QVariantMap out{{"index", index},
                    {"kind", kindNames[int(m.kind)]},
                    {"plane", m.plane},
                    {"slice", m.slice},
                    {"volume", m_time},
                    {"points", variants(m.points)},
                    {"millimeters", !m_backend->m_volume || scan::inMillimeters(*m_backend->m_volume, m.plane)},
                    {"note", m.note},
                    {"selected", index == m_selected}};
    switch (m.kind) {
    case Kind::Ruler:
        out["handles"] = out["points"];
        out["length"] = m.length;
        break;
    case Kind::Angle:
        out["handles"] = out["points"];
        out["degrees"] = m.degrees;
        break;
    case Kind::Region:
        out["handles"] = variants({corner(m.points, 0), corner(m.points, 1), corner(m.points, 2), corner(m.points, 3)});
        out["mean"] = m.stats.mean;
        out["sd"] = m.stats.sd;
        out["min"] = m.stats.min;
        out["max"] = m.stats.max;
        out["count"] = m.stats.count;
        out["area"] = m.stats.area;
        if (m_backend->second())
            out["second"] = QVariantMap{{"mean", m.second.mean}, {"sd", m.second.sd}, {"min", m.second.min},
                                        {"max", m.second.max}, {"count", m.second.count}};
        break;
    case Kind::Volume: {
        const scan::Grown &g = *m.grown;
        out["handles"] = QVariantList();
        out["millimeters"] = g.millimeters;
        out["mean"] = m.stats.mean;
        out["sd"] = m.stats.sd;
        out["min"] = m.stats.min;
        out["max"] = m.stats.max;
        out["count"] = g.count;
        out["size"] = g.volume;
        out["seed"] = QVariantList{m.seed[0], m.seed[1], m.seed[2]};
        out["tolerance"] = m.tolerance;
        // Axial slices run along z, coronal along y, sagittal along x.
        QVariantList spans;
        for (int axis = 2; axis >= 0; --axis)
            spans << QVariant(QVariantList{g.from[axis], g.from[axis] + g.size[axis] - 1});
        out["spans"] = spans;
        if (m.awaited)
            out["pending"] = true;
        if (m_backend->second())
            out["second"] = QVariantMap{{"mean", m.second.mean}, {"sd", m.second.sd}, {"min", m.second.min},
                                        {"max", m.second.max}, {"count", m.second.count}};
        break;
    }
    }
    return out;
}

QVariantList Measurements::items() const {
    QVariantList list;
    for (int i = 0; i < m_list.size(); ++i)
        list << map(i);
    return list;
}

QVariantMap Measurements::current() const {
    return m_selected >= 0 ? map(m_selected) : QVariantMap();
}

QVariantList Measurements::on(int plane, int slice) const {
    QVariantList list;
    for (int i = 0; i < m_list.size(); ++i) {
        if (m_list[i].kind == Kind::Volume) {
            const QVariantMap crossing = cut(i, plane, slice);
            if (crossing.isEmpty())
                continue;
            QVariantMap volume = map(i);
            volume.insert(crossing);
            list << volume;
        } else if (m_list[i].plane == plane && m_list[i].slice == slice) {
            list << map(i);
        }
    }
    return list;
}

QVariantMap Measurements::cut(int index, int plane, int slice) const {
    if (index < 0 || index >= m_list.size() || m_list[index].kind != Kind::Volume || plane < 0 || plane > 2)
        return {};
    return drawnSection(*m_list[index].grown, plane, slice);
}

void Measurements::noteGrown() {
    // A press changes its volume at every step of a drag: whoever shows
    // the regions waits for the press to be over.
    if (growing())
        return;
    QList<std::shared_ptr<const scan::Grown>> grown;
    for (const Measurement &m : std::as_const(m_list))
        if (m.kind == Kind::Volume && !m.awaited)
            grown << m.grown;
    // A region is never changed once made, so the same regions are the same
    // voxels.
    if (grown == m_masked)
        return;
    m_masked = grown;
    emit grownChanged();
}

void Measurements::grow(int plane, int slice, QPointF at, bool onSecond) {
    dropGrowing();
    if (!m_backend->m_volume || plane < 0 || plane > 2)
        return;
    // What is under the pointer there is the second scan, and a region grown
    // in the first from that voxel would be of something the user isn't
    // looking at. One grown in the second couldn't be kept: the file lies
    // beside the first, and is read when the second may not be open.
    if (m_backend->second() && (onSecond || m_backend->compareMode() == 2)) {
        emit growFailed("second");
        return;
    }
    const Volume &v = *m_backend->m_volume;
    const int column = int(std::floor(at.x())), row = int(std::floor(at.y()));
    // As PlaneView lays a slice out: z runs up a coronal or sagittal one.
    const int x = plane == 2 ? slice : column;
    const int y = plane == 0 ? row : plane == 1 ? slice : column;
    const int z = plane == 0 ? slice : v.nz - 1 - row;
    if (x < 0 || y < 0 || z < 0 || x >= v.nx || y >= v.ny || z >= v.nz)
        return;
    // The other planes cut through what is being measured, so that it shows
    // in all three.
    const int to[3] = {z, y, x};
    m_backend->moveTo(to);
    // A new measurement leaves an unfinished angle as it is.
    m_unfinished = -1;
    settle();
    m_growPlane = plane;
    m_growSlice = slice;
    m_held = true;
    m_reach = -1;
    m_cappedSaid = false;
    m_growCancel = std::make_shared<std::atomic_bool>(false);
    auto *watcher = new QFutureWatcher<std::shared_ptr<const scan::Flood>>(this);
    m_growWatcher = watcher;
    const std::shared_ptr<const Volume> volume = m_backend->m_volume;
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, volume] {
        watcher->deleteLater();
        // Only the newest press is answered, and only on the scan it was
        // made on.
        if (watcher != m_growWatcher)
            return;
        m_growWatcher = nullptr;
        if (volume != m_backend->m_volume) {
            dropGrowing();
            return;
        }
        m_flood = watcher->result();
        showGrown();
        if (!m_held && !m_shapeWatcher)
            finishGrowing();
    });
    watcher->setFuture(QtConcurrent::run(&m_pool, [volume, x, y, z, time = m_time, cancel = m_growCancel] {
        return scan::flood(*volume, x, y, z, time, -1, 0, cancel.get());
    }));
    emit growingChanged();
}

void Measurements::growTo(double distance) {
    if (!m_held || !(distance >= 0))
        return;
    m_reach = distance;
    showGrown();
}

void Measurements::growEnd() {
    if (!m_held)
        return;
    m_held = false;
    // A flood still running answers when it is done, and so does a region
    // still being put together.
    if (!m_growWatcher && !m_shapeWatcher)
        finishGrowing();
}

double Measurements::askedTolerance(bool *beyond) const {
    if (beyond)
        *beyond = false;
    if (!m_flood || !m_backend->m_volume || m_flood->order.isEmpty())
        return -1;
    double tolerance = m_flood->automatic;
    if (m_reach >= 0) {
        // Dragged, the tolerance is in proportion to how far: the worked-out
        // one at growReach, or where none was found, the one that takes half
        // of what the flood reached.
        double reference = m_flood->automatic;
        if (!(reference > 0))
            reference = m_flood->cost[m_flood->cost.size() / 2];
        if (!(reference > 0))
            reference = 1;
        tolerance = reference * m_reach / growReach;
    }
    // Nothing stands out, and nothing was asked for by hand; or the flood
    // was stopped among voxels that are all one value, and has no region
    // to give at any tolerance (see Flood::limit).
    if (tolerance < 0 || m_flood->limit < 0)
        return -1;
    // As the region has it: no more than the flood answers for.
    if (beyond)
        *beyond = m_flood->capped && tolerance > m_flood->limit;
    // And as the float it is held against the scan as, so that a region
    // made for it is known for the one asked for.
    return double(float(std::clamp(tolerance, 0.0, std::max(0.0, m_flood->limit))));
}

void Measurements::showGrown() {
    bool beyond = false;
    const double tolerance = askedTolerance(&beyond);
    // More is asked for than a flood takes: the region stays the largest
    // there is, which is said once for a press.
    if (beyond && !m_cappedSaid) {
        m_cappedSaid = true;
        emit growCapped();
    }
    if (tolerance < 0 || (m_grownIndex >= 0 && m_list.at(m_grownIndex).tolerance == tolerance))
        return;
    const qsizetype taken = std::upper_bound(m_flood->cost.cbegin(), m_flood->cost.cend(), float(tolerance)) - m_flood->cost.cbegin();
    if (taken <= quickRegion) {
        place(scan::grownAt(*m_backend->m_volume, *m_flood, tolerance));
        return;
    }
    // A large one takes long enough to hold the pointer up, so it is put
    // together behind the window. One at a time: when it is there, the
    // tolerance asked for by then is looked at again, and those the pointer
    // passed in between were never made.
    if (m_shapeWatcher)
        return;
    auto *watcher = new QFutureWatcher<std::shared_ptr<const scan::Grown>>(this);
    m_shapeWatcher = watcher;
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
        watcher->deleteLater();
        if (watcher != m_shapeWatcher)
            return;
        // Shown even when the pointer has moved on, so that a long drag is
        // followed by something, unless what shows is what is asked for by
        // now; and what is asked for now comes next. The press isn't over
        // until that is settled.
        const double asked = askedTolerance();
        if (m_grownIndex < 0 || m_list.at(m_grownIndex).tolerance != asked)
            place(watcher->result());
        m_shapeWatcher = nullptr;
        showGrown();
        if (!m_held && !m_shapeWatcher)
            finishGrowing();
    });
    watcher->setFuture(QtConcurrent::run(&m_pool, [volume = m_backend->m_volume, flood = m_flood, tolerance] {
        return scan::grownAt(*volume, *flood, tolerance);
    }));
}

void Measurements::place(const std::shared_ptr<const scan::Grown> &grown) {
    Measurement m;
    m.kind = Kind::Volume;
    m.plane = m_growPlane;
    m.slice = m_growSlice;
    std::copy_n(m_flood->seed, 3, m.seed);
    m.grownIn = m_flood->time;
    m.grown = grown;
    m.tolerance = m.grown->tolerance;
    compute(m);
    if (m_grownIndex < 0) {
        remember();
        // What the drag changes, up to settle, is part of adding it.
        m_changing = true;
        m_list << m;
        m_selected = m_grownIndex = int(m_list.size()) - 1;
    } else {
        if (m_list.at(m_grownIndex).tolerance == m.tolerance)
            return;
        m_list[m_grownIndex] = m;
    }
    emit changed();
}

void Measurements::finishGrowing() {
    const bool nothing = m_flood && m_grownIndex < 0;
    // One value through more of the scan than a flood takes: no drag
    // makes a region of that, and the reason says so.
    const QString reason = !m_flood ? QString() : m_flood->capped && m_flood->limit < 0 ? QString("flat") : m_flood->failure;
    m_flood.reset();
    m_grownIndex = -1;
    settle();
    emit growingChanged();
    // The regions waited for this.
    noteGrown();
    if (nothing)
        emit growFailed(reason.isEmpty() ? "small" : reason);
}

void Measurements::endPress() {
    if (m_held || !m_shapeWatcher || !m_flood)
        return;
    // What is being put together behind the window is no longer waited
    // for: the one asked for last is made here.
    m_shapeWatcher = nullptr;
    const double asked = askedTolerance();
    if (asked >= 0 && (m_grownIndex < 0 || m_list.at(m_grownIndex).tolerance != asked))
        place(scan::grownAt(*m_backend->m_volume, *m_flood, asked));
    finishGrowing();
}

void Measurements::dropGrowing() {
    const bool was = growing();
    if (m_growCancel)
        m_growCancel->store(true);
    m_growCancel.reset();
    // Its watcher deletes itself when the flood has stopped, and so does
    // the one of a region being put together.
    m_growWatcher = nullptr;
    m_shapeWatcher = nullptr;
    m_flood.reset();
    m_held = false;
    m_reach = -1;
    m_grownIndex = -1;
    if (was) {
        emit growingChanged();
        noteGrown();
    }
}

std::shared_ptr<const scan::Grown> Measurements::nothingGrown() {
    static const std::shared_ptr<const scan::Grown> nothing = std::make_shared<scan::Grown>();
    return nothing;
}

void Measurements::growSaved() {
    if (m_savedWatcher || !m_backend->m_volume)
        return;
    // The next one still awaited: of those that show first, then of those
    // undo or redo would bring back.
    const Measurement *next = nullptr;
    auto look = [&](const QList<Measurement> &list) {
        for (const Measurement &m : list)
            if (m.awaited && !next)
                next = &m;
    };
    look(m_list);
    for (const Step &step : std::as_const(m_undo))
        look(step.list);
    for (const Step &step : std::as_const(m_redo))
        look(step.list);
    if (!next) {
        if (m_unfitted) {
            m_unfitted = false;
            emit unfitted(m_skipped);
        }
        return;
    }
    const int awaited = next->awaited;
    if (!m_savedCancel)
        m_savedCancel = std::make_shared<std::atomic_bool>(false);
    auto *watcher = new QFutureWatcher<std::shared_ptr<const scan::Grown>>(this);
    m_savedWatcher = watcher;
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, awaited] {
        watcher->deleteLater();
        // Another scan has opened since: its volumes are being grown now.
        if (watcher != m_savedWatcher)
            return;
        m_savedWatcher = nullptr;
        const auto grown = watcher->result();
        // Held against what was saved: grown from a scan that has been
        // replaced by another on the same grid, or by an Omari that grows
        // otherwise, it is another region, and its volume another number
        // than the one that was measured. It is no measurement of this
        // scan, and is left out as one that doesn't fit, with the file kept
        // as it is until it is replaced on purpose.
        const Measurement *saved = nullptr;
        auto find = [&](const QList<Measurement> &list) {
            for (const Measurement &m : list)
                if (m.awaited == awaited && !saved)
                    saved = &m;
        };
        find(m_list);
        for (const Step &step : std::as_const(m_undo))
            find(step.list);
        for (const Step &step : std::as_const(m_redo))
            find(step.list);
        if (saved && (qint64(grown->count) != saved->savedVoxels || grown->shape != saved->savedShape)) {
            discard(awaited);
            growSaved();
            return;
        }
        bool shown = false;
        auto give = [&](QList<Measurement> &list, bool showing) {
            for (int i = 0; i < list.size(); ++i) {
                if (list.at(i).awaited != awaited)
                    continue;
                Measurement m = list.at(i);
                m.grown = grown;
                m.awaited = 0;
                if (showing)
                    compute(m);
                list[i] = m;
                shown = shown || showing;
            }
        };
        give(m_list, true);
        // What undo keeps is worked out again when it is brought back.
        for (Step &step : m_undo)
            give(step.list, false);
        for (Step &step : m_redo)
            give(step.list, false);
        if (shown)
            emit changed();
        growSaved();
    });
    const int *seed = next->seed;
    watcher->setFuture(QtConcurrent::run(&m_savedPool, [volume = m_backend->m_volume, x = seed[0], y = seed[1], z = seed[2],
                                                        time = next->grownIn, tolerance = next->tolerance,
                                                        cancel = m_savedCancel] {
        return scan::grow(*volume, x, y, z, time, tolerance, cancel.get());
    }));
}

void Measurements::discard(int awaited) {
    // As the file has it, it is no longer among what is saved here: saving
    // is guarded instead, as for any file read in part. Once, wherever the
    // volume is found: in the list, or deleted since and only in a step.
    bool forgotten = false;
    auto forget = [&](const Measurement &m) {
        if (forgotten)
            return;
        forgotten = true;
        for (int e = int(m_saved.size()) - 1; e >= 0; --e) {
            const sidecar::Entry &entry = m_saved.at(e);
            if (entry.kind == 3 && entry.seed[0] == m.seed[0] && entry.seed[1] == m.seed[1] && entry.seed[2] == m.seed[2]
                && entry.time == m.grownIn && entry.tolerance == m.tolerance && entry.shape == m.savedShape) {
                m_saved.removeAt(e);
                break;
            }
        }
    };
    QList<int> gone;
    for (int i = int(m_list.size()) - 1; i >= 0; --i) {
        if (m_list.at(i).awaited != awaited)
            continue;
        forget(m_list.at(i));
        m_list.removeAt(i);
        gone << i;
        // What is counted by its place in the list follows.
        for (int *index : {&m_selected, &m_unfinished, &m_grownIndex}) {
            if (*index == i)
                *index = index == &m_selected && !m_list.isEmpty() ? std::max(0, i - 1) : -1;
            else if (*index > i)
                --*index;
        }
    }
    auto take = [&](QList<Step> &steps) {
        for (Step &step : steps)
            for (int i = int(step.list.size()) - 1; i >= 0; --i)
                if (step.list.at(i).awaited == awaited) {
                    forget(step.list.at(i));
                    step.list.removeAt(i);
                    if (step.selected >= i)
                        step.selected = step.list.isEmpty() ? -1 : std::max(0, step.selected - 1);
                }
    };
    take(m_undo);
    take(m_redo);
    ++m_skipped;
    m_problem = "partial";
    m_unfitted = true;
    // Before the list is seen again: whoever holds a place in it, as a
    // pane does of the measurement it is dragging, moves with it.
    for (const int index : gone)
        emit discarded(index);
    emit changed();
}

void Measurements::dropSaved() {
    if (m_savedCancel)
        m_savedCancel->store(true);
    m_savedCancel.reset();
    // Its watcher deletes itself when the flood has stopped.
    m_savedWatcher = nullptr;
}

int Measurements::add(const QString &kind, int plane, int slice, const QVariantList &points) {
    // A volume isn't drawn but grown, by grow.
    const auto *name = std::find(std::begin(kindNames), std::end(kindNames) - 1, kind);
    if (name == std::end(kindNames) - 1 || points.isEmpty() || !m_backend->m_volume)
        return -1;
    Measurement m;
    m.kind = Kind(name - std::begin(kindNames));
    m.plane = std::clamp(plane, 0, 2);
    m.slice = slice;
    const QRectF bounds = sidecar::gridOf(*m_backend->m_volume).pointBounds(m.plane);
    const int needed = m.kind == Kind::Angle ? 3 : 2;
    for (int i = 0; i < needed; ++i) {
        const QPointF point = toPoint(points[std::min(i, int(points.size()) - 1)]);
        if (!std::isfinite(point.x()) || !std::isfinite(point.y()))
            return -1;
        m.points << boundedPoint(point, bounds);
    }
    endPress();
    // A press that was growing a volume is over now, whether it ended or
    // not: what it has found stays as it is, and what it is still looking
    // for is given up. A region arriving after this would be added on top
    // of the measurement that is being drawn, and take the selection from
    // an angle that is waiting for its second arm.
    dropGrowing();
    compute(m);
    // A new measurement leaves an unfinished angle as it is.
    m_unfinished = -1;
    settle();
    remember();
    // What draws it out, up to settle, is part of adding it.
    m_changing = true;
    m_list << m;
    m_selected = int(m_list.size()) - 1;
    emit changed();
    return m_selected;
}

void Measurements::movePoint(int index, int handle, QPointF at, bool circle) {
    if (index < 0 || index >= m_list.size() || !std::isfinite(at.x()) || !std::isfinite(at.y()))
        return;
    endPress();
    // Changed as a copy and put back at the end: what undo keeps shares the
    // list, and a reference into it taken before that would change both.
    Measurement m = m_list.at(index);
    // A volume has nothing to drag.
    if (m.kind == Kind::Volume)
        return;
    const QRectF bounds = sidecar::gridOf(*m_backend->m_volume).pointBounds(m.plane);
    if (m.kind != Kind::Region) {
        at = boundedPoint(at, bounds);
        if (handle < 0 || handle >= m.points.size() || m.points[handle] == at)
            return;
        if (!m_changing)
            remember();
        m_changing = true;
        m.points[handle] = at;
    } else {
        if (handle < 0 || handle > 3)
            return;
        const QPointF opposite = corner(m.points, (handle + 2) % 4);
        if (circle) {
            // As far from the opposite corner across as down, in millimeters,
            // taking the longer of the two, and on the side the pointer is.
            const QSizeF mm = pixelSize(m.plane);
            const double across = (at.x() - opposite.x()) * mm.width();
            const double down = (at.y() - opposite.y()) * mm.height();
            // Both edges stop together so the circle stays round even on
            // a thin slice with only a few rows of voxels.
            const double roomX = std::signbit(across) ? opposite.x() - bounds.left() : bounds.right() - opposite.x();
            const double roomY = std::signbit(down) ? opposite.y() - bounds.top() : bounds.bottom() - opposite.y();
            const double side = std::min({std::max(std::abs(across), std::abs(down)),
                                          roomX * mm.width(), roomY * mm.height()});
            at = {opposite.x() + std::copysign(side, across) / mm.width(),
                  opposite.y() + std::copysign(side, down) / mm.height()};
        }
        at = boundedPoint(at, bounds);
        // Corners 0 and 3 lie on the first point's column, 0 and 1 on its row.
        QPointF &columnOf = handle == 0 || handle == 3 ? m.points[0] : m.points[1];
        QPointF &rowOf = handle < 2 ? m.points[0] : m.points[1];
        if (columnOf.x() == at.x() && rowOf.y() == at.y())
            return;
        if (!m_changing)
            remember();
        m_changing = true;
        columnOf.setX(at.x());
        rowOf.setY(at.y());
    }
    compute(m);
    m_list[index] = m;
    emit changed();
}

void Measurements::select(int index) {
    index = std::clamp(index, -1, int(m_list.size()) - 1);
    if (index == m_selected)
        return;
    m_unfinished = -1;
    m_selected = index;
    settle();
    emit changed();
}

void Measurements::show(int index) {
    if (index < 0 || index >= m_list.size() || !m_backend->m_volume)
        return;
    select(index);
    const Measurement &m = m_list.at(index);
    const Volume &v = *m_backend->m_volume;
    int x = m.seed[0], y = m.seed[1], z = m.seed[2];
    if (m.kind != Kind::Volume) {
        // The middle of what was drawn, as PlaneView lays a slice out: z
        // runs up a coronal or sagittal one.
        QPointF middle;
        for (const QPointF &p : m.points)
            middle += p / m.points.size();
        const int column = int(std::floor(middle.x())), row = int(std::floor(middle.y()));
        x = m.plane == 2 ? m.slice : column;
        y = m.plane == 0 ? row : m.plane == 1 ? m.slice : column;
        z = m.plane == 0 ? m.slice : v.nz - 1 - row;
    }
    const int to[3] = {std::clamp(z, 0, v.nz - 1), std::clamp(y, 0, v.ny - 1), std::clamp(x, 0, v.nx - 1)};
    m_backend->setPlane(m.plane);
    m_backend->moveTo(to);
}

void Measurements::showNext(int step) {
    const int count = int(m_list.size());
    if (count == 0)
        return;
    show(m_selected < 0 ? (step < 0 ? count - 1 : 0) : ((m_selected + (step < 0 ? -1 : 1)) % count + count) % count);
}

void Measurements::setUnfinished(int index) {
    if (index < -1 || index >= m_list.size() || (index >= 0 && m_list[index].kind != Kind::Angle))
        index = -1;
    if (index == m_unfinished)
        return;
    m_unfinished = index;
    if (index >= 0)
        m_selected = index;
    else
        settle();
    emit changed();
}

void Measurements::remove(int index) {
    if (index < 0 || index >= m_list.size())
        return;
    endPress();
    // A volume still being grown is no longer the list's to change.
    dropGrowing();
    // An angle dropped while it is drawn was never there, and adding it is
    // forgotten rather than something to take back.
    if (index == m_unfinished) {
        if (m_changing && !m_undo.isEmpty())
            m_undo.removeLast();
    } else {
        remember();
    }
    m_changing = false;
    m_list.removeAt(index);
    if (index == m_selected)
        m_selected = m_list.isEmpty() ? -1 : std::max(0, index - 1);
    else if (index < m_selected)
        --m_selected;
    if (index == m_unfinished)
        m_unfinished = -1;
    else if (index < m_unfinished)
        --m_unfinished;
    emit changed();
}

void Measurements::cancel() {
    remove(m_unfinished);
}

void Measurements::clear() {
    m_time = m_backend->volume();
    dropGrowing();
    if (m_list.isEmpty() && m_selected < 0)
        return;
    cancel();
    if (!m_list.isEmpty())
        remember();
    m_changing = false;
    m_list.clear();
    m_selected = m_unfinished = -1;
    emit changed();
}

void Measurements::settle() {
    // An angle's second arm is still to come, and is part of drawing it.
    if (m_unfinished < 0)
        m_changing = false;
}

void Measurements::remember() {
    m_undo << Step{m_list, m_selected};
    if (m_undo.size() > maxSteps)
        m_undo.removeFirst();
    m_redo.clear();
}

void Measurements::restore(const Step &step) {
    dropGrowing();
    m_list = step.list;
    m_selected = std::min(step.selected, int(m_list.size()) - 1);
    m_unfinished = -1;
    m_changing = false;
    // The volume or the second scan may have changed since.
    for (Measurement &m : m_list)
        compute(m);
    emit changed();
    // A volume brought back may still be waiting for its region.
    growSaved();
}

void Measurements::undo() {
    endPress();
    if (m_unfinished >= 0) {
        cancel();
        return;
    }
    if (m_undo.isEmpty())
        return;
    m_redo << Step{m_list, m_selected};
    restore(m_undo.takeLast());
}

void Measurements::redo() {
    endPress();
    if (m_redo.isEmpty() || m_unfinished >= 0)
        return;
    m_undo << Step{m_list, m_selected};
    restore(m_redo.takeLast());
}

QString Measurements::table() const {
    const bool compared = m_backend->second();
    // Lengths and areas in pixels get columns of their own, so that no
    // spreadsheet takes one for millimeters.
    const bool pixels = std::any_of(m_list.begin(), m_list.end(), [&](const Measurement &m) {
        return m.kind != Kind::Angle && m.kind != Kind::Volume && !scan::inMillimeters(*m_backend->m_volume, m.plane);
    });
    QString header = "Kind\tPlane\tSlice\tVolume\tLength (mm)\tAngle (°)\tMean\tSD\tMin\tMax\tArea (mm²)\tVoxels";
    if (compared)
        header += "\tSecond scan mean\tSecond scan SD\tSecond scan min\tSecond scan max\tSecond scan voxels";
    if (pixels)
        header += "\tLength (px)\tArea (px²)";
    // A volume's size has a column once there is one, in cubic millimeters;
    // one the file gives no voxel size for has only its voxels.
    const bool grown = std::any_of(m_list.begin(), m_list.end(), [](const Measurement &m) { return m.kind == Kind::Volume; });
    if (grown)
        header += "\tGrown volume (mm³)";
    QStringList rows{header};
    for (int i = 0; i < m_list.size(); ++i) {
        if (i == m_unfinished)
            continue;
        const Measurement &m = m_list[i];
        // Slices and volumes count from 1, as the window shows them. Only a
        // region's numbers depend on the volume, so only it names one.
        QStringList row{kindNames[int(m.kind)], planeNames[m.plane], QString::number(m.slice + 1)};
        // A volume holds voxels as a region does, and has neither a length
        // nor an area.
        const bool volume = m.kind == Kind::Volume;
        const bool region = m.kind == Kind::Region || volume;
        const bool mm = scan::inMillimeters(*m_backend->m_volume, m.plane);
        const QString length = m.kind == Kind::Ruler ? QString::number(m.length, 'f', 2) : QString();
        const QString area = region && !volume ? QString::number(m.stats.area, 'f', 2) : QString();
        row << (region ? QString::number(m_time + 1) : QString());
        row << (mm ? length : QString());
        row << (m.kind == Kind::Angle ? QString::number(m.degrees, 'f', 2) : QString());
        if (region && m.stats.count > 0)
            row << cell(m.stats.mean) << cell(m.stats.sd) << cell(m.stats.min) << cell(m.stats.max);
        else
            row << QString() << QString() << QString() << QString();
        row << (mm ? area : QString());
        // A volume still awaited has no numbers yet, and says none.
        const bool awaited = volume && m.awaited;
        row << (awaited ? QString() : volume ? QString::number(m.grown->count) : region ? QString::number(m.stats.count) : QString());
        if (compared) {
            // Only the voxels the second reaches count, so a region partly
            // outside it may have fewer there, and one wholly outside none.
            if (region && m.second.count > 0)
                row << cell(m.second.mean) << cell(m.second.sd) << cell(m.second.min) << cell(m.second.max);
            else
                row << QString() << QString() << QString() << QString();
            row << (region && !awaited ? QString::number(m.second.count) : QString());
        }
        if (pixels)
            row << (mm ? QString() : length) << (mm ? QString() : area);
        if (grown)
            row << (volume && !awaited && m.grown->millimeters ? QString::number(m.grown->volume, 'f', 2) : QString());
        rows << row.join('\t');
    }
    return rows.join('\n') + '\n';
}

int Measurements::copy() const {
    const int copied = count() - (m_unfinished >= 0 ? 1 : 0);
    if (copied > 0)
        QGuiApplication::clipboard()->setText(table());
    return copied;
}
