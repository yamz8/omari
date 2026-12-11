#include "sliceitem.h"

#include <QPainter>
#include <QPen>

#include <algorithm>
#include <cmath>

SliceItem::SliceItem(QQuickItem *parent) : QQuickPaintedItem(parent) {
    connect(this, &SliceItem::rulerChanged, this, [this] { update(); });
    connect(this, &SliceItem::crosshairChanged, this, [this] { update(); });
}

void SliceItem::setImage(const QImage &image) {
    // The same picture again, as when only the active plane changes, needs
    // no repainting.
    if (image.cacheKey() == m_image.cacheKey())
        return;
    m_image = image;
    emit imageChanged();
    update();
}

void SliceItem::setAspect(double aspect) {
    if (aspect <= 0 || qFuzzyCompare(aspect, m_aspect))
        return;
    m_aspect = aspect;
    emit aspectChanged();
    update();
}

QRectF SliceItem::imageRect() const {
    double w = width();
    double h = w / m_aspect;
    if (h > height()) {
        h = height();
        w = h * m_aspect;
    }
    w *= m_zoom;
    h *= m_zoom;
    return QRectF((width() - w) / 2 + m_offset.x(), (height() - h) / 2 + m_offset.y(), w, h);
}

QPointF SliceItem::toImage(double x, double y) const {
    const QRectF rect = imageRect();
    if (m_image.isNull() || rect.isEmpty())
        return {-1, -1};
    return {(x - rect.x()) / rect.width() * m_image.width(), (y - rect.y()) / rect.height() * m_image.height()};
}

QPointF SliceItem::fromImage(double column, double row) const {
    const QRectF rect = imageRect();
    if (m_image.isNull())
        return {};
    return {rect.x() + column / m_image.width() * rect.width(), rect.y() + row / m_image.height() * rect.height()};
}

void SliceItem::keepInView() {
    // Fitted, the slice sits in the middle; zoomed, at least its center
    // stays reachable, so it can't be lost off an edge.
    if (m_zoom <= 1) {
        m_offset = {};
        return;
    }
    const QRectF rect = imageRect();
    m_offset.setX(std::clamp(m_offset.x(), -rect.width() / 2, rect.width() / 2));
    m_offset.setY(std::clamp(m_offset.y(), -rect.height() / 2, rect.height() / 2));
}

void SliceItem::zoomBy(double factor, double x, double y) {
    const double zoom = std::clamp(m_zoom * factor, 1.0, 32.0);
    if (qFuzzyCompare(zoom, m_zoom))
        return;
    // The point under (x, y) stays there: its distance from the slice's
    // center grows by the same factor as the slice.
    const QPointF center(width() / 2, height() / 2);
    const QPointF fromCenter = QPointF(x, y) - center;
    m_offset = fromCenter - (fromCenter - m_offset) * (zoom / m_zoom);
    m_zoom = zoom;
    keepInView();
    emit zoomChanged();
    emit offsetChanged();
    update();
}

void SliceItem::panBy(double dx, double dy) {
    if (m_zoom <= 1)
        return;
    m_offset += QPointF(dx, dy);
    keepInView();
    emit offsetChanged();
    update();
}

void SliceItem::resetZoom() {
    if (m_zoom == 1 && m_offset.isNull())
        return;
    m_zoom = 1;
    m_offset = {};
    emit zoomChanged();
    emit offsetChanged();
    update();
}

void SliceItem::setView(double zoom, QPointF offset) {
    zoom = std::clamp(zoom, 1.0, 32.0);
    if (zoom == m_zoom && offset == m_offset)
        return;
    const bool zoomed = zoom != m_zoom;
    m_zoom = zoom;
    m_offset = offset;
    keepInView();
    if (zoomed)
        emit zoomChanged();
    emit offsetChanged();
    update();
}

void SliceItem::paint(QPainter *painter) {
    if (m_image.isNull() || width() <= 0 || height() <= 0)
        return;
    const QRectF rect = imageRect();
    // Zoomed far in, voxels show as the squares they are, not as a blur.
    painter->setRenderHint(QPainter::SmoothPixmapTransform, rect.width() / m_image.width() < 6);
    painter->drawImage(rect, m_image);
    if (m_crosshairVisible)
        paintCrosshair(painter, rect);
    if (m_rulerVisible)
        paintRuler(painter);
}

void SliceItem::paintCrosshair(QPainter *painter, const QRectF &rect) {
    // Two thin lines across the slice, open around the point so that what
    // is under it stays in sight. On whole pixels, so they stay crisp.
    const QPointF at = fromImage(m_crosshair.x(), m_crosshair.y());
    const double x = std::floor(at.x()) + 0.5, y = std::floor(at.y()) + 0.5;
    const QRectF shown = rect.intersected(QRectF(0, 0, width(), height()));
    const double gap = 10;
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, false);
    QColor color = m_crosshairColor;
    color.setAlphaF(0.8);
    painter->setPen(QPen(color, 1));
    if (y >= shown.top() && y <= shown.bottom()) {
        if (x - gap > shown.left())
            painter->drawLine(QPointF(shown.left(), y), QPointF(std::min(x - gap, shown.right()), y));
        if (x + gap < shown.right())
            painter->drawLine(QPointF(std::max(x + gap, shown.left()), y), QPointF(shown.right(), y));
    }
    if (x >= shown.left() && x <= shown.right()) {
        if (y - gap > shown.top())
            painter->drawLine(QPointF(x, shown.top()), QPointF(x, std::min(y - gap, shown.bottom())));
        if (y + gap < shown.bottom())
            painter->drawLine(QPointF(x, std::max(y + gap, shown.top())), QPointF(x, shown.bottom()));
    }
    painter->restore();
}

void SliceItem::paintRuler(QPainter *painter) {
    const QPointF a = fromImage(m_rulerStart.x(), m_rulerStart.y());
    const QPointF b = fromImage(m_rulerEnd.x(), m_rulerEnd.y());
    painter->setRenderHint(QPainter::Antialiasing);
    painter->setPen(QPen(m_rulerColor, 2));
    painter->drawLine(a, b);
    painter->setBrush(m_rulerColor);
    painter->drawEllipse(a, 3, 3);
    painter->drawEllipse(b, 3, 3);
    if (m_rulerLabel.isEmpty())
        return;
    // The length sits beside the end that was drawn last, on a dark plate
    // so that it reads over bright tissue, and inside the item.
    QFont font = painter->font();
    font.setBold(true);
    painter->setFont(font);
    QRectF plate = painter->fontMetrics().boundingRect(m_rulerLabel).adjusted(-6, -3, 6, 3);
    plate.moveTopLeft(b + QPointF(10, 10));
    plate.moveLeft(std::clamp(plate.left(), 0.0, std::max(0.0, width() - plate.width())));
    plate.moveTop(std::clamp(plate.top(), 0.0, std::max(0.0, height() - plate.height())));
    painter->setPen(Qt::NoPen);
    painter->setBrush(QColor(0, 0, 0, 190));
    painter->drawRect(plate);
    painter->setPen(m_rulerColor);
    painter->drawText(plate, Qt::AlignCenter, m_rulerLabel);
}
