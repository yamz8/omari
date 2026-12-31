#pragma once

#include <QFileSystemWatcher>
#include <QFutureWatcher>
#include <QList>
#include <QObject>
#include <QPointF>
#include <QString>
#include <QVariantList>
#include <QThreadPool>
#include <QTimer>
#include <QVariantMap>
#include <QVector>

#include <atomic>
#include <memory>
#include <optional>

#include "grow.h"
#include "sidecar.h"
#include "volume.h"

class Backend;

// What has been measured on the open scan: rulers, angles and elliptical
// regions, each on the slice of the plane it was drawn on, with its points
// in that slice's pixels as renderSlice lays it out; and volumes, each grown
// from one voxel through the slices around it (grow.h), which show on every
// slice of every plane they cross. They are geometry, so
// with a second scan open (which lies on the first's grid) the same outline
// is over the same place in both. They stay until they are removed or
// another scan opens, and are saved beside the scan only when the user asks
// (see sidecar.h), to be there again when it next opens; measurementsaving.cpp
// does that. A region's numbers are those of
// the volume of a time series that is showing, so they follow it, and with a
// second scan open, the second's too.
class Measurements : public QObject {
    Q_OBJECT
    // Every measurement, oldest first, as a map of:
    //   index        its place in this list
    //   kind         "ruler", "angle", "region" or "volume"
    //   plane, slice where it was drawn; for a volume, where it was clicked
    //   volume       the volume a region's or a volume's numbers are of
    //   points       the ruler's two ends; the angle's first end, vertex and
    //                second end; the two corners of the region's bounding box
    //   handles      what can be dragged: the points, or a region's four corners
    //   length       a ruler's, in millimeters
    //   millimeters  whether length and area are in millimeters; in pixels
    //                where the file doesn't say how large one is. For a
    //                volume, whether its size is in cubic millimeters
    //   degrees      an angle's
    //   mean, sd, min, max, count   the voxels inside a region or a volume
    //   second       with a second scan open, a region's or a volume's
    //                numbers in it: a map of mean, sd, min, max and count,
    //                where count leaves out the voxels the second doesn't reach
    //   area         a region's, in square millimeters
    //   size         a volume's, in cubic millimeters, or in voxels where
    //                the file doesn't give the voxel's size along every axis
    //   seed         the voxel a volume was grown from, as x, y and z
    //   tolerance    how strong an edge a volume stops at (grow.h)
    //   spans        the first and last slice a volume crosses, for each of
    //                the three planes
    //   pending      true for a volume read from beside the scan whose
    //                region is still being grown again: it has its seed and
    //                tolerance, and until it arrives no voxels, no size and
    //                nothing to draw
    //   note         a few words on what it is, where the file has them
    //   selected     whether it is the selected one
    Q_PROPERTY(QVariantList items READ items NOTIFY changed)
    Q_PROPERTY(int count READ count NOTIFY changed)
    // The selected measurement's index, or -1. The newest is selected.
    Q_PROPERTY(int selected READ selected WRITE select NOTIFY changed)
    // The selected measurement as in items, or empty.
    Q_PROPERTY(QVariantMap current READ current NOTIFY changed)
    // An angle whose second arm is still being placed, or -1. It is always
    // the selected one, and it is left out of what is copied. It is dropped
    // once its slice no longer shows, or the layout changes, since the
    // pointer can no longer be placing it.
    Q_PROPERTY(int unfinished READ unfinished WRITE setUnfinished NOTIFY changed)
    // Whether there is a change to take back, or one taken back to do again.
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY changed)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY changed)
    // Whether the finished measurements differ from those last saved beside
    // the scan, or read from there when it opened: by what they are, so
    // that moving a handle and back leaves them saved.
    Q_PROPERTY(bool unsaved READ unsaved NOTIFY changed)
    // The file they are saved in, which may not exist yet; empty without a scan.
    Q_PROPERTY(QString file READ file NOTIFY changed)
    // Why the file couldn't be read when the scan opened, as a code of
    // sidecar::Read, with how many measurements it skipped; empty when it
    // was read or there was none. A saved volume that comes out as another
    // region when it is grown again counts among the skipped, once it has
    // been: `unfitted` then says so.
    Q_PROPERTY(QString problem READ problem NOTIFY changed)
    Q_PROPERTY(int skipped READ skipped NOTIFY changed)
    // Whether saving would replace a file that couldn't be read whole, which
    // save only does when told to.
    Q_PROPERTY(bool guarded READ guarded NOTIFY changed)
    // Whether the file was changed by something else (the measure command,
    // another window) while this one has changes of its own that aren't
    // saved: neither is put over the other until the user says, so saving
    // is guarded as for a file that couldn't be read whole.
    Q_PROPERTY(bool outside READ outside NOTIFY changed)
    // Whether a volume is being grown: from the press that starts one until
    // it is released and the region is found, or not.
    Q_PROPERTY(bool growing READ growing NOTIFY growingChanged)

public:
    enum class Kind { Ruler, Angle, Region, Volume };
    struct Measurement {
        Kind kind = Kind::Ruler;
        int plane = 0;
        int slice = 0;
        QList<QPointF> points;
        double length = 0;
        double degrees = 0;
        scan::RegionStats stats;
        // The same region in the second scan, when one is open.
        scan::RegionStats second;
        // A volume: the voxel it was grown from, the volume of a time series
        // it was grown in, the tolerance, and the region those give, which
        // is worked out from the scan and never kept in a file.
        int seed[3] = {0, 0, 0};
        int grownIn = 0;
        double tolerance = 0;
        std::shared_ptr<const scan::Grown> grown;
        // Not 0 for a volume read from beside the scan and still being
        // grown again: what the region that arrives is known by, in this
        // list and in what undo keeps.
        int awaited = 0;
        // For one still awaited: how many voxels its region held when it
        // was saved, and its shape, which the region that arrives is held
        // against (sidecar::fits).
        qint64 savedVoxels = 0;
        QString savedShape;
        // A few words on what it is, from the file beside the scan, where
        // the measure command puts them. Kept with it, and saved again.
        QString note;
    };

    explicit Measurements(Backend *backend);
    ~Measurements() override;

    QVariantList items() const;
    int count() const { return int(m_list.size()); }
    int selected() const { return m_selected; }
    QVariantMap current() const;
    int unfinished() const { return m_unfinished; }
    void setUnfinished(int index);
    const QList<Measurement> &list() const { return m_list; }
    bool canUndo() const { return !m_undo.isEmpty(); }
    bool canRedo() const { return !m_redo.isEmpty(); }
    // An empty list can itself be an edit when the last ruler was removed.
    using Changes = std::optional<QList<sidecar::Entry>>;
    Changes changes() const;
    bool unsaved() const { return changes().has_value(); }
    QString file() const { return m_file; }
    QString problem() const { return m_problem; }
    int skipped() const { return m_skipped; }
    bool guarded() const { return !m_problem.isEmpty() || m_outside; }
    bool outside() const { return m_outside; }
    bool growing() const { return m_held || m_growWatcher || m_shapeWatcher; }
    // The regions of the volumes, for whatever shows the scan in three
    // dimensions: each as it is kept, a box of the grid (grow.h), so that
    // nothing the size of the scan is made of them. Without those still
    // awaited, and they don't change while a press is growing one:
    // grownChanged comes when the press is over, so that a drag doesn't
    // have them taken at every step.
    QList<std::shared_ptr<const scan::Grown>> grownRegions() const { return m_masked; }

    // Adds a ruler, an angle or a region on a plane's slice and selects it,
    // and returns its index, or -1 for any other kind. Points missing
    // from the end repeat the last one given, so that one point starts a
    // measurement that is then drawn out.
    Q_INVOKABLE int add(const QString &kind, int plane, int slice, const QVariantList &points);
    // Moves one handle of a measurement, as in its handles. A region's
    // corner moves with the corner's two edges, and with `circle` it stops
    // where the box is as wide as it is tall in millimeters, measured from
    // the opposite corner, so that the ellipse is a circle in the patient
    // even where the voxels aren't square.
    Q_INVOKABLE void movePoint(int index, int handle, QPointF at, bool circle = false);
    // Starts measuring the volume of whatever is under a point of a plane's
    // slice, given in its pixels, as a press there with the volume tool
    // does: the planes are pointed at it, and a region is grown from that
    // voxel on a worker thread. Released without moving, the region is the
    // one found at the tolerance worked out from the scan, added and
    // selected when it is ready; where none stands out, nothing is added
    // and growFailed says so. A press before the last was answered replaces
    // it, and what the last finds is never used. A volume is grown in the
    // first scan, which is the one its file lies beside: a press where the
    // second scan shows, in a pane of its own (`onSecond`) or alone, grows
    // nothing, and growFailed says "second".
    Q_INVOKABLE void grow(int plane, int slice, QPointF at, bool onSecond = false);
    // While the press is held: the pointer is this far from where it went
    // down, in pixels of the screen. The tolerance follows it, from nothing
    // at the press through the worked-out one at growReach pixels and on,
    // so that dragging away grows the region and back shrinks it. A large
    // region is put together off the window's thread, and only for the
    // newest distance: the ones passed on the way are skipped.
    Q_INVOKABLE void growTo(double distance);
    // The press was released, or came to nothing: the region stays as it
    // is, or becomes the one for where the pointer last was.
    Q_INVOKABLE void growEnd();
    static constexpr double growReach = 60;
    // A region of no more voxels than this is put together at once, which
    // takes no longer than drawing a frame does: one to three microseconds
    // a voxel with its edge looked at, the small ones the most.
    static constexpr qsizetype quickRegion = 4000;
    // Where a volume crosses a slice of a plane, as SliceItem draws it (see
    // drawnSection in picture.h); empty where it doesn't, or for another kind.
    Q_INVOKABLE QVariantMap cut(int index, int plane, int slice) const;
    // Selects a measurement by index, or none with -1. Selecting another
    // finishes an unfinished angle where it is.
    Q_INVOKABLE void select(int index);
    // Selects a measurement and shows where it is: its plane, on its
    // slice, and for a volume all three planes through the voxel it grew from.
    Q_INVOKABLE void show(int index);
    // Shows the measurement after the selected one, or with -1 the one
    // before, going round at the ends; the first or the last when none is
    // selected.
    Q_INVOKABLE void showNext(int step = 1);
    // Removes a measurement; when it was the selected one, the one before it
    // is selected instead.
    Q_INVOKABLE void remove(int index);
    Q_INVOKABLE void removeSelected() { remove(m_selected); }
    Q_INVOKABLE void clear();
    // Drops the unfinished angle.
    Q_INVOKABLE void cancel();
    // Ends the change a drag is making, so that the next one is taken back
    // on its own: until then, adding a measurement and drawing it out, or
    // moving a handle about, is one change.
    Q_INVOKABLE void settle();
    // A press that was let go while its last region was still being put
    // together is brought to its end here and now, before the list is
    // changed, saved or taken back by anything else: otherwise that region
    // would arrive in the middle of the other change, and be taken back
    // or saved as the one before it.
    void endPress();
    // Takes back the last change (one added, moved, removed, or all of them
    // cleared), and does it again. An angle still being drawn is dropped
    // instead. Both leave what is saved beside the scan alone.
    Q_INVOKABLE void undo();
    Q_INVOKABLE void redo();
    // The measurements on one slice of a plane, as in items: those drawn on
    // it, and the volumes that cross it, each with its cut.
    Q_INVOKABLE QVariantList on(int plane, int slice) const;
    // Every finished measurement as tab-separated text with a header row,
    // in C-locale numbers so that a spreadsheet reads them wherever it is.
    // With a second scan open, a region's numbers in it follow as columns
    // of their own, and with a volume among them, so does its size.
    Q_INVOKABLE QString table() const;
    // Puts the table on the clipboard, and says how many measurements it holds.
    Q_INVOKABLE int copy() const;
    // Saves the finished measurements beside the scan, all at once or not at
    // all, and says how it went: "saved"; "removed" when there were none and
    // the file was taken away; "nothing" when there were none and no file;
    // "guarded" when the file couldn't be read when the scan opened and
    // `replace` isn't given, which leaves it as it is; "failed" when it
    // couldn't be written, which the backend's error says, and everything
    // stays as it was.
    Q_INVOKABLE QString save(bool replace = false);

signals:
    void changed();
    // The scan opened, with what was read from beside it.
    void opened(int count, const QString &problem, int skipped);
    void growingChanged();
    // Nothing was added for the last press: `reason` is the flood's failure,
    // or "second" for a press where the second scan shows.
    void growFailed(const QString &reason);
    // A saved volume that turned out not to fit the scan was taken out of
    // the list at this place, and what came after it is one place earlier.
    void discarded(int index);
    // What grownRegions gives has changed.
    void grownChanged();
    // The file beside the scan was changed by something else, as by the
    // measure command, and the list is now what it holds: `added` of them
    // are new at its end, the last of which is at `index`; or -1 when it
    // only lost some. Not said for a change this window saved itself.
    void arrived(int index, int added);
    // It was changed while this window has changes that aren't saved,
    // which were left as they are (see outside).
    void changedOutside();
    // The press was dragged further than a flood takes: the region is as
    // large as one gets, and stays so however far the drag goes on. Said
    // once for a press.
    void growCapped();
    // The volumes saved beside the scan have all been grown again, and
    // some came out as other regions than were saved, as from a scan that
    // was replaced by another on the same grid: they were taken out of the
    // list, and `skipped` now counts them.
    void unfitted(int skipped);

private:
    // Works out a measurement's numbers from its points.
    void compute(Measurement &m) const;
    // Works out every region's and volume's numbers again, as when what
    // they are of has changed, and says so if there are any.
    void recomputeRegions();
    // Drops the unfinished angle if the pointer can't be placing it.
    void dropStrayAngle();
    QVariantMap map(int index) const;
    QSizeF pixelSize(int plane) const;
    // What undo goes back to: the measurements, and which was selected.
    struct Step {
        QList<Measurement> list;
        int selected = -1;
    };
    // Keeps the measurements as they are, before a change to them.
    void remember();
    void restore(const Step &step);
    // Starts the scan that opened with what was saved beside it.
    void reload();
    // Makes the list of what a file holds. A volume that `had` holds
    // already, grown, isn't grown again.
    void take(const sidecar::Read &read, const QList<Measurement> &had);
    // Reads the file again after it changed on the disk, and shows what it
    // holds now, unless there are changes here that it would lose.
    void lookAgain();
    // Watches the folder the file is in, and the file while there is one.
    void watch();
    // The finished measurements, as the file keeps them.
    QList<sidecar::Entry> entries() const;
    // Shows the flood's region at the tolerance the press asks for, as a new
    // measurement or as the one it already made.
    void showGrown();
    // The tolerance the press asks for now, or below 0 for none. `beyond`
    // is set where it asks for more than the flood takes, and gets the
    // most there is.
    double askedTolerance(bool *beyond = nullptr) const;
    // Makes a region of the flood the measurement of the press.
    void place(const std::shared_ptr<const scan::Grown> &grown);
    // Grows the next volume read from beside the scan that still has no
    // region, on a thread of its own, and gives it to every list that holds
    // the volume when it arrives.
    void growSaved();
    // Stops that, as when another scan opens.
    void dropSaved();
    // Takes a volume that was awaited out of every list, without a step
    // to take back: it was never one of this scan's.
    void discard(int awaited);
    // A region for a volume that has none yet: no voxels anywhere.
    static std::shared_ptr<const scan::Grown> nothingGrown();
    // The press is over and the flood answered: says so if nothing came of it.
    void finishGrowing();
    // Forgets the press and the flood, and stops one still running.
    void dropGrowing();
    // Says so when the volumes are no longer the ones grownRegions gave.
    void noteGrown();

    Backend *m_backend;
    QList<Measurement> m_list;
    int m_selected = -1;
    int m_unfinished = -1;
    QList<Step> m_undo;
    QList<Step> m_redo;
    // Whether a drag's change is remembered already.
    bool m_changing = false;
    // The volume the regions' numbers are of.
    int m_time = 0;
    // Where they are saved, and what was last saved there or read from it.
    QString m_file;
    QList<sidecar::Entry> m_saved;
    QString m_problem;
    int m_skipped = 0;
    // The file as it was last read or written here, to tell a change by
    // something else from one of this window's own.
    sidecar::Read m_onDisk;
    bool m_outside = false;
    QFileSystemWatcher m_watch;
    // A change to a file comes as several: they are waited out.
    QTimer m_look;

    // A flood takes a good part of a second on a large scan, so it runs
    // here, off the window's thread, one at a time. It hands no part of its
    // work to another pool, so it can wait for none (see Backend::m_work).
    QThreadPool m_pool;
    // The flood running, and how to stop it. One that is replaced or dropped
    // is told to stop, and what it finds is never used.
    QFutureWatcher<std::shared_ptr<const scan::Flood>> *m_growWatcher = nullptr;
    std::shared_ptr<std::atomic_bool> m_growCancel;
    // A large region being put together from the flood, on the same pool.
    QFutureWatcher<std::shared_ptr<const scan::Grown>> *m_shapeWatcher = nullptr;
    // The volumes read from beside the scan are grown again on a pool of
    // their own, one at a time, so that a click never waits behind them.
    QThreadPool m_savedPool;
    QFutureWatcher<std::shared_ptr<const scan::Grown>> *m_savedWatcher = nullptr;
    std::shared_ptr<std::atomic_bool> m_savedCancel;
    int m_lastAwaited = 0;
    // Whether a saved volume was discarded since the last was said.
    bool m_unfitted = false;
    // Whether the press has been told that it reached the most.
    bool m_cappedSaid = false;
    // The press that asked for it: where, whether it is still held, and how
    // far the pointer has been dragged, below 0 until it has.
    int m_growPlane = 0;
    int m_growSlice = 0;
    bool m_held = false;
    double m_reach = -1;
    // What the flood found, while its tolerance can still change, and the
    // measurement made of it, or -1.
    std::shared_ptr<const scan::Flood> m_flood;
    int m_grownIndex = -1;
    // The volumes' regions as grownChanged last said them. Held, not just
    // pointed at: a region freed and another made in its place would
    // otherwise pass for the same one.
    QList<std::shared_ptr<const scan::Grown>> m_masked;
};
