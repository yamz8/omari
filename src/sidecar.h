#pragma once

#include <QByteArray>
#include <QList>
#include <QPointF>
#include <QRectF>
#include <QString>

struct Volume;

// The file beside a scan that keeps its measurements: what was drawn, where,
// and on what grid, as JSON. Only geometry is kept; the numbers are worked
// out again from the scan whenever it is read, so a file can't make a scan
// say what it doesn't. Nothing about the patient goes in it but what a
// note says, which is whatever its writer put there. The file comes
// from the disk, so it is read as untrusted: bounded in size and count, and
// anything that doesn't fit the scan it sits beside is refused.
namespace sidecar {

// The latest version written and read; a file of a later one isn't read.
// Version 2 added grown volumes. A file is written as the earliest version
// that can hold what is in it: one without a volume is still version 1, and
// reads in an Omari from before there were any, while one with a volume
// says it is from a later Omari there, rather than showing in part.
// Version 3 added notes, and a file with one is written as version 3.
constexpr int version = 3;
// Far beyond what anyone draws, and small enough to read at once.
constexpr qint64 maxBytes = 2 * 1024 * 1024;
constexpr int maxMeasurements = 2000;
// A volume is grown again from the scan when its file is read, which takes
// far longer than reading a ruler: a file holds no more of them than anyone
// measures in one scan, and the rest are skipped. Nor is a tolerance read
// that no scan's values could step by.
constexpr int maxVolumes = 64;
constexpr double maxTolerance = 1e9;
// A note is a few words beside a measurement, not a report.
constexpr int maxNote = 80;

// One measurement as the file keeps it. kind is 0 ruler, 1 angle, 2 region,
// 3 volume, as Measurements::Kind; plane is 0 axial, 1 coronal, 2 sagittal;
// slice counts from 0 here and from 1 in the file; the points are in the
// slice's pixels as renderSlice lays it out: two for a ruler and a region's
// corners, three for an angle. A volume has no points: it is the voxel it
// was grown from, the volume of a time series it was grown in, and the
// tolerance, which give the same region again (see grow.h). Voxels and
// volumes count from 0 here and from 1 in the file. Its plane and slice are
// where it was clicked, the slice through the seed. With them are how many
// voxels the region held when it was saved and its shape (scan::Grown's):
// not to be shown, but to be held against the region grown again, which
// from a scan that was replaced by another on the same grid, or in an Omari
// that grows differently, is another region with another volume. One that
// doesn't match doesn't fit the scan, and is skipped as any other that
// doesn't (see fits). Any kind can carry a note: a few words that say what
// was measured, as whoever measured it put them.
struct Entry {
    int kind = 0;
    int plane = 0;
    int slice = 0;
    QList<QPointF> points;
    int seed[3] = {0, 0, 0};
    int time = 0;
    double tolerance = 0;
    qint64 voxels = 0;
    QString shape = QString();
    QString note = QString();
    bool operator==(const Entry &other) const {
        return kind == other.kind && plane == other.plane && slice == other.slice && points == other.points
               && seed[0] == other.seed[0] && seed[1] == other.seed[1] && seed[2] == other.seed[2]
               && time == other.time && tolerance == other.tolerance && voxels == other.voxels && shape == other.shape
               && note == other.note;
    }
    bool operator!=(const Entry &other) const { return !(*this == other); }
};

// The scan's grid, which a file must match to be read.
struct Grid {
    int nx = 0, ny = 0, nz = 0;
    double sx = 1, sy = 1, sz = 1;
    // How many volumes the scan holds, which a grown volume names one of.
    int nt = 1;

    // A drag can extend one slice width or height past each edge. The
    // editor and the file reader must agree on these limits.
    QRectF pointBounds(int plane) const;
};
Grid gridOf(const Volume &volume);

// What reading a file gave. error is empty when it was read whole, or a code
// the window turns into a sentence:
//   unreadable  it is there but can't be opened
//   too-large   over maxBytes, or more than maxMeasurements in it
//   json        not JSON, or not shaped as this file is
//   version     written by a later Omari
//   grid        of a scan with another grid
//   partial     read, but `skipped` measurements in it didn't fit the scan
//               (whoever grows the volumes again adds those that come out
//               as other regions than were saved)
// With any but partial, entries is empty. exists says whether there was a
// file at all; none is not an error.
struct Read {
    bool exists = false;
    QString error;
    QList<Entry> entries;
    int skipped = 0;
};

// Whether a file is one of these, which a folder of DICOM files can hold.
bool isSidecar(const QString &path);
// Where the measurements of a scan are kept. A NIfTI file's sit beside it,
// named after it. A DICOM series' sit in the folder its files are in,
// `seriesFolder`, named after a hash of its series id, so that several
// series in one folder each have their own and the id itself, which can
// identify a study, isn't written out.
QString pathFor(const QString &scanPath, const QString &seriesFolder, const QString &seriesId);

QByteArray format(const QList<Entry> &entries, const Grid &grid);
Read parse(const QByteArray &bytes, const Grid &grid);
// Reads the file at `path`, if there is one.
Read read(const QString &path, const Grid &grid);

// Whether a volume grown again is the one the file has: as many voxels, in
// the same places.
bool fits(const Entry &entry, qint64 voxels, const QString &shape);

// Whether a note can be kept: one line of no more than maxNote characters,
// with nothing in it that isn't written out.
bool goodNote(const QString &note);

// The names the file and the window give kinds and planes.
QString kindName(int kind);
QString planeName(int plane);

}
