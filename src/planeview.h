#pragma once

#include <QImage>
#include <QObject>
#include <QPointF>
#include <QRectF>
#include <QSize>

#include <array>

class Backend;

// One of the three planes the scan is cut in, as a pane shows it: the slice
// through the shared point, its picture, and where the point lies in it. The
// backend owns the state and this reads it, so that a pane binds to one
// object. The picture is drawn only while a pane shows it, and again only
// when what it shows has changed.
class PlaneView : public QObject {
    Q_OBJECT
    // 0 is axial, 1 coronal, 2 sagittal.
    Q_PROPERTY(int plane READ plane CONSTANT)
    // What the plane's pane shows: the first scan, or with a second open,
    // the two as backend.compareMode says.
    Q_PROPERTY(QImage image READ image NOTIFY imageChanged)
    // The second scan alone, for the pane beside the first's when the two
    // show side by side; drawn only then.
    Q_PROPERTY(QImage secondImage READ secondImage NOTIFY secondImageChanged)
    // Width over height of the slice as it lies in the patient.
    Q_PROPERTY(double aspect READ aspect NOTIFY scanChanged)
    // The part of the slice that holds the patient, as fractions of its
    // width and height; all of it where that can't be told.
    Q_PROPERTY(QRectF content READ content NOTIFY scanChanged)
    Q_PROPERTY(int sliceCount READ sliceCount NOTIFY scanChanged)
    Q_PROPERTY(int slice READ slice NOTIFY pointChanged)
    // The shared point in the slice's pixels, at the middle of its voxel.
    Q_PROPERTY(QPointF crosshair READ crosshair NOTIFY pointChanged)
    // The side of the patient at each edge of the slice (R, L, A, P, S, I),
    // or empty when the scan doesn't say how it lies.
    Q_PROPERTY(QString leftEdge READ leftEdge NOTIFY scanChanged)
    Q_PROPERTY(QString rightEdge READ rightEdge NOTIFY scanChanged)
    Q_PROPERTY(QString topEdge READ topEdge NOTIFY scanChanged)
    Q_PROPERTY(QString bottomEdge READ bottomEdge NOTIFY scanChanged)

public:
    PlaneView(int plane, Backend *backend);

    int plane() const { return m_plane; }
    QImage image() const { return m_image; }
    QImage secondImage() const { return m_secondImage; }
    double aspect() const;
    QRectF content() const;
    int sliceCount() const;
    int slice() const;
    QPointF crosshair() const;
    QString leftEdge() const { return edge(0); }
    QString rightEdge() const { return edge(1); }
    QString topEdge() const { return edge(2); }
    QString bottomEdge() const { return edge(3); }

    // The slice's size in pixels, one per voxel.
    QSize size() const;
    // Whether a point of the slice, in its pixels, lies on it.
    bool contains(double column, double row) const;
    // The voxel under a point of the slice, as x, y and z; a point off the
    // slice takes the nearest voxel at its edge.
    std::array<int, 3> voxelAt(double column, double row) const;
    // The size in millimeters of one pixel of the slice, across and down.
    QSizeF pixelSize() const;

signals:
    void imageChanged();
    void secondImageChanged();
    void pointChanged();
    void scanChanged();

private:
    friend class Backend;
    // What the picture shows has changed: drawn again now if a pane shows
    // it, or once one does.
    void invalidate();
    // Draws the picture if it is out of date and shown.
    void refresh();
    QString edge(int side) const;

    int m_plane;
    Backend *m_backend;
    QImage m_image;
    bool m_stale = true;
    QImage m_secondImage;
    bool m_secondStale = true;
};
