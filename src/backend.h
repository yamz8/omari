#pragma once

#include <QFutureWatcher>
#include <QImage>
#include <QObject>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>

#include "volume.h"

class FilePicker;

// The scan that is open and the view onto it: which plane, which slice, and
// how its intensities map to gray. It never writes to the scan.
class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool loaded READ loaded NOTIFY scanChanged)
    Q_PROPERTY(QString fileName READ fileName NOTIFY scanChanged)
    Q_PROPERTY(QString description READ description NOTIFY scanChanged)
    Q_PROPERTY(int columns READ columns NOTIFY scanChanged)
    Q_PROPERTY(int rows READ rows NOTIFY scanChanged)
    Q_PROPERTY(int depth READ depth NOTIFY scanChanged)
    Q_PROPERTY(double spacingX READ spacingX NOTIFY scanChanged)
    Q_PROPERTY(double spacingY READ spacingY NOTIFY scanChanged)
    Q_PROPERTY(double spacingZ READ spacingZ NOTIFY scanChanged)
    // The series found beside the open one, each a map of id, number,
    // description, modality, images, columns and rows; and which is open.
    Q_PROPERTY(QVariantList series READ series NOTIFY scanChanged)
    Q_PROPERTY(int seriesIndex READ seriesIndex NOTIFY scanChanged)
    // How many volumes a time series holds.
    Q_PROPERTY(int volumeCount READ volumeCount NOTIFY scanChanged)
    // What the file says about the patient, the study and the acquisition:
    // maps of key and value, in the order volume.h lists them. The window
    // turns each key into a label and each value into the user's language.
    Q_PROPERTY(QVariantList details READ details NOTIFY scanChanged)
    // Where the centre of the first voxel lies in the patient, in millimeters
    // along left, posterior and superior; only meaningful when located.
    Q_PROPERTY(bool located READ located NOTIFY scanChanged)
    Q_PROPERTY(QVariantList origin READ origin NOTIFY scanChanged)
    // The lowest and highest value in the whole scan.
    Q_PROPERTY(double valueMin READ valueMin NOTIFY scanChanged)
    Q_PROPERTY(double valueMax READ valueMax NOTIFY scanChanged)

    Q_PROPERTY(bool loading READ loading NOTIFY statusChanged)
    // Why the last open failed, as a code Main.qml turns into a sentence, so
    // that it follows a change of language; empty when it worked.
    Q_PROPERTY(QString error READ error NOTIFY statusChanged)
    Q_PROPERTY(QString errorDetail READ errorDetail NOTIFY statusChanged)

    // 0 is axial, 1 coronal, 2 sagittal.
    Q_PROPERTY(int plane READ plane WRITE setPlane NOTIFY viewChanged)
    Q_PROPERTY(int slice READ slice WRITE setSlice NOTIFY viewChanged)
    Q_PROPERTY(int sliceCount READ sliceCount NOTIFY viewChanged)
    Q_PROPERTY(int volume READ volume WRITE setVolume NOTIFY viewChanged)
    Q_PROPERTY(QImage image READ image NOTIFY viewChanged)
    Q_PROPERTY(double aspect READ aspect NOTIFY viewChanged)
    Q_PROPERTY(double windowWidth READ windowWidth NOTIFY viewChanged)
    Q_PROPERTY(double windowLevel READ windowLevel NOTIFY viewChanged)
    // The side of the patient at each edge of the slice (R, L, A, P, S, I),
    // or empty when the scan doesn't say how it lies.
    Q_PROPERTY(QString leftEdge READ leftEdge NOTIFY viewChanged)
    Q_PROPERTY(QString rightEdge READ rightEdge NOTIFY viewChanged)
    Q_PROPERTY(QString topEdge READ topEdge NOTIFY viewChanged)
    Q_PROPERTY(QString bottomEdge READ bottomEdge NOTIFY viewChanged)

public:
    explicit Backend(FilePicker *picker = nullptr, QObject *parent = nullptr);
    ~Backend() override;

    bool loaded() const { return bool(m_volume); }
    QString fileName() const { return m_fileName; }
    QString description() const { return m_volume ? m_volume->description : QString(); }
    int columns() const { return m_volume ? m_volume->nx : 0; }
    int rows() const { return m_volume ? m_volume->ny : 0; }
    int depth() const { return m_volume ? m_volume->nz : 0; }
    double spacingX() const { return m_volume ? m_volume->sx : 0; }
    double spacingY() const { return m_volume ? m_volume->sy : 0; }
    double spacingZ() const { return m_volume ? m_volume->sz : 0; }

    QVariantList series() const;
    int seriesIndex() const;
    int volumeCount() const { return m_volume ? m_volume->nt : 0; }
    QVariantList details() const;
    bool located() const { return m_volume && m_volume->located; }
    QVariantList origin() const;
    double valueMin() const { return m_volume ? m_volume->min : 0; }
    double valueMax() const { return m_volume ? m_volume->max : 0; }

    bool loading() const { return m_loading; }
    QString error() const { return m_error; }
    QString errorDetail() const { return m_errorDetail; }

    int plane() const { return m_plane; }
    void setPlane(int plane);
    int slice() const { return m_slice[m_plane]; }
    void setSlice(int slice);
    int sliceCount() const;
    int volume() const { return m_time; }
    void setVolume(int volume);
    QImage image() const { return m_image; }
    double aspect() const;
    double windowWidth() const { return m_width; }
    double windowLevel() const { return m_level; }
    QString leftEdge() const { return edge(0); }
    QString rightEdge() const { return edge(1); }
    QString topEdge() const { return edge(2); }
    QString bottomEdge() const { return edge(3); }

    // Shows the open dialog, and opens what is picked.
    Q_INVOKABLE void chooseScan();
    // Reads a file or folder on a worker thread; the scan on screen stays
    // until the new one is ready, and stays for good if it can't be read.
    Q_INVOKABLE void open(const QUrl &url);
    void openPath(const QString &path, const QString &seriesId = {});
    // Opens another series of the study that is open, by its place in `series`.
    Q_INVOKABLE void chooseSeries(int index);

    // Moves through the slices of the plane, stopping at the first and last.
    Q_INVOKABLE void step(int slices);
    // The next slice, starting over after the last, for playing through.
    Q_INVOKABLE void advance();
    // Brightens (positive) or darkens by a fraction of the range on screen.
    Q_INVOKABLE void brighten(double fraction);
    // Narrows the range on screen by a factor above 1, widens it below 1.
    Q_INVOKABLE void sharpen(double factor);
    Q_INVOKABLE void resetWindow();

    // What is under a point of the slice, given in its pixels: the voxel's
    // place in the scan as x, y and z, and its value. Empty outside the slice.
    Q_INVOKABLE QVariantMap probe(double column, double row) const;
    // The distance in millimeters between two points of the slice, in its pixels.
    Q_INVOKABLE double distance(double column1, double row1, double column2, double row2) const;

    // Asks where to save a picture of the slice as it shows, then saves it.
    Q_INVOKABLE void exportSlice();
    // The slice as a PNG with square pixels. Says `saved` or sets the error.
    bool saveSlice(const QString &path);
    // The name offered for the picture: the scan, the plane and the slice.
    QString suggestedName() const;

signals:
    void scanChanged();
    void statusChanged();
    void viewChanged();
    void saved(const QString &fileName);

private:
    void finishLoading();
    void render();
    QString edge(int side) const;

    FilePicker *m_picker;
    std::shared_ptr<const Volume> m_volume;
    QString m_fileName;
    // What was opened, to open another of its series from.
    QString m_path;
    QList<SeriesInfo> m_series;
    QString m_seriesId;
    int m_time = 0;
    bool m_loading = false;
    QString m_error;
    QString m_errorDetail;
    int m_plane = 0;
    int m_slice[3] = {0, 0, 0};
    double m_width = 1;
    double m_level = 0.5;
    QImage m_image;
    // The newest open wins: an older one still reading is ignored when done.
    QFutureWatcher<LoadResult> *m_watcher = nullptr;
    QString m_loadingPath;
};
