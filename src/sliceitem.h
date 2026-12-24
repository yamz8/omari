#pragma once

#include <QColor>
#include <QFont>
#include <QImage>
#include <QPointF>
#include <QQuickPaintedItem>
#include <QRectF>
#include <QVariantList>

// Draws one slice as large as fits, keeping the shape the voxels have in the
// patient rather than in the file: a slice of 1 by 3 mm voxels is drawn three
// times as tall as its pixel count. It can be zoomed into and moved about,
// draws the measurements made on the slice, and a crosshair through one of
// its points, so that they follow the zoom exactly.
class SliceItem : public QQuickPaintedItem {
    Q_OBJECT
    Q_PROPERTY(QImage image READ image WRITE setImage NOTIFY imageChanged)
    Q_PROPERTY(double aspect READ aspect WRITE setAspect NOTIFY aspectChanged)
    // The room left around a slice that is fitted, not zoomed.
    Q_PROPERTY(double margin READ margin WRITE setMargin NOTIFY marginChanged)
    // 1 fits the slice to the item.
    Q_PROPERTY(double zoom READ zoom NOTIFY zoomChanged)
    // The measurements to draw, each a map as Measurements::items gives it,
    // in the slice's pixels, with what its label says: `label`, a list of
    // lines, and `brief`, one short line for when there is no room for them.
    Q_PROPERTY(QVariantList annotations MEMBER m_annotations NOTIFY annotationsChanged)
    Q_PROPERTY(QColor annotationColor MEMBER m_annotationColor NOTIFY annotationsChanged)
    // The rounding of the labels' corners.
    Q_PROPERTY(double labelRadius MEMBER m_labelRadius NOTIFY annotationsChanged)
    // What else is drawn over the item, such as plates of text, as rects in
    // its pixels: the labels keep clear of them where there is room.
    Q_PROPERTY(QVariantList avoid MEMBER m_avoid NOTIFY annotationsChanged)
    // How far the slice's centre is from the item's, in the item's pixels.
    Q_PROPERTY(QPointF offset READ offset NOTIFY offsetChanged)
    // The crosshair's middle in the slice's pixels, and its color.
    Q_PROPERTY(bool crosshairVisible MEMBER m_crosshairVisible NOTIFY crosshairChanged)
    Q_PROPERTY(QPointF crosshair MEMBER m_crosshair NOTIFY crosshairChanged)
    Q_PROPERTY(QColor crosshairColor MEMBER m_crosshairColor NOTIFY crosshairChanged)

public:
    explicit SliceItem(QQuickItem *parent = nullptr);

    QImage image() const { return m_image; }
    void setImage(const QImage &image);
    double aspect() const { return m_aspect; }
    void setAspect(double aspect);
    double margin() const { return m_margin; }
    void setMargin(double margin);
    double zoom() const { return m_zoom; }
    QPointF offset() const { return m_offset; }

    // A point of the item in the slice's pixels, and back.
    Q_INVOKABLE QPointF toImage(double x, double y) const;
    Q_INVOKABLE QPointF fromImage(double column, double row) const;
    // Zooms by a factor, keeping what is under the point where it is.
    Q_INVOKABLE void zoomBy(double factor, double x, double y);
    // Moves the slice by this many pixels of the item.
    Q_INVOKABLE void panBy(double dx, double dy);
    Q_INVOKABLE void resetZoom();
    // The measurement under a point of the item: a map of its index and the
    // handle there (-1 on its label), or empty. The selected measurement's
    // handles come first, then the others' handles, then the labels.
    Q_INVOKABLE QVariantMap hit(double x, double y) const;
    // Takes another item's zoom and offset, so that two items of one size
    // showing slices of one shape show the same part of them.
    Q_INVOKABLE void setView(double zoom, QPointF offset);
    // Where the labels are drawn, as rects in the item's pixels.
    Q_INVOKABLE QVariantList labelPlates() const;

    void paint(QPainter *painter) override;

signals:
    void imageChanged();
    void aspectChanged();
    void marginChanged();
    void zoomChanged();
    void annotationsChanged();
    void offsetChanged();
    void crosshairChanged();

private:
    QRectF imageRect() const;
    void keepInView();
    void paintCrosshair(QPainter *painter, const QRectF &rect);
    // A measurement as it is drawn: its points and handles in the item's
    // pixels, and where its label goes, if anywhere.
    struct Shape {
        int index = -1;
        QString kind;
        bool selected = false;
        QList<QPointF> points;
        QList<QPointF> handles;
        QStringList label;
        QString brief;
        QRectF plate;
    };
    // The annotations in the item's pixels, the selected one first, with
    // their labels laid out so that none covers another.
    QList<Shape> shapes() const;
    // Where a label of this size may go near its measurement, best first,
    // as top-left corners.
    QList<QPointF> labelSpots(const Shape &shape, QSizeF size) const;
    void paintShape(QPainter *painter, const Shape &shape);
    QFont labelFont() const;

    QImage m_image;
    // Width over height of the slice as it lies in the patient.
    double m_aspect = 1;
    double m_margin = 0;
    double m_zoom = 1;
    // How far the slice's center is from the item's, in the item's pixels.
    QPointF m_offset;
    QVariantList m_annotations;
    QVariantList m_avoid;
    QColor m_annotationColor = Qt::yellow;
    double m_labelRadius = 0;
    bool m_crosshairVisible = false;
    QPointF m_crosshair;
    QColor m_crosshairColor = Qt::yellow;
};
