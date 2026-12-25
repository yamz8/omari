#include "picture.h"

#include <QFontMetricsF>
#include <QGuiApplication>
#include <QPainter>

#include <algorithm>
#include <cmath>

#include "sliceitem.h"

namespace {

// How long the slice's longer side is drawn at least, so that a small matrix
// still gives labels room, and at most, so that a large one stays a picture.
constexpr double shortest = 1024, longest = 4096;

}

QImage drawPicture(const Picture &p) {
    if (p.slice.isNull() || !(p.aspect > 0))
        return {};
    // A whole number of pixels per voxel along the longer side, so that
    // voxels stay even.
    const bool wide = p.aspect >= 1;
    const double across = wide ? p.slice.width() : p.slice.height();
    const double side = std::min(across * std::ceil(shortest / across), std::max(longest, across));
    const QSizeF size = wide ? QSizeF(side, side / p.aspect) : QSizeF(side * p.aspect, side);

    // The same item that draws the slice in the window, never shown.
    SliceItem item;
    item.setSize(QSizeF(std::max(1.0, std::round(size.width())), std::max(1.0, std::round(size.height()))));
    item.setAspect(item.width() / item.height());
    item.setImage(p.slice);
    QVariantList annotations;
    for (const QVariant &value : p.annotations) {
        // Handles are for dragging, and which one was selected is nothing to
        // whoever sees the picture.
        QVariantMap map = value.toMap();
        map["selected"] = false;
        annotations << map;
    }
    item.setProperty("annotations", annotations);
    item.setProperty("annotationColor", p.color);
    item.setProperty("labelRadius", p.labelRadius);

    // The letters stand on a black border, off the slice, as in the window.
    const bool lettered = std::any_of(p.edges.begin(), p.edges.end(), [](const QString &edge) { return !edge.isEmpty(); });
    QFont font = QGuiApplication::font();
    font.setBold(true);
    const double line = QFontMetricsF(font).height();
    const int border = lettered ? int(std::ceil(line * 1.8)) : 0;
    const int width = int(item.width()), height = int(item.height());
    QImage out(width + 2 * border, height + 2 * border, QImage::Format_RGB32);
    out.fill(Qt::black);
    QPainter painter(&out);
    painter.setRenderHint(QPainter::TextAntialiasing);
    painter.save();
    painter.translate(border, border);
    painter.setClipRect(0, 0, width, height);
    item.paint(&painter);
    painter.restore();
    if (lettered) {
        painter.setFont(font);
        painter.setPen(QColor(0xd0, 0xd0, 0xd0));
        const QRectF at[4] = {QRectF(0, 0, border, out.height()), QRectF(out.width() - border, 0, border, out.height()),
                              QRectF(0, 0, out.width(), border), QRectF(0, out.height() - border, out.width(), border)};
        for (int edge = 0; edge < 4; ++edge)
            painter.drawText(at[edge], Qt::AlignCenter, p.edges.value(edge));
    }
    return out;
}

QVariantMap drawnSection(const scan::Grown &grown, int plane, int slice) {
    const scan::Section cut = scan::section(grown, plane, slice);
    if (cut.width <= 0)
        return {};
    QImage outline(cut.width, cut.height, QImage::Format_Grayscale8);
    for (int row = 0; row < cut.height; ++row) {
        uchar *line = outline.scanLine(row);
        for (int column = 0; column < cut.width; ++column)
            line[column] = cut.mask[qsizetype(row) * cut.width + column] ? 255 : 0;
    }
    QVariantMap map{{"points", QVariantList{QPointF(cut.left, cut.top), QPointF(cut.left + cut.width, cut.top + cut.height)}},
                    {"outline", outline}};
    if (cut.seeded) {
        const int *at = grown.seed;
        const double up = grown.nz - 1 - at[2] + 0.5;
        map["from"] = plane == 0 ? QPointF(at[0] + 0.5, at[1] + 0.5) : plane == 1 ? QPointF(at[0] + 0.5, up) : QPointF(at[1] + 0.5, up);
    }
    return map;
}
