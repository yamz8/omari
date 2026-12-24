#include "measurements.h"

#include <QClipboard>
#include <QGuiApplication>

#include <algorithm>
#include <cmath>

#include "backend.h"

namespace {

const char *kindNames[] = {"ruler", "angle", "region"};
const char *planeNames[] = {"axial", "coronal", "sagittal"};

// A point from QML: a point value, or anything with x and y.
QPointF toPoint(const QVariant &value) {
    if (value.canConvert<QPointF>())
        return value.toPointF();
    const QVariantMap map = value.toMap();
    return {map.value("x").toDouble(), map.value("y").toDouble()};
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
    connect(backend, &Backend::layoutChanged, this, [this] {
        if (m_unfinished >= 0)
            cancel();
    });
}

void Measurements::recomputeRegions() {
    bool regions = false;
    for (Measurement &m : m_list) {
        if (m.kind == Kind::Region) {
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
    for (int i = 0; i < m_list.size(); ++i)
        if (m_list[i].plane == plane && m_list[i].slice == slice)
            list << map(i);
    return list;
}

int Measurements::add(const QString &kind, int plane, int slice, const QVariantList &points) {
    const auto *name = std::find(std::begin(kindNames), std::end(kindNames), kind);
    if (name == std::end(kindNames) || points.isEmpty() || !m_backend->m_volume)
        return -1;
    Measurement m;
    m.kind = Kind(name - std::begin(kindNames));
    m.plane = std::clamp(plane, 0, 2);
    m.slice = slice;
    const int needed = m.kind == Kind::Angle ? 3 : 2;
    for (int i = 0; i < needed; ++i)
        m.points << toPoint(points[std::min(i, int(points.size()) - 1)]);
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
    if (index < 0 || index >= m_list.size())
        return;
    // Changed as a copy and put back at the end: what undo keeps shares the
    // list, and a reference into it taken before that would change both.
    Measurement m = m_list.at(index);
    if (m.kind != Kind::Region) {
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
            const double side = std::max(std::abs(across), std::abs(down));
            at = {opposite.x() + std::copysign(side, across) / mm.width(),
                  opposite.y() + std::copysign(side, down) / mm.height()};
        }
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
    m_list = step.list;
    m_selected = std::min(step.selected, int(m_list.size()) - 1);
    m_unfinished = -1;
    m_changing = false;
    // The volume or the second scan may have changed since.
    for (Measurement &m : m_list)
        compute(m);
    emit changed();
}

void Measurements::undo() {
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
        return m.kind != Kind::Angle && !scan::inMillimeters(*m_backend->m_volume, m.plane);
    });
    QString header = "Kind\tPlane\tSlice\tVolume\tLength (mm)\tAngle (°)\tMean\tSD\tMin\tMax\tArea (mm²)\tVoxels";
    if (compared)
        header += "\tSecond scan mean\tSecond scan SD\tSecond scan min\tSecond scan max\tSecond scan voxels";
    if (pixels)
        header += "\tLength (px)\tArea (px²)";
    QStringList rows{header};
    for (int i = 0; i < m_list.size(); ++i) {
        if (i == m_unfinished)
            continue;
        const Measurement &m = m_list[i];
        // Slices and volumes count from 1, as the window shows them. Only a
        // region's numbers depend on the volume, so only it names one.
        QStringList row{kindNames[int(m.kind)], planeNames[m.plane], QString::number(m.slice + 1)};
        const bool region = m.kind == Kind::Region;
        const bool mm = scan::inMillimeters(*m_backend->m_volume, m.plane);
        const QString length = m.kind == Kind::Ruler ? QString::number(m.length, 'f', 2) : QString();
        const QString area = region ? QString::number(m.stats.area, 'f', 2) : QString();
        row << (region ? QString::number(m_time + 1) : QString());
        row << (mm ? length : QString());
        row << (m.kind == Kind::Angle ? QString::number(m.degrees, 'f', 2) : QString());
        if (region && m.stats.count > 0)
            row << cell(m.stats.mean) << cell(m.stats.sd) << cell(m.stats.min) << cell(m.stats.max);
        else
            row << QString() << QString() << QString() << QString();
        row << (mm ? area : QString());
        row << (region ? QString::number(m.stats.count) : QString());
        if (compared) {
            // Only the voxels the second reaches count, so a region partly
            // outside it may have fewer there, and one wholly outside none.
            if (region && m.second.count > 0)
                row << cell(m.second.mean) << cell(m.second.sd) << cell(m.second.min) << cell(m.second.max);
            else
                row << QString() << QString() << QString() << QString();
            row << (region ? QString::number(m.second.count) : QString());
        }
        if (pixels)
            row << (mm ? QString() : length) << (mm ? QString() : area);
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
