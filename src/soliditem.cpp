#include "soliditem.h"

#include <QFontMetricsF>
#include <QGuiApplication>
#include <QPainter>
#include <QQuickWindow>
#include <QtConcurrent>

#include <algorithm>
#include <cmath>

#include "backend.h"

SolidItem::SolidItem(QQuickItem *parent) : QQuickPaintedItem(parent) {
    // One picture at a time: a second would only share the processors.
    m_work.setMaxThreadCount(2);
    connect(&m_preparer, &QFutureWatcherBase::finished, this, &SolidItem::finishPreparing);
    connect(&m_drawer, &QFutureWatcherBase::finished, this, &SolidItem::finishDrawing);
    connect(this, &SolidItem::colorsChanged, this, [this] { update(); });
    // A full turn in 24 seconds, by the clock, however long a picture takes.
    m_spin.setInterval(16);
    connect(&m_spin, &QTimer::timeout, this, [this] {
        const double seconds = m_spun.restart() / 1000.0;
        m_azimuth = std::fmod(m_azimuth + 15 * std::min(seconds, 0.25), 360.0);
        emit viewChanged();
        refresh();
    });
}

SolidItem::~SolidItem() {
    // The workers only read; told to stop, a picture is done within
    // milliseconds, and a scan being made ready at its next step.
    if (m_cancel)
        m_cancel->store(true);
    m_prepareCancel->store(true);
    m_preparer.waitForFinished();
    m_drawer.waitForFinished();
}

QObject *SolidItem::source() const {
    return m_backend;
}

void SolidItem::setSource(QObject *source) {
    Backend *backend = qobject_cast<Backend *>(source);
    if (backend == m_backend)
        return;
    if (m_backend) {
        m_backend->disconnect(this);
        m_backend->measurements()->disconnect(this);
    }
    m_backend = backend;
    if (m_backend) {
        connect(m_backend, &Backend::scanChanged, this, [this] {
            // What is marked is of the scan it was made on. The measurements hear of
            // the scan too, and may have read the volumes saved beside it
            // already and said so before this is reached: theirs is asked
            // for, and not only waited for.
            m_marks.clear();
            prepare();
            takeMarks();
        });
        // The volume of a time series, and brightness and contrast.
        connect(m_backend, &Backend::viewChanged, this, [this] {
            prepare();
            refresh();
        });
        connect(m_backend, &Backend::pointChanged, this, &SolidItem::refresh);

        // The volumes measured on the scan show in it, in the highlight.
        connect(m_backend->measurements(), &Measurements::grownChanged, this, &SolidItem::takeMarks);
    }
    emit sourceChanged();
    prepare();
    takeMarks();
}

namespace {

// Whether two lists mark the same voxels: the same boxes, each with the very
// bytes of the other, which a region that is kept shares with its box.
bool sameMarks(const QList<scan::MarkBox> &a, const QList<scan::MarkBox> &b) {
    if (a.size() != b.size())
        return false;
    for (qsizetype i = 0; i < a.size(); ++i) {
        if (a[i].mask.constData() != b[i].mask.constData() || a[i].mask.size() != b[i].mask.size())
            return false;
        for (int axis = 0; axis < 3; ++axis)
            if (a[i].from[axis] != b[i].from[axis] || a[i].size[axis] != b[i].size[axis])
                return false;
    }
    return true;
}

}

void SolidItem::takeMarks() {
    // Not for a pane that doesn't show: they are asked for when it does.
    if (!m_backend || !isVisible())
        return;
    // Each region as the box it is kept in, whose bytes are shared and not
    // copied: nothing the size of the scan is made for them.
    QList<scan::MarkBox> marks;
    for (const auto &grown : m_backend->measurements()->grownRegions()) {
        scan::MarkBox box;
        std::copy_n(grown->from, 3, box.from);
        std::copy_n(grown->size, 3, box.size);
        box.mask = grown->mask;
        marks << box;
    }
    setMarks(marks);
}

void SolidItem::setMarks(const QList<scan::MarkBox> &marks) {
    if (sameMarks(marks, m_marks))
        return;
    m_marks = marks;
    refresh();
}

void SolidItem::setCut(bool cut) {
    if (cut == m_cut)
        return;
    m_cut = cut;
    emit styleChanged();
    refresh();
}

void SolidItem::setGlass(bool glass) {
    if (glass == m_glass)
        return;
    m_glass = glass;
    emit styleChanged();
    refresh();
}

void SolidItem::setSpinning(bool spinning) {
    if (spinning == m_spinning)
        return;
    m_spinning = spinning;
    if (spinning) {
        m_spun.start();
        m_spin.start();
    } else {
        m_spin.stop();
    }
    emit spinningChanged();
    refresh();
}

void SolidItem::setBackground(const QColor &color) {
    if (color == m_background)
        return;
    m_background = color;
    emit colorsChanged();
    refresh();
}

void SolidItem::setHighlight(const QColor &color) {
    if (color == m_highlight)
        return;
    m_highlight = color;
    emit colorsChanged();
    refresh();
}

void SolidItem::turnBy(double dx, double dy) {
    // What is under the pointer follows it: half a turn across 450 pixels.
    lookFrom(m_azimuth - dx * 0.4, m_elevation + dy * 0.4);
}

void SolidItem::lookFrom(double azimuth, double elevation) {
    azimuth = std::fmod(azimuth, 360.0);
    if (azimuth < 0)
        azimuth += 360;
    // Never over the top: the head would flip.
    elevation = std::clamp(elevation, -85.0, 85.0);
    if (azimuth == m_azimuth && elevation == m_elevation)
        return;
    m_azimuth = azimuth;
    m_elevation = elevation;
    emit viewChanged();
    refresh();
}

void SolidItem::zoomBy(double factor) {
    const double zoom = std::clamp(m_zoom * factor, 0.5, 8.0);
    if (qFuzzyCompare(zoom, m_zoom))
        return;
    m_zoom = zoom;
    emit viewChanged();
    refresh();
}

void SolidItem::resetView() {
    if (m_azimuth == 35 && m_elevation == 15 && m_zoom == 1)
        return;
    m_azimuth = 35;
    m_elevation = 15;
    m_zoom = 1;
    emit viewChanged();
    refresh();
}

void SolidItem::geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry) {
    QQuickPaintedItem::geometryChange(newGeometry, oldGeometry);
    if (newGeometry.size() != oldGeometry.size()) {
        prepare();
        refresh();
    }
}

void SolidItem::itemChange(ItemChange change, const ItemChangeData &value) {
    QQuickPaintedItem::itemChange(change, value);
    // Nothing is made ready or drawn for a pane that doesn't show.
    if (change == ItemVisibleHasChanged && value.boolValue) {
        prepare();
        takeMarks();
        refresh();
    }
}

void SolidItem::setSettled(bool settled) {
    if (settled == m_settled)
        return;
    m_settled = settled;
    emit settledChanged();
}

void SolidItem::prepare() {
    const std::shared_ptr<const Volume> volume = m_backend ? m_backend->scan() : nullptr;
    const int time = m_backend ? m_backend->volume() : 0;
    if (m_solid && (!volume || &m_solid->volume() != volume.get() || m_solidTime != time)) {
        // What was ready is of another scan, or another volume of it.
        m_solid.reset();
        m_marked.reset();
        m_markedMarks.clear();
        if (m_cancel)
            m_cancel->store(true);
        // The next volume may have no surface. Drop the old picture now
        // so it cannot still be seen or exported under the new volume.
        m_image = QImage();
        setSettled(false);
        emit imageChanged();
        update();
    }
    const QString problem = m_solid ? m_solid->problem() : QString();
    if (problem != m_problem) {
        m_problem = problem;
        emit problemChanged();
    }
    if (m_solid || !volume || !isVisible() || width() <= 0 || height() <= 0)
        return;
    if (m_preparing) {
        m_prepareAgain = true;
        return;
    }
    m_preparing = true;
    m_prepareAgain = false;
    m_solidTime = time;
    emit busyChanged();
    m_preparer.setFuture(QtConcurrent::run(&m_work, [volume, time, cancel = m_prepareCancel] {
        return scan::Solid::prepare(volume, time, 24000000, cancel.get());
    }));
}

void SolidItem::finishPreparing() {
    m_preparing = false;
    const std::shared_ptr<const scan::Solid> solid = m_preparer.result();
    const std::shared_ptr<const Volume> volume = m_backend ? m_backend->scan() : nullptr;
    // The scan may have been replaced while this one was made ready.
    if (!m_prepareAgain || (volume && &solid->volume() == volume.get() && m_solidTime == m_backend->volume()))
        m_solid = solid;
    emit busyChanged();
    prepare();
    refresh();
}

scan::View3D SolidItem::view(bool fine) const {
    scan::View3D view;
    const double ratio = window() ? window()->effectiveDevicePixelRatio() : 1;
    // A fine picture has a pixel for each of the screen's, up to a size no
    // screen needs more than; a coarse one is drawn smaller and stretched.
    double scale = ratio * (fine ? 1 : m_coarse);
    const double pixels = width() * height() * scale * scale;
    if (pixels > 4.0e6)
        scale *= std::sqrt(4.0e6 / pixels);
    view.size = QSize(std::max(16, int(std::lround(width() * scale))), std::max(16, int(std::lround(height() * scale))));
    view.azimuth = m_azimuth;
    view.elevation = m_elevation;
    view.zoom = m_zoom;
    view.cut = m_cut;
    view.glass = m_glass;
    view.smooth = fine;
    view.background = m_background;
    view.highlight = m_highlight;
    if (m_backend) {
        view.point[0] = m_backend->pointX();
        view.point[1] = m_backend->pointY();
        view.point[2] = m_backend->pointZ();
        view.level = m_backend->windowLevel();
        view.width = m_backend->windowWidth();
    }
    return view;
}

void SolidItem::refresh() {
    setSettled(false);
    if (!m_solid || !m_solid->problem().isEmpty() || !isVisible() || width() <= 0 || height() <= 0)
        return;
    if (m_drawing) {
        // The picture being drawn is of a view that has gone, and the
        // newest view is drawn when it is done. A fine one is told to stop,
        // since it takes long and would show a view that is no more. A
        // coarse one is let finish and shows: it is nearly the view asked
        // for, and stopping each for the next would leave a scan that is
        // turned steadily, faster than one can be drawn, with no picture
        // at all until it rests.
        m_wanted = true;
        if (m_drawingFine)
            m_cancel->store(true);
        return;
    }
    draw(false);
}

void SolidItem::draw(bool fine) {
    m_drawing = true;
    m_drawingFine = fine;
    m_wanted = false;
    m_cancel = std::make_shared<std::atomic_bool>(false);
    const scan::View3D asked = view(fine);
    const bool remark = !sameMarks(m_marks, m_markedMarks);
    m_drawer.setFuture(QtConcurrent::run(&m_work, [asked, fine, remark, solid = m_solid, marks = m_marks, marked = m_marked, cancel = m_cancel] {
        QElapsedTimer timer;
        timer.start();
        Drawn drawn;
        drawn.solid = solid;
        drawn.marks = marks;
        drawn.marked = remark ? solid->mark(marks) : marked;
        drawn.fine = fine;
        drawn.image = solid->render(asked, drawn.marked.get(), cancel.get());
        drawn.seconds = timer.nsecsElapsed() / 1e9;
        return drawn;
    }));
}

void SolidItem::finishDrawing() {
    m_drawing = false;
    const Drawn drawn = m_drawer.result();
    if (drawn.solid != m_solid) {
        // Of a scan that has gone: dropped.
        if (m_solid)
            refresh();
        return;
    }
    m_marked = drawn.marked;
    m_markedMarks = drawn.marks;
    // A picture that was told to stop is none, and a fine one of a view
    // that has since changed would only hold the next one up on screen:
    // both are dropped.
    const bool shown = !drawn.image.isNull() && !(m_wanted && drawn.fine);
    if (shown) {
        m_image = drawn.image;
        ++m_pictures;
        // A coarse picture is as small as lets it be drawn in a thirtieth
        // of a second here: smaller after a slow one, larger after a fast.
        if (!drawn.fine && drawn.seconds > 0)
            m_coarse = std::clamp(m_coarse * std::sqrt(0.03 / drawn.seconds), 0.2, 0.6);
    }
    if (m_wanted || !isVisible()) {
        if (isVisible())
            draw(false);
    } else if (!drawn.fine || drawn.image.isNull()) {
        draw(true);
    } else {
        setSettled(true);
    }
    // Said last, with the next picture already on its way: whoever hears it
    // may turn the scan, which then counts as any other turn does.
    if (shown) {
        emit imageChanged();
        update();
    }
}

QVariantList SolidItem::sides() const {
    QVariantList list;
    if (!m_backend || !m_backend->scan() || !m_backend->scan()->oriented || width() <= 0 || height() <= 0)
        return list;
    // A small cross of the three axes in a corner, turning with the scan.
    const double size = 22 * m_labelScale, room = size + 22 * m_labelScale;
    const QPointF middle(m_sidesAtLeft ? room : width() - room, height() - std::max(0.0, m_sidesAbove) - room);
    const scan::Compass compass = scan::compass(m_azimuth, m_elevation);
    const std::array<double, 3> *axes[3] = {&compass.left, &compass.back, &compass.head};
    static const char *letters[3][2] = {{"L", "R"}, {"P", "A"}, {"S", "I"}};
    for (int axis = 0; axis < 3; ++axis)
        for (int end = 0; end < 2; ++end) {
            const double way = end == 0 ? 1 : -1;
            const std::array<double, 3> &seen = *axes[axis];
            list << QVariantMap{{"letter", QString::fromLatin1(letters[axis][end])},
                                {"x", middle.x() + way * seen[0] * size},
                                {"y", middle.y() - way * seen[1] * size},
                                {"near", way * seen[2]}};
        }
    return list;
}

void SolidItem::paint(QPainter *painter) {
    if (m_image.isNull() || width() <= 0 || height() <= 0)
        return;
    // A picture of another size, as while the window is being resized, is
    // stretched evenly and cut at the item's edge, never squeezed.
    painter->setRenderHint(QPainter::SmoothPixmapTransform);
    const double scale = std::max(width() / m_image.width(), height() / m_image.height());
    const QSizeF drawn(m_image.width() * scale, m_image.height() * scale);
    painter->setClipRect(QRectF(0, 0, width(), height()));
    painter->drawImage(QRectF(QPointF((width() - drawn.width()) / 2, (height() - drawn.height()) / 2), drawn), m_image);

    const QVariantList marks = sides();
    if (marks.isEmpty())
        return;
    painter->setRenderHint(QPainter::Antialiasing);
    QFont font = QGuiApplication::font();
    if (font.pointSizeF() > 0)
        font.setPointSizeF(font.pointSizeF() * m_labelScale * 0.85);
    else
        font.setPixelSize(std::max(1, int(std::lround(font.pixelSize() * m_labelScale * 0.85))));
    font.setBold(true);
    painter->setFont(font);
    const QFontMetricsF metrics(font);
    QPointF middle;
    for (const QVariant &mark : marks)
        middle += QPointF(mark.toMap().value("x").toDouble(), mark.toMap().value("y").toDouble()) / marks.size();
    // The far sides first, so that the near ones are written over them.
    QList<QVariantMap> ordered;
    for (const QVariant &mark : marks)
        ordered << mark.toMap();
    std::sort(ordered.begin(), ordered.end(), [](const QVariantMap &a, const QVariantMap &b) { return a.value("near").toDouble() < b.value("near").toDouble(); });
    for (const QVariantMap &mark : std::as_const(ordered)) {
        const QPointF tip(mark.value("x").toDouble(), mark.value("y").toDouble());
        const double near = mark.value("near").toDouble();
        const QPointF along = tip - middle;
        const double length = std::hypot(along.x(), along.y());
        QColor color = m_foreground;
        // A side that faces away is fainter, and one that points straight
        // at the eye or away from it has no room for its letter.
        color.setAlphaF(0.30 + 0.25 * (near + 1) / 2);
        painter->setPen(QPen(color, 1));
        painter->drawLine(middle, tip);
        if (length < 7 * m_labelScale)
            continue;
        color.setAlphaF(0.45 + 0.45 * (near + 1) / 2);
        painter->setPen(color);
        const QPointF at = tip + along / length * (metrics.height() * 0.62);
        const QString letter = mark.value("letter").toString();
        painter->drawText(QRectF(at.x() - 20, at.y() - 20, 40, 40), Qt::AlignCenter, letter);
    }
}
