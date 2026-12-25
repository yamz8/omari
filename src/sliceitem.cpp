#include "sliceitem.h"

#include <QFontMetricsF>
#include <QGuiApplication>
#include <QPainter>
#include <QPainterPath>
#include <QPen>

#include <algorithm>
#include <cmath>

SliceItem::SliceItem(QQuickItem *parent) : QQuickPaintedItem(parent) {
    connect(this, &SliceItem::annotationsChanged, this, [this] { update(); });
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
    fit();
    update();
}

void SliceItem::setContent(const QRectF &content) {
    const QRectF within = content.intersected(QRectF(0, 0, 1, 1));
    const QRectF to = within.width() > 0 && within.height() > 0 ? within : QRectF(0, 0, 1, 1);
    if (to == m_content)
        return;
    m_content = to;
    emit contentChanged();
    fit();
    update();
}

void SliceItem::geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry) {
    QQuickPaintedItem::geometryChange(newGeometry, oldGeometry);
    if (newGeometry.size() == oldGeometry.size())
        return;
    if (m_fitted) {
        fit();
        return;
    }
    // A slice the user zoomed or moved keeps showing the same part of the
    // patient: its shift is in pixels, so it grows and shrinks with the
    // slice, which is drawn as large as the room allows.
    auto across = [this](const QSizeF &size) {
        const double w = std::max(0.0, size.width() - 2 * m_margin), h = std::max(0.0, size.height() - 2 * m_margin);
        return std::min(w, h * m_aspect);
    };
    const double before = across(oldGeometry.size()), after = across(newGeometry.size());
    const QPointF old = m_offset;
    if (before > 0 && after > 0)
        m_offset *= after / before;
    keepInView();
    if (m_offset != old)
        emit offsetChanged();
    update();
}

void SliceItem::setFitted(bool fitted) {
    if (fitted == m_fitted)
        return;
    m_fitted = fitted;
    emit fittedChanged();
}

void SliceItem::fit() {
    if (!m_fitted)
        return;
    // The whole slice at its size of 1, and how much larger its content can
    // be drawn in the same room. A content that is nearly all of the slice
    // is left as the whole slice, and none is blown up beyond recognition.
    const double roomWidth = std::max(0.0, width() - 2 * m_margin), roomHeight = std::max(0.0, height() - 2 * m_margin);
    double w = roomWidth, h = w / m_aspect;
    if (h > roomHeight) {
        h = roomHeight;
        w = h * m_aspect;
    }
    double zoom = 1;
    QPointF offset;
    if (w > 0 && h > 0) {
        zoom = std::min({roomWidth / (m_content.width() * w), roomHeight / (m_content.height() * h), 3.0});
        if (zoom < 1.08)
            zoom = 1;
        else
            offset = QPointF((0.5 - m_content.center().x()) * w * zoom, (0.5 - m_content.center().y()) * h * zoom);
        // The slice's own edge shows against the black around it, so it is
        // never left inside the view on one side while the other is cut: a
        // slice that fits across stays in the middle, and a larger one
        // covers the view from side to side.
        auto held = [](double shift, double drawn, double room) {
            const double most = std::max(0.0, (drawn - room) / 2);
            return std::clamp(shift, -most, most);
        };
        offset = QPointF(held(offset.x(), w * zoom, width()), held(offset.y(), h * zoom, height()));
    }
    if (qFuzzyCompare(zoom, m_zoom) && (offset - m_offset).manhattanLength() < 0.01)
        return;
    const bool zoomed = !qFuzzyCompare(zoom, m_zoom);
    m_zoom = zoom;
    m_offset = offset;
    if (zoomed)
        emit zoomChanged();
    emit offsetChanged();
    update();
}

void SliceItem::setMargin(double margin) {
    if (margin < 0 || margin == m_margin)
        return;
    m_margin = margin;
    emit marginChanged();
    fit();
    update();
}

QRectF SliceItem::imageRect() const {
    double w = std::max(0.0, width() - 2 * m_margin);
    double h = w / m_aspect;
    if (h > height() - 2 * m_margin) {
        h = std::max(0.0, height() - 2 * m_margin);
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
    setFitted(false);
    keepInView();
    emit zoomChanged();
    emit offsetChanged();
    update();
}

void SliceItem::panBy(double dx, double dy) {
    if (m_zoom <= 1)
        return;
    m_offset += QPointF(dx, dy);
    setFitted(false);
    keepInView();
    emit offsetChanged();
    update();
}

void SliceItem::resetZoom() {
    setFitted(true);
    fit();
}

void SliceItem::setView(double zoom, QPointF offset) {
    zoom = std::clamp(zoom, 1.0, 32.0);
    // It shows what another item shows, whatever its own content, also when
    // that is what it showed already.
    setFitted(false);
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
    // Zoomed far in, voxels show as the squares they are, not as a blur. A
    // slice that only fills the window isn't zoomed, however coarse it is.
    painter->setRenderHint(QPainter::SmoothPixmapTransform, m_zoom <= 1 || rect.width() / m_image.width() < 16);
    painter->drawImage(rect, m_image);
    if (m_crosshairVisible)
        paintCrosshair(painter, rect);
    if (m_annotations.isEmpty())
        return;
    // The selected measurement is drawn last, over the others, and every
    // label over every line.
    const QList<Shape> all = shapes();
    for (auto it = all.crbegin(); it != all.crend(); ++it)
        paintShape(painter, *it);
    painter->setFont(labelFont());
    const double line = QFontMetricsF(painter->font()).height();
    // The plates are dark whatever the theme, so a light theme's dark
    // accent is lifted until it reads on them.
    QColor text = m_annotationColor;
    if (text.lightnessF() < 0.6)
        text = QColor::fromHslF(text.hslHueF(), text.hslSaturationF(), 0.72);
    for (auto it = all.crbegin(); it != all.crend(); ++it) {
        if (it->plate.isNull())
            continue;
        painter->setPen(it->selected ? QPen(m_annotationColor, 1) : QPen(Qt::NoPen));
        painter->setBrush(QColor(0, 0, 0, 200));
        painter->drawRoundedRect(it->plate.adjusted(0.5, 0.5, -0.5, -0.5), m_labelRadius, m_labelRadius);
        painter->setPen(text);
        QRectF row(it->plate.left(), it->plate.top() + 3, it->plate.width(), line);
        for (const QString &text : it->label) {
            painter->drawText(row, Qt::AlignCenter, text);
            row.translate(0, line);
        }
    }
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


QFont SliceItem::labelFont() const {
    QFont font = QGuiApplication::font();
    if (m_labelScale > 0 && m_labelScale != 1) {
        if (font.pointSizeF() > 0)
            font.setPointSizeF(font.pointSizeF() * m_labelScale);
        else
            font.setPixelSize(std::max(1, int(std::lround(font.pixelSize() * m_labelScale))));
    }
    font.setBold(true);
    return font;
}

QList<SliceItem::Shape> SliceItem::shapes() const {
    QList<Shape> list;
    for (const QVariant &value : m_annotations) {
        const QVariantMap map = value.toMap();
        Shape shape;
        shape.index = map.value("index").toInt();
        shape.kind = map.value("kind").toString();
        shape.selected = map.value("selected").toBool();
        for (const QVariant &point : map.value("points").toList())
            shape.points << fromImage(point.toPointF().x(), point.toPointF().y());
        for (const QVariant &point : map.value("handles").toList())
            shape.handles << fromImage(point.toPointF().x(), point.toPointF().y());
        if (shape.points.size() < (shape.kind == "angle" ? 3 : 2))
            continue;
        if (shape.kind == "volume") {
            shape.outline = map.value("outline").value<QImage>();
            if (shape.outline.isNull())
                continue;
            shape.seeded = map.contains("from");
            if (shape.seeded)
                shape.seed = fromImage(map.value("from").toPointF().x(), map.value("from").toPointF().y());
        }
        shape.label = map.value("label").toStringList();
        shape.label.removeAll(QString());
        shape.brief = map.value("brief").toString();
        if (shape.selected)
            list.prepend(shape);
        else
            list.append(shape);
    }
    // After the selected one, the newest first: it is the one most likely
    // being looked at.
    std::reverse(list.begin() + (list.isEmpty() || !list.first().selected ? 0 : 1), list.end());

    // Each label goes in the first of a few places near its measurement
    // where it covers no label already placed and nothing in `avoid`, and
    // stays inside the item: one that also leaves the other measurements'
    // lines in sight, if there is one. A place under something to avoid is also tried
    // moved just clear of it. The selected one is placed first and always
    // shows in full, if need be where it covers what it would rather not; a
    // crowded other one falls back to its brief line, and shows no label at
    // all when even that has no room, as happens zoomed far out.
    const QFontMetricsF metrics(labelFont());
    const double line = metrics.height();
    QList<QRectF> avoid;
    for (const QVariant &value : m_avoid) {
        const QRectF rect = value.toRectF();
        if (rect.isValid() && rect.intersects(QRectF(0, 0, width(), height())))
            avoid << rect;
    }
    QList<QRectF> placed;
    auto clearOf = [](const QList<QRectF> &rects, const QRectF &plate) {
        return std::none_of(rects.cbegin(), rects.cend(),
                            [&](const QRectF &other) { return other.adjusted(-2, -2, 2, 2).intersects(plate); });
    };
    auto free = [&](const QRectF &plate) { return clearOf(placed, plate) && clearOf(avoid, plate); };
    // The margin is where the letters of the patient's sides are.
    const double edge = m_margin;
    auto inside = [&](QRectF plate) {
        plate.moveLeft(std::clamp(plate.left(), edge, std::max(edge, width() - edge - plate.width())));
        plate.moveTop(std::clamp(plate.top(), edge, std::max(edge, height() - edge - plate.height())));
        return plate;
    };
    // Every measurement's lines, as points close enough together that no
    // label fits between two, each with its measurement's place in the list.
    QList<QPair<qsizetype, QPointF>> drawn;
    for (qsizetype at = 0; at < list.size(); ++at) {
        const Shape &shape = std::as_const(list)[at];
        const QList<QPointF> &p = shape.points;
        if (shape.kind == "region" || shape.kind == "volume") {
            // A volume's outline is taken for the ellipse in its box, which
            // is near enough for keeping a label off it.
            const QRectF box = QRectF(p[0], p[1]).normalized();
            for (int i = 0; i < 64; ++i)
                drawn << qMakePair(at, box.center() + QPointF(std::cos(i * M_PI / 32) * box.width() / 2,
                                                                       std::sin(i * M_PI / 32) * box.height() / 2));
            continue;
        }
        for (qsizetype i = 0; i + 1 < p.size() && i < (shape.kind == "angle" ? 2 : 1); ++i) {
            const QPointF along = p[i + 1] - p[i];
            const int steps = std::clamp(int(std::hypot(along.x(), along.y()) / 8), 1, 400);
            for (int step = 0; step <= steps; ++step)
                drawn << qMakePair(at, p[i] + along * step / steps);
        }
    }
    for (qsizetype at = 0; at < list.size(); ++at) {
        Shape &shape = list[at];
        auto coversNoLine = [&](const QRectF &plate) {
            return std::none_of(drawn.cbegin(), drawn.cend(), [&](const QPair<qsizetype, QPointF> &point) {
                return point.first != at && plate.adjusted(-3, -3, 3, 3).contains(point.second);
            });
        };
        QList<QStringList> choices;
        if (!shape.label.isEmpty())
            choices << shape.label;
        if (!shape.selected && !shape.brief.isEmpty() && shape.label != QStringList{shape.brief})
            choices << QStringList{shape.brief};
        shape.label.clear();
        for (const QStringList &lines : std::as_const(choices)) {
            double wide = 0;
            for (const QString &text : lines)
                wide = std::max(wide, metrics.horizontalAdvance(text));
            const QSizeF size(std::ceil(wide) + 12, std::ceil(lines.size() * line) + 6);
            QList<QRectF> spots;
            for (const QPointF &spot : labelSpots(shape, size))
                spots << inside(QRectF(spot, size));
            const qsizetype near = spots.size();
            for (qsizetype i = 0; i < near; ++i)
                for (const QRectF &other : std::as_const(avoid)) {
                    const QRectF spot = spots[i];
                    if (!other.adjusted(-2, -2, 2, 2).intersects(spot))
                        continue;
                    spots << inside(spot.translated(0, other.bottom() + 4 - spot.top()))
                          << inside(spot.translated(0, other.top() - 4 - spot.bottom()))
                          << inside(spot.translated(other.left() - 4 - spot.right(), 0))
                          << inside(spot.translated(other.right() + 4 - spot.left(), 0));
                }
            auto spot = std::find_if(spots.cbegin(), spots.cend(), [&](const QRectF &plate) { return free(plate) && coversNoLine(plate); });
            if (spot == spots.cend())
                spot = std::find_if(spots.cbegin(), spots.cend(), free);
            if (spot == spots.cend() && shape.selected)
                spot = std::find_if(spots.cbegin(), spots.cend(), [&](const QRectF &plate) { return clearOf(placed, plate); });
            if (spot != spots.cend() || (shape.selected && !spots.isEmpty())) {
                shape.plate = spot != spots.cend() ? *spot : spots.first();
                shape.label = lines;
                placed << shape.plate;
                break;
            }
        }
    }
    return list;
}

QList<QPointF> SliceItem::labelSpots(const Shape &shape, QSizeF size) const {
    const double gap = 10;
    const QList<QPointF> &p = shape.points;
    if (shape.kind == "region" || shape.kind == "volume") {
        // Below the ellipse, above it, then beside it.
        const QRectF box = QRectF(p[0], p[1]).normalized();
        return {QPointF(box.center().x() - size.width() / 2, box.bottom() + 6),
                QPointF(box.center().x() - size.width() / 2, box.top() - 6 - size.height()),
                QPointF(box.right() + 6, box.center().y() - size.height() / 2),
                QPointF(box.left() - 6 - size.width(), box.center().y() - size.height() / 2)};
    }
    // A ruler's label sits by the end drawn last; an angle's by its vertex,
    // first on the side away from both arms, where it covers neither.
    const QPointF at = p[1];
    QList<QPointF> spots;
    if (shape.kind == "angle") {
        auto unit = [](QPointF v) {
            const double length = std::hypot(v.x(), v.y());
            return length > 0 ? v / length : QPointF();
        };
        const QPointF away = -unit(unit(p[0] - at) + unit(p[2] - at));
        if (!away.isNull()) {
            const QPointF middle = at + away * (gap + std::hypot(size.width(), size.height()) / 2);
            spots << middle - QPointF(size.width() / 2, size.height() / 2);
        }
    }
    spots << at + QPointF(gap, gap) << at + QPointF(-gap - size.width(), gap) << at + QPointF(gap, -gap - size.height())
          << at + QPointF(-gap - size.width(), -gap - size.height());
    return spots;
}

void SliceItem::paintVolume(QPainter *painter, const Shape &shape) {
    // The voxels themselves: a faint wash over each, and a line along every
    // side a voxel inside shares with one outside, so the outline is the
    // edge of exactly what was measured.
    const QImage &in = shape.outline;
    const QRectF box(shape.points[0], shape.points[1]);
    const int columns = in.width(), rows = in.height();
    const double across = box.width() / columns, down = box.height() / rows;
    auto inside = [&](int column, int row) {
        return column >= 0 && row >= 0 && column < columns && row < rows && in.constScanLine(row)[column] != 0;
    };
    auto x = [&](int column) { return box.left() + column * across; };
    auto y = [&](int row) { return box.top() + row * down; };
    // Only what the item shows is drawn: zoomed in, most of it is out of sight.
    const int firstRow = std::max(0, int(std::floor((0 - box.top()) / down)) - 1);
    const int lastRow = std::min(rows - 1, int(std::ceil((height() - box.top()) / down)) + 1);

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, false);
    QColor wash = m_annotationColor;
    wash.setAlphaF(shape.selected ? 0.3f : 0.18f);
    QPainterPath path;
    for (int row = firstRow; row <= lastRow; ++row) {
        // Runs of voxels along the row: filled, and edged above and below
        // where the row beside them has none.
        for (int column = 0; column < columns;) {
            if (!inside(column, row)) {
                ++column;
                continue;
            }
            int end = column;
            while (inside(end, row))
                ++end;
            painter->fillRect(QRectF(QPointF(x(column), y(row)), QPointF(x(end), y(row + 1))), wash);
            column = end;
        }
        for (int side = 0; side < 2; ++side) {
            const int beside = side == 0 ? row - 1 : row + 1;
            for (int column = 0; column < columns;) {
                if (!inside(column, row) || inside(column, beside)) {
                    ++column;
                    continue;
                }
                int end = column;
                while (inside(end, row) && !inside(end, beside))
                    ++end;
                path.moveTo(x(column), y(row + side));
                path.lineTo(x(end), y(row + side));
                column = end;
            }
        }
        for (int column = 0; column < columns; ++column) {
            if (!inside(column, row))
                continue;
            if (!inside(column - 1, row)) {
                path.moveTo(x(column), y(row));
                path.lineTo(x(column), y(row + 1));
            }
            if (!inside(column + 1, row)) {
                path.moveTo(x(column + 1), y(row));
                path.lineTo(x(column + 1), y(row + 1));
            }
        }
    }
    painter->setRenderHint(QPainter::Antialiasing);
    painter->setBrush(Qt::NoBrush);
    painter->setPen(QPen(QColor(0, 0, 0, 120), 4, Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin));
    painter->drawPath(path);
    painter->setPen(QPen(m_annotationColor, 2, Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin));
    painter->drawPath(path);
    // The selected one shows where it was grown from, as the others show
    // their handles.
    if (shape.selected && shape.seeded) {
        painter->setPen(QPen(m_annotationColor, 1.5));
        painter->setBrush(QColor(0, 0, 0, 200));
        painter->drawRect(QRectF(shape.seed - QPointF(3.5, 3.5), QSizeF(7, 7)));
    }
    painter->restore();
}

void SliceItem::paintShape(QPainter *painter, const Shape &shape) {
    if (shape.kind == "volume") {
        paintVolume(painter, shape);
        return;
    }
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    QColor color = m_annotationColor;
    // The handles tell the selected one apart, so every line is as strong:
    // a thinner one is lost over an overlay in color.
    const double width = 2;
    QPainterPath path;
    const QList<QPointF> &p = shape.points;
    if (shape.kind == "region") {
        path.addEllipse(QRectF(p[0], p[1]).normalized());
    } else if (shape.kind == "angle") {
        path.moveTo(p[0]);
        path.lineTo(p[1]);
        path.lineTo(p[2]);
        // A small arc at the vertex shows which of the two angles is meant.
        const QPointF a = p[0] - p[1], b = p[2] - p[1];
        const double radius = std::min({18.0, std::hypot(a.x(), a.y()) / 2, std::hypot(b.x(), b.y()) / 2});
        if (radius > 4) {
            // QPainter's angles run counterclockwise, with y up.
            const double from = std::atan2(-a.y(), a.x()) * 180 / M_PI;
            double sweep = std::atan2(-b.y(), b.x()) * 180 / M_PI - from;
            if (sweep > 180)
                sweep -= 360;
            if (sweep < -180)
                sweep += 360;
            const QRectF around(p[1].x() - radius, p[1].y() - radius, 2 * radius, 2 * radius);
            path.arcMoveTo(around, from);
            path.arcTo(around, from, sweep);
        }
    } else {
        path.moveTo(p[0]);
        path.lineTo(p[1]);
    }
    painter->setBrush(Qt::NoBrush);
    // A dark edge under every line keeps it in sight over bright tissue.
    painter->setPen(QPen(QColor(0, 0, 0, 120), width + 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter->drawPath(path);
    painter->setPen(QPen(color, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter->drawPath(path);

    if (shape.selected) {
        // The handles that can be dragged, as small squares.
        painter->setPen(QPen(m_annotationColor, 1.5));
        painter->setBrush(QColor(0, 0, 0, 200));
        for (const QPointF &handle : shape.handles)
            painter->drawRect(QRectF(handle - QPointF(3.5, 3.5), QSizeF(7, 7)));
    } else if (shape.kind != "region") {
        painter->setPen(Qt::NoPen);
        painter->setBrush(color);
        for (const QPointF &handle : shape.handles)
            painter->drawEllipse(handle, 2.5, 2.5);
    }
    painter->restore();
}

QVariantList SliceItem::labelPlates() const {
    QVariantList plates;
    if (m_image.isNull())
        return plates;
    for (const Shape &shape : shapes())
        if (!shape.plate.isNull())
            plates << shape.plate;
    return plates;
}

QVariantMap SliceItem::hit(double x, double y, bool inside) const {
    if (m_image.isNull() || m_annotations.isEmpty())
        return {};
    const QPointF at(x, y);
    const QList<Shape> all = shapes();
    // A handle is easier to catch than it is to see. An unselected region
    // shows no handles, so has none to catch.
    const double reach = 8;
    for (const Shape &shape : all) {
        if (!shape.selected && shape.kind == "region")
            continue;
        for (int i = 0; i < shape.handles.size(); ++i) {
            const QPointF d = shape.handles[i] - at;
            if (std::hypot(d.x(), d.y()) <= reach)
                return {{"index", shape.index}, {"handle", i}};
        }
    }
    for (const Shape &shape : all)
        if (shape.plate.contains(at))
            return {{"index", shape.index}, {"handle", -1}};
    if (!inside)
        return {};
    for (const Shape &shape : all) {
        const QRectF box(shape.points[0], shape.points[1]);
        if (shape.kind != "volume" || !box.contains(at))
            continue;
        const int column = std::min(int((at.x() - box.left()) / box.width() * shape.outline.width()), shape.outline.width() - 1);
        const int row = std::min(int((at.y() - box.top()) / box.height() * shape.outline.height()), shape.outline.height() - 1);
        if (shape.outline.constScanLine(row)[column] != 0)
            return {{"index", shape.index}, {"handle", -1}};
    }
    return {};
}
