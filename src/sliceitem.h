#pragma once

#include <QColor>
#include <QImage>
#include <QPointF>
#include <QQuickPaintedItem>

// Draws one slice as large as fits, keeping the shape the voxels have in the
// patient rather than in the file: a slice of 1 by 3 mm voxels is drawn three
// times as tall as its pixel count. It can be zoomed into and moved about,
// and draws a ruler between two points of the slice.
class SliceItem : public QQuickPaintedItem {
    Q_OBJECT
    Q_PROPERTY(QImage image READ image WRITE setImage NOTIFY imageChanged)
    Q_PROPERTY(double aspect READ aspect WRITE setAspect NOTIFY aspectChanged)
    // 1 fits the slice to the item.
    Q_PROPERTY(double zoom READ zoom NOTIFY zoomChanged)
    // The ruler's ends in the slice's pixels, what it says, and its color.
    Q_PROPERTY(bool rulerVisible MEMBER m_rulerVisible NOTIFY rulerChanged)
    Q_PROPERTY(QPointF rulerStart MEMBER m_rulerStart NOTIFY rulerChanged)
    Q_PROPERTY(QPointF rulerEnd MEMBER m_rulerEnd NOTIFY rulerChanged)
    Q_PROPERTY(QString rulerLabel MEMBER m_rulerLabel NOTIFY rulerChanged)
    Q_PROPERTY(QColor rulerColor MEMBER m_rulerColor NOTIFY rulerChanged)

public:
    explicit SliceItem(QQuickItem *parent = nullptr);

    QImage image() const { return m_image; }
    void setImage(const QImage &image);
    double aspect() const { return m_aspect; }
    void setAspect(double aspect);
    double zoom() const { return m_zoom; }

    // A point of the item in the slice's pixels, and back.
    Q_INVOKABLE QPointF toImage(double x, double y) const;
    Q_INVOKABLE QPointF fromImage(double column, double row) const;
    // Zooms by a factor, keeping what is under the point where it is.
    Q_INVOKABLE void zoomBy(double factor, double x, double y);
    // Moves the slice by this many pixels of the item.
    Q_INVOKABLE void panBy(double dx, double dy);
    Q_INVOKABLE void resetZoom();

    void paint(QPainter *painter) override;

signals:
    void imageChanged();
    void aspectChanged();
    void zoomChanged();
    void rulerChanged();

private:
    QRectF imageRect() const;
    void keepInView();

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
};
