#pragma once

#include <QImage>
#include <QQuickPaintedItem>

// Draws one slice as large as fits, keeping the shape the voxels have in the
// patient rather than in the file: a slice of 1 by 3 mm voxels is drawn three
// times as tall as its pixel count.
class SliceItem : public QQuickPaintedItem {
    Q_OBJECT
    Q_PROPERTY(QImage image READ image WRITE setImage NOTIFY imageChanged)
    Q_PROPERTY(double aspect READ aspect WRITE setAspect NOTIFY aspectChanged)

public:
    explicit SliceItem(QQuickItem *parent = nullptr) : QQuickPaintedItem(parent) {}

    QImage image() const { return m_image; }
    void setImage(const QImage &image);
    double aspect() const { return m_aspect; }
    void setAspect(double aspect);

    void paint(QPainter *painter) override;

signals:
    void imageChanged();
    void aspectChanged();

private:
    QImage m_image;
    // Width over height of the slice as it lies in the patient.
    double m_aspect = 1;
};
