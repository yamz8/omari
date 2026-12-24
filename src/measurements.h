#pragma once

#include <QList>
#include <QObject>
#include <QPointF>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include "sidecar.h"
#include "volume.h"

class Backend;

// What has been measured on the open scan: rulers, angles and elliptical
// regions, each on the slice of the plane it was drawn on, with its points
// in that slice's pixels as renderSlice lays it out. They are geometry, so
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
    //   kind         "ruler", "angle" or "region"
    //   plane, slice where it was drawn
    //   volume       the volume a region's numbers are of
    //   points       the ruler's two ends; the angle's first end, vertex and
    //                second end; the two corners of the region's bounding box
    //   handles      what can be dragged: the points, or a region's four corners
    //   length       a ruler's, in millimeters
    //   millimeters  whether length and area are in millimeters; in pixels
    //                where the file doesn't say how large one is
    //   degrees      an angle's
    //   mean, sd, min, max, count   the voxels inside a region
    //   second       with a second scan open, a region's numbers in it: a map
    //                of mean, sd, min, max and count, where count leaves out
    //                the voxels the second doesn't reach
    //   area         a region's, in square millimeters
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
    // was read or there was none.
    Q_PROPERTY(QString problem READ problem NOTIFY changed)
    Q_PROPERTY(int skipped READ skipped NOTIFY changed)
    // Whether saving would replace a file that couldn't be read whole, which
    // save only does when told to.
    Q_PROPERTY(bool guarded READ guarded NOTIFY changed)

public:
    enum class Kind { Ruler, Angle, Region };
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
    };

    explicit Measurements(Backend *backend);

    QVariantList items() const;
    int count() const { return int(m_list.size()); }
    int selected() const { return m_selected; }
    QVariantMap current() const;
    int unfinished() const { return m_unfinished; }
    void setUnfinished(int index);
    const QList<Measurement> &list() const { return m_list; }
    bool canUndo() const { return !m_undo.isEmpty(); }
    bool canRedo() const { return !m_redo.isEmpty(); }
    bool unsaved() const;
    QString file() const { return m_file; }
    QString problem() const { return m_problem; }
    int skipped() const { return m_skipped; }
    bool guarded() const { return !m_problem.isEmpty(); }

    // Adds a measurement of a kind on a plane's slice and selects it, and
    // returns its index, or -1 for a kind it doesn't know. Points missing
    // from the end repeat the last one given, so that one point starts a
    // measurement that is then drawn out.
    Q_INVOKABLE int add(const QString &kind, int plane, int slice, const QVariantList &points);
    // Moves one handle of a measurement, as in its handles. A region's
    // corner moves with the corner's two edges, and with `circle` it stops
    // where the box is as wide as it is tall in millimeters, measured from
    // the opposite corner, so that the ellipse is a circle in the patient
    // even where the voxels aren't square.
    Q_INVOKABLE void movePoint(int index, int handle, QPointF at, bool circle = false);
    // Selects a measurement by index, or none with -1. Selecting another
    // finishes an unfinished angle where it is.
    Q_INVOKABLE void select(int index);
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
    // Takes back the last change (one added, moved, removed, or all of them
    // cleared), and does it again. An angle still being drawn is dropped
    // instead. Both leave what is saved beside the scan alone.
    Q_INVOKABLE void undo();
    Q_INVOKABLE void redo();
    // The measurements on one slice of a plane, as in items.
    Q_INVOKABLE QVariantList on(int plane, int slice) const;
    // Every finished measurement as tab-separated text with a header row,
    // in C-locale numbers so that a spreadsheet reads them wherever it is.
    // With a second scan open, a region's numbers in it follow as columns
    // of their own.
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

private:
    // Works out a measurement's numbers from its points.
    void compute(Measurement &m) const;
    // Works out every region's numbers again, as when what they are of has
    // changed, and says so if there are any.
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
    // The finished measurements, as the file keeps them.
    QList<sidecar::Entry> entries() const;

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
};
