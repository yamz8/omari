#include "sliceitem.h"

#include <QPainter>
#include <QPen>

#include <algorithm>

SliceItem::SliceItem(QQuickItem *parent) : QQuickPaintedItem(parent) {
    connect(this, &SliceItem::rulerChanged, this, [this] { update(); });
}

void SliceItem::setImage(const QImage &image) {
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
    update();
}

void SliceItem::panBy(double dx, double dy) {
    if (m_zoom <= 1)
        return;
    m_offset += QPointF(dx, dy);
    keepInView();
    update();
}

void SliceItem::resetZoom() {
    if (m_zoom == 1 && m_offset.isNull())
        return;
    m_zoom = 1;
    m_offset = {};
    emit zoomChanged();
    update();
}

void SliceItem::paint(QPainter *painter) {
    if (m_image.isNull() || width() <= 0 || height() <= 0)
        return;
    const QRectF rect = imageRect();
    // Zoomed far in, voxels show as the squares they are, not as a blur.
    painter->setRenderHint(QPainter::SmoothPixmapTransform, rect.width() / m_image.width() < 6);
    painter->drawImage(rect, m_image);

    if (!m_rulerVisible)
        return;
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
