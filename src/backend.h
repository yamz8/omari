#pragma once

#include <QColor>
#include <QFutureWatcher>
#include <QThreadPool>
#include <QImage>
#include <QObject>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>

#include <algorithm>
#include <atomic>
#include <memory>

#include "measurements.h"
#include "planeview.h"
#include "register.h"
#include "volume.h"

class FilePicker;

// The scan that is open and the view onto it: one point in the scan that
// the three planes are cut through, which plane is active, whether one plane
// or all three are on screen, and how intensities map to gray. It never
// writes to the scan.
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
    // Whether the file gives the voxel's size along x, y and z. Where it
    // doesn't, the spacing is 1 and stands for a voxel.
    Q_PROPERTY(QVariantList sized READ sized NOTIFY scanChanged)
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

    // 0 shows the active plane alone, 1 the three planes in a grid, 2 the
    // scan in 3D with the three planes small beside it. It outlives the
    // scan, so a scan opened next shows the same way.
    Q_PROPERTY(int layout READ layout WRITE setLayout NOTIFY layoutChanged)
    // The three planes, axial, coronal and sagittal, each a PlaneView.
    Q_PROPERTY(QList<QObject *> planes READ planes CONSTANT)
    // The point the planes are cut through, a voxel of the scan.
    Q_PROPERTY(int pointX READ pointX NOTIFY pointChanged)
    Q_PROPERTY(int pointY READ pointY NOTIFY pointChanged)
    Q_PROPERTY(int pointZ READ pointZ NOTIFY pointChanged)

    // The active plane, which the keys act on: 0 is axial, 1 coronal, 2
    // sagittal. The slice, picture and edges below are that plane's, as in
    // backend.planes; the volume and the window are every plane's.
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
    // The rulers, angles and regions drawn on the scan.
    Q_PROPERTY(Measurements *measurements READ measurements CONSTANT)

    // A second scan to compare with the first, already resampled onto the
    // first's grid, so that a slice and a voxel mean the same place in the
    // patient in both. It is dropped when the first is replaced.
    Q_PROPERTY(bool secondLoaded READ secondLoaded NOTIFY secondChanged)
    Q_PROPERTY(bool secondLoading READ secondLoading NOTIFY statusChanged)
    // Its description, or its file's name when it has none.
    Q_PROPERTY(QString secondName READ secondName NOTIFY secondChanged)
    // Which of `series` it is, when it was chosen from the first's study; -1
    // otherwise.
    Q_PROPERTY(int secondSeriesIndex READ secondSeriesIndex NOTIFY secondChanged)
    // The two scans don't both say where they lie in the patient, so they
    // were lined up by their centres, which may not be the same place.
    Q_PROPERTY(bool linedUpByCenters READ linedUpByCenters NOTIFY secondChanged)
    // The second is being fitted to the first, by its pictures, on a worker
    // thread; toggleFit stops it.
    Q_PROPERTY(bool fitting READ fitting NOTIFY statusChanged)
    // The second shows where the fit moved it, rather than where the files
    // place it; and how far that is, from the files' placement: the shift in
    // millimeters and the turn in degrees. Only ever on when asked for.
    Q_PROPERTY(bool fitted READ fitted NOTIFY secondChanged)
    Q_PROPERTY(double fitShift READ fitShift NOTIFY secondChanged)
    Q_PROPERTY(double fitAngle READ fitAngle NOTIFY secondChanged)
    // How the pair shows: 0 side by side (in the single layout only), 1 the
    // second over the first, 2 the second alone, 3 the first alone.
    Q_PROPERTY(int compareMode READ compareMode WRITE setCompareMode NOTIFY compareChanged)
    // How strongly the second shows over the first, in percent.
    Q_PROPERTY(int overlayOpacity READ overlayOpacity WRITE setOverlayOpacity NOTIFY compareChanged)
    // Whether the overlay is in a warm colour map rather than in gray.
    Q_PROPERTY(bool overlayColored READ overlayColored WRITE setOverlayColored NOTIFY compareChanged)
    // The second scan's own window.
    Q_PROPERTY(double secondWindowWidth READ secondWindowWidth NOTIFY viewChanged)
    Q_PROPERTY(double secondWindowLevel READ secondWindowLevel NOTIFY viewChanged)
    // Side by side, which pane the pointer was last over: 0 the first's, 1
    // the second's.
    Q_PROPERTY(int hoveredScan READ hoveredScan WRITE setHoveredScan NOTIFY compareChanged)
    // Which scan's window brightness and contrast change when not told: the
    // one under the pointer side by side, the second when it shows alone,
    // otherwise the first.
    Q_PROPERTY(int windowScan READ windowScan NOTIFY compareChanged)

public:
    enum Compare { SideBySide, Overlay, SecondAlone, FirstAlone };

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
    QVariantList sized() const;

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

    int layout() const { return m_layout; }
    void setLayout(int layout);
    QList<QObject *> planes() const { return {m_views[0], m_views[1], m_views[2]}; }
    PlaneView *planeView(int plane) const { return m_views[std::clamp(plane, 0, 2)]; }
    int pointX() const { return m_slice[2]; }
    int pointY() const { return m_slice[1]; }
    int pointZ() const { return m_slice[0]; }

    int plane() const { return m_plane; }
    void setPlane(int plane);
    int slice() const { return m_slice[m_plane]; }
    void setSlice(int slice);
    int sliceCount() const { return active()->sliceCount(); }
    int volume() const { return m_time; }
    void setVolume(int volume);
    QImage image() const { return active()->image(); }
    double aspect() const { return active()->aspect(); }
    double windowWidth() const { return m_width; }
    double windowLevel() const { return m_level; }
    QString leftEdge() const { return active()->leftEdge(); }
    QString rightEdge() const { return active()->rightEdge(); }
    QString topEdge() const { return active()->topEdge(); }
    QString bottomEdge() const { return active()->bottomEdge(); }
    Measurements *measurements() const { return m_measurements; }

    bool secondLoaded() const { return bool(m_second); }
    bool secondLoading() const { return m_secondWatcher != nullptr || !m_queuedSecond.isNull(); }
    QString secondName() const { return m_secondName; }
    int secondSeriesIndex() const;
    // Lined up by centres, as shown: a fit, once shown, lines them up instead.
    bool linedUpByCenters() const { return m_second && m_secondCentred && !m_fitShown; }
    bool fitting() const { return m_fitWatcher != nullptr; }
    bool fitted() const { return m_second && m_fitShown; }
    double fitShift() const { return fitted() ? m_fit.distance : 0; }
    double fitAngle() const { return fitted() ? m_fit.angle : 0; }
    // The last fit found, shown or not; meaningful once one fitted.
    const scan::Fit &fit() const { return m_fit; }
    int compareMode() const { return m_compare; }
    void setCompareMode(int mode);
    int overlayOpacity() const { return m_opacity; }
    void setOverlayOpacity(int percent);
    bool overlayColored() const { return m_colored; }
    void setOverlayColored(bool colored);
    double secondWindowWidth() const { return m_secondWidth; }
    double secondWindowLevel() const { return m_secondLevel; }
    int hoveredScan() const { return m_hovered; }
    void setHoveredScan(int scan);
    int windowScan() const;
    // The scan that is open, or null.
    std::shared_ptr<const Volume> scan() const { return m_volume; }
    // The second scan on the first's grid, or null.
    const Volume *second() const { return m_second.get(); }

    // Shows the open dialog, and opens what is picked.
    Q_INVOKABLE void chooseScan();
    // Reads a file or folder on a worker thread; the scan on screen stays
    // until the new one is ready, and stays for good if it can't be read.
    Q_INVOKABLE void open(const QUrl &url);
    Q_INVOKABLE void openPath(const QString &path, const QString &seriesId = {});
    // Opens another series of the study that is open, by its place in `series`.
    Q_INVOKABLE void chooseSeries(int index);

    // Moves through the slices of the plane, stopping at the first and last.
    Q_INVOKABLE void step(int slices);
    // The same for any plane, whichever is the active one: the wheel over a
    // pane walks that pane's slices.
    Q_INVOKABLE void stepPlane(int plane, int slices);
    // The next slice, starting over after the last, for playing through.
    Q_INVOKABLE void advance();
    // Brightens (positive) or darkens by a fraction of the range on screen.
    // These three act on one scan's window, 0 the first's and 1 the
    // second's, or when not told, on windowScan's.
    Q_INVOKABLE void brighten(double fraction, int scan = -1);
    // Narrows the range on screen by a factor above 1, widens it below 1.
    Q_INVOKABLE void sharpen(double factor, int scan = -1);
    Q_INVOKABLE void resetWindow(int scan = -1);
    // Goes from the range that shows most of the scan to the ranges its file
    // asks for, in turn, and back. Says which it went to: `file` true for
    // one of the file's, with the `name` it gives it, if any. Empty, and
    // nothing changes, when the file asks for none.
    Q_INVOKABLE QVariantMap nextWindow(int scan = -1);

    // Shows the open dialog for a second scan, and opens what is picked.
    Q_INVOKABLE void chooseSecondScan();
    // Reads a second scan and puts it on the first's grid on a worker
    // thread, while the first stays in use. Asked for while the first is
    // still being read, it waits for it and is compared with that.
    Q_INVOKABLE void openSecond(const QUrl &url);
    Q_INVOKABLE void openSecondPath(const QString &path, const QString &seriesId = {});
    // Opens another series of the first's study as the second scan.
    Q_INVOKABLE void chooseSecondSeries(int index);
    Q_INVOKABLE void closeSecond();
    // What went wrong was read: it is said no longer, and what is said
    // next shows.
    Q_INVOKABLE void dismissError();
    // Fits the second to the first, or while that runs, stops it; once
    // fitted, goes between the fit and where the files place it. A fit is
    // only ever started from here, and is kept until either scan changes.
    // One that can't be found leaves the second where the files place it
    // and says why in `error`.
    Q_INVOKABLE void toggleFit();
    // The next way of showing the pair; side by side is skipped in the grid.
    Q_INVOKABLE void cycleCompare();

    // Moves the shared point to the voxel under a point of a plane's slice,
    // given in its pixels, so that the other two planes cut through it. A
    // point off the slice takes the nearest voxel at its edge.
    Q_INVOKABLE void pointAt(int plane, double column, double row);

    // What is under a point of a plane's slice, given in its pixels: the
    // voxel's place in the scan as x, y and z, its value, the second scan's
    // value there as `second` when one is open, or `outsideSecond` true where
    // the second doesn't reach, and the point itself as column and row.
    // Empty outside the slice. Without a plane, the active one.
    Q_INVOKABLE QVariantMap probe(int plane, double column, double row) const;
    Q_INVOKABLE QVariantMap probe(double column, double row) const { return probe(m_plane, column, row); }
    // The first scan's value at a voxel in each of its volumes, in their
    // order: how it changes over a time series. Empty outside the scan.
    Q_INVOKABLE QVariantList valuesAt(int x, int y, int z) const;

    // Asks where to save a picture of the slice as it shows, then saves it.
    Q_INVOKABLE void exportSlice();
    // The window waits for exportsFinished before closing if a picture is
    // still being written.
    Q_INVOKABLE bool exporting() const { return m_pendingExports > 0; }
    // The same for a picture made elsewhere, as the scan in 3D is: `named`
    // goes into the file name where a slice has its plane and number.
    Q_INVOKABLE void exportPicture(const QImage &picture, const QString &named);
    // The same with these measurements on it, each a map as SliceItem takes
    // it, and the letters of the patient's sides, large enough to read. The
    // picture is of the moment it is asked for, whatever changes until the
    // user has said where it goes.
    Q_INVOKABLE void exportAnnotated(const QVariantList &annotations, const QColor &color, double labelRadius);
    // The slice as a PNG with square pixels, as the pane the keys act on
    // shows it, overlay and all. Says `saved` or sets the error.
    bool saveSlice(const QString &path);
    // Opens the user's default coding agent, in a window of its own, with
    // this question and where to find what it is about: the scan's path and
    // the view onto it. Says `agentOpened`, or sets the error.
    Q_INVOKABLE void askAgent(const QString &question);
    // What the agent is told. Nothing in it is read out of the scan's files,
    // whose text someone else wrote: only paths, places and the question.
    QString agentPrompt(const QString &question) const;
    // What opens the agent, by name or path; the tests put their own here.
    void setAgentCommand(const QString &command) { m_agentCommand = command; }
    // The name offered for the picture: the scan, the plane and the slice.
    QString suggestedName(bool annotated = false) const;

signals:
    void confirmOpen(const QString &path, const QString &series, const QString &second, const QString &secondSeries);
    void scanChanged();
    void statusChanged();
    void viewChanged();
    void layoutChanged();
    void pointChanged();
    void saved(const QString &fileName);
    void exportsFinished(bool success);
    void agentOpened();
    void secondChanged();
    void compareChanged();

private:
    // What the pane the keys act on shows.
    QImage shownSlice() const;
    void askWhereToSave(bool annotated);
    void reportExport(const QString &path, bool written);

    friend class PlaneView;
    friend class Measurements;
    void startLoading(const QString &path, const QString &seriesId, const Measurements::Changes &approved);
    void finishLoading(const Measurements::Changes &approved);
    PlaneView *active() const { return m_views[m_plane]; }
    // Whether a pane shows the plane: all three do in the grid and beside
    // the scan in 3D, only the active one alone.
    bool shows(int plane) const { return m_layout != 0 || plane == m_plane; }
    // Whether the second scan's own pane shows the plane, beside the first's.
    bool showsSecond(int plane) const { return m_second && m_compare == SideBySide && m_layout == 0 && plane == m_plane; }
    // How a plane's own pane shows the pair; the first alone without one.
    Compare showing() const { return m_second ? Compare(m_compare) : FirstAlone; }
    // Whether brighten, sharpen or resetWindow, told `scan`, act on the second.
    bool actsOnSecond(int scan) const;
    void startSecond(const QString &path, const QString &seriesId);
    void finishSecond();
    // Forgets the second scan, and any still being read or waiting to be.
    void dropSecond();
    void finishFit();
    // Stops a fit that is running and forgets any found, showing the second
    // where the files place it. Says whether one was running.
    bool dropFit();
    // Shows the second as fitted, or where the files place it.
    void showFit(bool shown);
    // What every plane shows has changed (the window, the volume, the scan):
    // the shown ones are drawn again, the others once they are shown.
    void invalidateAll();
    // The shared point moved to slices `to`: the planes cut elsewhere are
    // drawn again, and every crosshair follows.
    void moveTo(const int to[3]);

    FilePicker *m_picker;
    QString m_agentCommand = "omarchy-agent";
    // The picture as it looked when the user asked to export it.
    QImage m_picture;
    QThreadPool m_exports;
    int m_pendingExports = 0;
    bool m_exportFailed = false;
    std::shared_ptr<const Volume> m_volume;
    QString m_fileName;
    // What was opened, to open another of its series from.
    QString m_path;
    QList<SeriesInfo> m_series;
    QString m_seriesId;
    // The folder of the open DICOM series, which its measurements are kept in.
    QString m_seriesFolder;
    int m_time = 0;
    bool m_loading = false;
    QString m_error;
    QString m_errorDetail;
    int m_layout = 0;
    int m_plane = 0;
    // The shared point, as the slice each plane shows: z, y and x.
    int m_slice[3] = {0, 0, 0};
    double m_width = 1;
    double m_level = 0.5;
    PlaneView *m_views[3];
    // The newest open wins: an older one still reading is ignored when done.
    // Where scans are read and fitted. Both hand parts of their work to the
    // global pool and wait for them, so they never take one of its threads:
    // with a single processor it has only the one, and the parts would wait
    // for good behind the work that waits for them.
    QThreadPool m_work;
    QFutureWatcher<LoadResult> *m_watcher = nullptr;
    QString m_loadingPath;
    Measurements::Changes m_pickerChanges;
    Measurements *m_measurements;

    // A second scan as the worker hands it over: as read and resampled, or
    // why not.
    struct SecondLoad {
        LoadResult read;
        std::shared_ptr<const Volume> resampled;
        bool centred = false;
        // Its first volume as read, which a fit moves.
        std::shared_ptr<const Volume> first;
    };
    // A fit as the worker hands it over: what it found, and the second as
    // read moved there on the first's grid when it fitted.
    struct FitJob {
        scan::Fit fit;
        std::shared_ptr<const Volume> resampled;
    };
    std::shared_ptr<const Volume> m_second;
    QString m_secondName;
    QString m_secondSeriesId;
    // Where the second was read from, and which series of it, for an agent
    // to read it too.
    QString m_secondPath;
    QString m_secondReadSeries;
    bool m_secondCentred = false;
    // The second's first volume as read, and the second on the first's grid
    // where the files place it; m_second is that or the fitted one.
    std::shared_ptr<const Volume> m_secondRead;
    std::shared_ptr<const Volume> m_secondPlaced;
    std::shared_ptr<const Volume> m_secondFitted;
    scan::Fit m_fit;
    bool m_fitShown = false;
    // The fit running, and how to stop it. A fit that is replaced or dropped
    // is told to stop, and what it finds is never used.
    QFutureWatcher<FitJob> *m_fitWatcher = nullptr;
    std::shared_ptr<std::atomic_bool> m_fitCancel;
    int m_compare = SideBySide;
    int m_opacity = 50;
    bool m_colored = true;
    double m_secondWidth = 1;
    double m_secondLevel = 0.5;
    // Its window as it arrived, which resetWindow returns to: the scan as it
    // was read, which it was worked out from, isn't kept.
    double m_secondFirstWidth = 1;
    double m_secondFirstLevel = 0.5;
    int m_hovered = 0;
    // As for the first: the newest second wins.
    QFutureWatcher<SecondLoad> *m_secondWatcher = nullptr;
    QString m_secondLoadingPath;
    // A second asked for while the first was being read, with its series;
    // null when none is waiting.
    QString m_queuedSecond;
    QString m_queuedSecondSeries;
};
