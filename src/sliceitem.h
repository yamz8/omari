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
    // The part of the slice that holds the patient, as fractions of its
    // width and height. A slice that isn't zoomed or moved is fitted to it,
    // so that the air around a head takes no room from it.
    Q_PROPERTY(QRectF content READ content WRITE setContent NOTIFY contentChanged)
    // 1 fits the whole slice to the item.
    Q_PROPERTY(double zoom READ zoom NOTIFY zoomChanged)
    // Whether the slice is as resetZoom leaves it, fitted to its content.
    Q_PROPERTY(bool fitted READ fitted NOTIFY fittedChanged)
    // The measurements to draw, each a map as Measurements::items gives it,
    // in the slice's pixels, with what its label says: `label`, a list of
    // lines, and `brief`, one short line for when there is no room for them.
    // A grown volume is drawn where it crosses the slice, from what
    // drawnSection gives (picture.h).
    Q_PROPERTY(QVariantList annotations MEMBER m_annotations NOTIFY annotationsChanged)
    Q_PROPERTY(QColor annotationColor MEMBER m_annotationColor NOTIFY annotationsChanged)
    // The rounding of the labels' corners.
    Q_PROPERTY(double labelRadius MEMBER m_labelRadius NOTIFY annotationsChanged)
    // How much larger than the application font the labels' text is, as
    // the window's text is: it follows the desktop's size.
    Q_PROPERTY(double labelScale MEMBER m_labelScale NOTIFY annotationsChanged)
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
    QRectF content() const { return m_content; }
    void setContent(const QRectF &content);
    double zoom() const { return m_zoom; }
    bool fitted() const { return m_fitted; }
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
    // handles come first, then the others' handles, then the labels. With
    // `inside`, a point inside a grown volume's outline catches it too, last
    // of all, as its label would.
    Q_INVOKABLE QVariantMap hit(double x, double y, bool inside = false) const;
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
    void contentChanged();
    void fittedChanged();
    void annotationsChanged();
    void offsetChanged();
    void crosshairChanged();

protected:
    void geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry) override;

private:
    QRectF imageRect() const;
    void keepInView();
    // Fits the slice to its content, if it is still as resetZoom left it.
    void fit();
    void setFitted(bool fitted);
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
        // A grown volume's voxels on the slice, a pixel each, in the box
        // its two points span; and its seed, when it is on the slice.
        QImage outline;
        bool seeded = false;
        QPointF seed;
    };
    // The annotations in the item's pixels, the selected one first, with
    // their labels laid out so that none covers another.
    QList<Shape> shapes() const;
    // Where a label of this size may go near its measurement, best first,
    // as top-left corners.
    QList<QPointF> labelSpots(const Shape &shape, QSizeF size) const;
    void paintShape(QPainter *painter, const Shape &shape);
    void paintVolume(QPainter *painter, const Shape &shape);
    QFont labelFont() const;

    QImage m_image;
    // Width over height of the slice as it lies in the patient.
    double m_aspect = 1;
    double m_margin = 0;
    double m_zoom = 1;
    QRectF m_content{0, 0, 1, 1};
    bool m_fitted = true;
    // How far the slice's center is from the item's, in the item's pixels.
    QPointF m_offset;
    QVariantList m_annotations;
    QVariantList m_avoid;
    QColor m_annotationColor = Qt::yellow;
    double m_labelRadius = 0;
    double m_labelScale = 1;
    bool m_crosshairVisible = false;
    QPointF m_crosshair;
    QColor m_crosshairColor = Qt::yellow;
};
