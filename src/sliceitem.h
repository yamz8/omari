#pragma once

#include <QColor>
#include <QImage>
#include <QPointF>
#include <QQuickPaintedItem>

// Draws one slice as large as fits, keeping the shape the voxels have in the
// patient rather than in the file: a slice of 1 by 3 mm voxels is drawn three
// times as tall as its pixel count. It can be zoomed into and moved about,
// draws a ruler between two points of the slice, and a crosshair through
// one, so that both follow the zoom exactly.
class SliceItem : public QQuickPaintedItem {
    Q_OBJECT
    Q_PROPERTY(QImage image READ image WRITE setImage NOTIFY imageChanged)
    Q_PROPERTY(double aspect READ aspect WRITE setAspect NOTIFY aspectChanged)
    // 1 fits the slice to the item.
    Q_PROPERTY(double zoom READ zoom NOTIFY zoomChanged)
    // How far the slice's centre is from the item's, in the item's pixels.
    Q_PROPERTY(QPointF offset READ offset NOTIFY offsetChanged)
    // The ruler's ends in the slice's pixels, what it says, and its color.
    Q_PROPERTY(bool rulerVisible MEMBER m_rulerVisible NOTIFY rulerChanged)
    Q_PROPERTY(QPointF rulerStart MEMBER m_rulerStart NOTIFY rulerChanged)
    Q_PROPERTY(QPointF rulerEnd MEMBER m_rulerEnd NOTIFY rulerChanged)
    Q_PROPERTY(QString rulerLabel MEMBER m_rulerLabel NOTIFY rulerChanged)
    Q_PROPERTY(QColor rulerColor MEMBER m_rulerColor NOTIFY rulerChanged)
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
    // Takes another item's zoom and offset, so that two items of one size
    // showing slices of one shape show the same part of them.
    Q_INVOKABLE void setView(double zoom, QPointF offset);

    void paint(QPainter *painter) override;

signals:
    void imageChanged();
    void aspectChanged();
    void zoomChanged();
    void offsetChanged();
    void rulerChanged();
    void crosshairChanged();

private:
    QRectF imageRect() const;
    void keepInView();
    void paintCrosshair(QPainter *painter, const QRectF &rect);
    void paintRuler(QPainter *painter);

    QImage m_image;
    // Width over height of the slice as it lies in the patient.
    double m_aspect = 1;
    double m_zoom = 1;
    // How far the slice's center is from the item's, in the item's pixels.
    QPointF m_offset;
    bool m_rulerVisible = false;
    QPointF m_rulerStart;
    QPointF m_rulerEnd;
    QString m_rulerLabel;
    QColor m_rulerColor = Qt::yellow;
    bool m_crosshairVisible = false;
    QPointF m_crosshair;
    QColor m_crosshairColor = Qt::yellow;
};
