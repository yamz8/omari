#include "sliceitem.h"

#include <QPainter>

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

void SliceItem::paint(QPainter *painter) {
    if (m_image.isNull() || width() <= 0 || height() <= 0)
        return;
    double w = width();
    double h = w / m_aspect;
    if (h > height()) {
        h = height();
        w = h * m_aspect;
    }
    painter->setRenderHint(QPainter::SmoothPixmapTransform);
    painter->drawImage(QRectF((width() - w) / 2, (height() - h) / 2, w, h), m_image);
}
