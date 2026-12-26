#pragma once

#include <QColor>
#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QImage>
#include <QQuickPaintedItem>
#include <QThreadPool>
#include <QTimer>
#include <QVariantList>

#include <atomic>
#include <memory>

#include "render3d.h"

class Backend;

// Draws the open scan in 3D: its surface, cut open at the point the three
// planes share, which can be turned and zoomed. The picture is drawn on a
// worker thread and never holds up the window: coarse ones one after another
// while the view moves, each of the view as it was when it was started, and
// a fine one when it rests. A fine picture of a view that has gone is
// dropped.
class SolidItem : public QQuickPaintedItem {
    Q_OBJECT
    // The scan, its point and its brightness and contrast are the backend's.
    Q_PROPERTY(QObject *source READ source WRITE setSource NOTIFY sourceChanged)
    // Where the eye is, in degrees, as scan::View3D has it, and how much
    // larger than fitted the scan is drawn.
    Q_PROPERTY(double azimuth READ azimuth NOTIFY viewChanged)
    Q_PROPERTY(double elevation READ elevation NOTIFY viewChanged)
    Q_PROPERTY(double zoom READ zoom NOTIFY viewChanged)
    // Whether the part before the point is cut away, and whether the
    // surface is a faint shell rather than solid.
    Q_PROPERTY(bool cut READ cut WRITE setCut NOTIFY styleChanged)
    Q_PROPERTY(bool glass READ glass WRITE setGlass NOTIFY styleChanged)
    // Whether it turns by itself, slowly, around the head-foot axis.
    Q_PROPERTY(bool spinning READ spinning WRITE setSpinning NOTIFY spinningChanged)
    // What is behind the scan, what is marked is drawn in, and what the
    // letters of the patient's sides are written in.
    Q_PROPERTY(QColor background READ background WRITE setBackground NOTIFY colorsChanged)
    Q_PROPERTY(QColor highlight READ highlight WRITE setHighlight NOTIFY colorsChanged)
    Q_PROPERTY(QColor foreground MEMBER m_foreground NOTIFY colorsChanged)
    // Why there is no picture, as scan::Solid says it: "thin" or "empty".
    Q_PROPERTY(QString problem READ problem NOTIFY problemChanged)
    // Whether the scan is still being made ready.
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    // Whether the picture that shows is the fine one of the view as it is.
    Q_PROPERTY(bool settled READ settled NOTIFY settledChanged)
    // Whether the letters of the patient's sides are in the left corner
    // rather than the right, and how much larger than the application font
    // they are.
    Q_PROPERTY(bool sidesAtLeft MEMBER m_sidesAtLeft NOTIFY colorsChanged)
    Q_PROPERTY(double labelScale MEMBER m_labelScale NOTIFY colorsChanged)
    // How much of the pane's bottom something else has taken, such as a
    // plate of the window's in the corner the letters of the sides are in:
    // the letters are drawn above it.
    Q_PROPERTY(double sidesAbove MEMBER m_sidesAbove NOTIFY colorsChanged)

public:
    explicit SolidItem(QQuickItem *parent = nullptr);
    ~SolidItem() override;

    QObject *source() const;
    void setSource(QObject *source);
    double azimuth() const { return m_azimuth; }
    double elevation() const { return m_elevation; }
    double zoom() const { return m_zoom; }
    bool cut() const { return m_cut; }
    void setCut(bool cut);
    bool glass() const { return m_glass; }
    void setGlass(bool glass);
    bool spinning() const { return m_spinning; }
    void setSpinning(bool spinning);
    QColor background() const { return m_background; }
    void setBackground(const QColor &color);
    QColor highlight() const { return m_highlight; }
    void setHighlight(const QColor &color);
    QString problem() const { return m_problem; }
    bool busy() const { return m_preparing; }
    bool settled() const { return m_settled; }
    // The picture that shows; null until the first is drawn.
    QImage image() const { return m_image; }
    // How many pictures have been shown: fewer than views asked for while
    // the scan turns, since one is drawn at a time and the next is of the
    // newest view.
    int pictures() const { return m_pictures; }
    // The picture that shows, as it was drawn; none before the first.
    Q_INVOKABLE QImage picture() const { return m_image; }

    // The voxels to draw in the highlight color, as boxes of the scan's
    // grid (see scan::MarkBox); none for none.
    void setMarks(const QList<scan::MarkBox> &marks);

    // Turns the scan as a drag by this many pixels does: across turns it
    // around the head-foot axis, and up or down tilts it, never past
    // looking straight down or up.
    Q_INVOKABLE void turnBy(double dx, double dy);
    Q_INVOKABLE void zoomBy(double factor);
    // Back to the view it opens with: from the patient's front left, a
    // little above, fitted.
    Q_INVOKABLE void resetView();
    Q_INVOKABLE void lookFrom(double azimuth, double elevation);
    // The letters of the patient's sides, each a map of its `letter`, where
    // its middle is in the item (`x`, `y`), and how far towards the eye its
    // side is, from -1 to 1 (`near`). Empty when the scan doesn't say how
    // it lies.
    Q_INVOKABLE QVariantList sides() const;

    void paint(QPainter *painter) override;

signals:
    void sourceChanged();
    void viewChanged();
    void styleChanged();
    void spinningChanged();
    void colorsChanged();
    void problemChanged();
    void busyChanged();
    void settledChanged();
    void imageChanged();

protected:
    void geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry) override;
    void itemChange(ItemChange change, const ItemChangeData &value) override;

private:
    // A picture as the worker hands it over.
    struct Drawn {
        QImage image;
        std::shared_ptr<const scan::Solid> solid;
        std::shared_ptr<const scan::Marked> marked;
        QList<scan::MarkBox> marks;
        bool fine = false;
        double seconds = 0;
    };
    // What shows has changed: a coarse picture is drawn at once, and a fine
    // one after it.
    void refresh();
    // Makes the scan ready, if it isn't and the item shows.
    void prepare();
    void takeMarks();
    void finishPreparing();
    void draw(bool fine);
    void finishDrawing();
    scan::View3D view(bool fine) const;
    void setSettled(bool settled);

    Backend *m_backend = nullptr;
    double m_azimuth = 35, m_elevation = 15, m_zoom = 1;
    bool m_cut = true, m_glass = false, m_spinning = false;
    QColor m_background = Qt::black, m_highlight = QColor("#ffd60a"), m_foreground = Qt::white;
    bool m_sidesAtLeft = false;
    double m_labelScale = 1;
    double m_sidesAbove = 0;
    QString m_problem;
    QImage m_image;
    bool m_settled = false;
    int m_pictures = 0;

    // The scan as it is ready for drawing, and which volume of it.
    std::shared_ptr<const scan::Solid> m_solid;
    int m_solidTime = -1;
    QList<scan::MarkBox> m_marks;
    // The marks as they were last made ready, kept so that they are made
    // once.
    QList<scan::MarkBox> m_markedMarks;
    std::shared_ptr<const scan::Marked> m_marked;

    // Where the pictures are drawn and the scan made ready. Both hand parts
    // of their work to the global pool and wait for them, so like the
    // backend's reading they never take one of its threads.
    QThreadPool m_work;
    QFutureWatcher<std::shared_ptr<const scan::Solid>> m_preparer;
    bool m_preparing = false;
    // Set when the item goes, so that it doesn't wait for a scan to be made
    // ready that nothing will draw.
    std::shared_ptr<std::atomic_bool> m_prepareCancel = std::make_shared<std::atomic_bool>(false);
    // Whether what is being made ready is still what the backend shows.
    bool m_prepareAgain = false;
    QFutureWatcher<Drawn> m_drawer;
    bool m_drawing = false;
    // Whether the one being drawn is a fine one.
    bool m_drawingFine = false;
    // Whether the view changed while a picture was being drawn, so that
    // another is due, and how to tell the one being drawn to stop.
    bool m_wanted = false;
    std::shared_ptr<std::atomic_bool> m_cancel;
    // How much smaller than the item a coarse picture is, kept so that one
    // takes about a thirtieth of a second on this computer.
    double m_coarse = 0.4;
    QTimer m_spin;
    QElapsedTimer m_spun;
};
