#pragma once

#include <QImage>
#include <QList>
#include <QPointF>
#include <QString>
#include <QVector>

#include <array>
#include <memory>

// One thing the file says about the scan, for a panel of details. The key is
// a fixed code the window turns into a label in the user's language; the
// value is language-neutral, so the window can show it as it is.
//
// The keys, in the order they are listed, with the value each holds:
//   patient-name        the name, family name first: "Doe, John"
//   patient-id          as in the file
//   patient-sex         DICOM's code: M, F or O
//   patient-age         a number and a unit letter: D days, W weeks, M months, Y years ("45Y")
//   patient-birth-date  yyyy-MM-dd
//   study-date          yyyy-MM-dd
//   study-time          HH:mm:ss
//   study-description   as in the file
//   series-description  as in the file (DICOM)
//   description         as in the file (NIfTI's descrip)
//   protocol            as in the file
//   modality            DICOM's code: MR, CT...
//   sequence            the sequence's name, or its kind and variant ("GR SP/MP")
//   tr                  repetition time, ms
//   te                  echo time, ms
//   ti                  inversion time, ms
//   flip-angle          degrees
//   echo-train          echoes per excitation
//   averages            how many acquisitions were averaged
//   pixel-bandwidth     Hz per pixel
//   slice-thickness     mm
//   slice-gap           mm between one slice and the next, negative when they overlap
//   field-strength      tesla
//   coil                the receive coil's name
//   contrast-agent      as in the file
//   body-part           as in the file
//   patient-position    DICOM's code: HFS, FFS...
//   data-type           how each voxel is stored: uint8, int16, float32... (NIfTI)
//   space               what the coordinates are relative to: scanner, aligned,
//                       talairach, mni or template (NIfTI)
//   intent              what the values mean, by the file's own name (NIfTI)
//   aux-file            a file the header names beside it (NIfTI)
//   manufacturer, model, institution   as in the file
//   left-out            how many images of an unfinished last volume of a
//                       DICOM time series were left out
// Numbers are written in C-locale form without units, and several values of
// one key are separated by " / ". A key is only present when the file has it.
struct Detail {
    QString key;
    QString value;
};

// A range of values a file asks to be shown with, by the name it gives it, if
// any ("BRAIN").
struct ValueWindow {
    QString name;
    double width = 0, level = 0;
};

// A scan as the viewer holds it: one 3D grid of intensities, turned so that
// x runs to the patient's left, y to the back and z to the head whenever the
// file says how it was acquired. The planes are then plain cuts along an axis.
struct Volume {
    int nx = 0, ny = 0, nz = 0;
    // The size of a voxel along each axis, in millimeters.
    double sx = 1, sy = 1, sz = 1;
    // Whether the file gives that size, for each axis. Where it doesn't, the
    // size is 1 and stands for a voxel, never for a millimeter.
    bool sized[3] = {true, true, true};
    // How many volumes the scan holds: more than one for a time series or a
    // diffusion set.
    int nt = 1;
    // nx * ny * nz * nt values, x fastest.
    QVector<float> voxels;
    // False when the file carries no orientation: the axes are the file's
    // own, and the view can't say which side is which.
    bool oriented = false;
    float min = 0, max = 1;
    // The range that shows most scans well: the 0.5th to 99.5th percentile.
    float low = 0, high = 1;
    // The part of the grid that holds the patient rather than the air around:
    // the first and last voxel along x, y and z of the slabs that are more
    // than a sliver brighter than the background. The whole grid where that
    // can't be told. A scan opens fitted to it.
    int content[3][2] = {{0, 0}, {0, 0}, {0, 0}};
    // Whether the lowest value is meant to show white (DICOM's MONOCHROME1).
    // Only the picture is turned over; the values stay the file's own.
    bool inverted = false;
    // The ranges the file itself asks to be shown with, if it names any.
    QList<ValueWindow> windows;
    QString description;
    QString modality;
    // Where the centre of voxel (0, 0, 0) of this grid lies in the patient, in
    // millimeters along left, posterior and superior (DICOM's axes). False
    // when the file doesn't say where the scan lies.
    double origin[3] = {0, 0, 0};
    bool located = false;
    // The way each axis of the grid truly runs in the patient, as a unit
    // vector along left, posterior and superior: axes[v] for voxel axis v.
    // The grid is shown as if each ran straight along its patient axis, but
    // an oblique scan is a few degrees off, often 10 or more for a slab
    // tilted along the brain; two scans tilted differently line up only when
    // this is followed, as resample does. Without an orientation, the
    // patient's own axes.
    double axes[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    // What the file says about the patient, the study and the acquisition.
    QList<Detail> details;

    float at(int x, int y, int z, int t = 0) const {
        return voxels[((qsizetype(t) * nz + z) * ny + y) * nx + x];
    }
};

// A rigid movement of a second scan away from where the files place it, as
// when the patient moved between two scans: the point p of the first scan's
// patient space, in millimeters along left, posterior and superior, is found
// in the second at rotation * (p - centre) + centre + shift, where the second
// is placed by its file (or by the centres, for scans that don't say where
// they lie). The default moves nothing.
struct Rigid {
    double rotation[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    double centre[3] = {0, 0, 0};
    double shift[3] = {0, 0, 0};
};

// One series of a DICOM study, for choosing between them.
struct SeriesInfo {
    QString id;
    QString description;
    QString modality;
    int number = 0;
    int images = 0;
    int columns = 0, rows = 0;
    // A series that doesn't fit one grid is cut into parts, each a series of
    // its own: by plane when its slices lie several ways (0 axial, 1
    // coronal, 2 sagittal; -1 otherwise), and numbered from 1 when parts in
    // one plane are several (0 otherwise).
    int plane = -1;
    int part = 0;
};

struct LoadResult {
    std::shared_ptr<const Volume> volume;
    // When volume is null: why, as a code the window turns into a sentence
    // in the user's language, and the detail that sentence names.
    QString error;
    QString detail;
    // Every series found beside the one that was opened, and which one that
    // was. Empty for a NIfTI file.
    QList<SeriesInfo> series;
    QString seriesId;
    // The folder the open series' files are in, the first by name when
    // they are spread over several; its measurements are kept there. Empty
    // for a NIfTI file.
    QString seriesFolder;
};

// Reads a NIfTI file (.nii, .nii.gz), a DICOM file together with the rest of
// its series in the same folder, or a folder holding a DICOM series. It only
// reads, and is safe to call off the GUI thread. A series id picks that
// series rather than the one the path points at.
LoadResult loadScan(const QString &path, const QString &seriesId = {});

namespace scan {

// The plane a scan opens on: axial, but for one image lying another way,
// which cut across is a line of it and nothing to look at.
inline int firstPlane(const Volume &v) {
    return v.nz > 1 && v.ny == 1 ? 1 : v.nz > 1 && v.nx == 1 ? 2 : 0;
}

// One slice as gray levels: plane 0 is axial, 1 coronal, 2 sagittal; the
// window is `width` wide around `level`. One pixel per voxel.
QImage renderSlice(const Volume &volume, int plane, int slice, int time, double level, double width);
// How many slices the plane has.
int sliceCount(const Volume &volume, int plane);
// The size in millimeters of one pixel of a slice of the plane, across and
// down. Along an axis the file gives no size for, it is 1.
QSizeF pixelSize(const Volume &volume, int plane);
// Whether lengths on a slice of the plane are in millimeters: the file gives
// the size of its pixels both ways. Otherwise they are in pixels.
bool inMillimeters(const Volume &volume, int plane);
// The slice stretched so that its pixels are square, as it lies in the patient.
QImage squarePixels(const Volume &volume, int plane, const QImage &slice);
// Writes the image as a PNG, whole or not at all.
bool savePng(const QImage &image, const QString &path);
// directions[a][v] is how far voxel axis v runs along patient axis a (left,
// posterior, superior). Turns the grid to those patient axes by swapping and
// flipping its own, never resampling, and works out its display range. The
// volume's origin is that of the file's own grid, and is moved to the corner
// that becomes voxel (0, 0, 0).
std::shared_ptr<const Volume> finish(Volume volume, const double directions[3][3], bool oriented);
// Whether this many voxels could be held at all: no more than the computer's
// whole memory. A damaged file can claim any size, and is asked about before
// anything is made for it.
bool fitsInMemory(qint64 voxels);
// Sets min, max, low and high from the voxels.
void measureRange(Volume &volume);

// The point in the patient, in millimeters (left, posterior, superior), at a
// voxel position, and back. Voxel positions count from the centre of voxel
// (0, 0, 0) and may fall between voxels.
std::array<double, 3> toPatient(const Volume &volume, double x, double y, double z);
std::array<double, 3> toVoxel(const Volume &volume, const std::array<double, 3> &mm);

// What the voxels inside an outline on a slice hold.
struct RegionStats {
    qsizetype count = 0;
    double mean = 0, sd = 0, min = 0, max = 0;
    // In square millimeters, or in square pixels where the file doesn't say
    // how large a pixel is (see inMillimeters).
    double area = 0;
};
// The voxels of a slice whose centres lie inside the ellipse, given in the
// slice's pixels as renderSlice lays them out: pixel (c, r) covers c to c + 1
// across and r to r + 1 down. sd is the sample standard deviation. The area is
// the ellipse's own.
RegionStats ellipseStats(const Volume &volume, int plane, int slice, int time, double centerColumn, double centerRow,
                         double radiusColumns, double radiusRows);
// Between points given in a slice's pixels, as above: in millimeters, or in
// pixels where the file doesn't say how large one is (see inMillimeters).
double distance(const Volume &volume, int plane, QPointF a, QPointF b);
// The angle at the vertex, in degrees from 0 to 180, as it lies in the patient.
double angle(const Volume &volume, int plane, QPointF a, QPointF vertex, QPointF b);
// One volume of `moving` (its volume `time`) sampled onto the grid of `fixed`,
// through where each lies in the patient, turned as each truly is, so the two
// can be shown together. Two scans that don't both say where they lie are
// lined up by their centres. A voxel of `fixed` that `moving` doesn't reach
// is NaN, which every reader takes as no value: drawn black alone, showing the
// scan underneath in an overlay, left out of a region's numbers and of the
// display range, and reported as outside by the probe. `covered`, when given,
// is set to how many voxels of `fixed` fall inside `moving`: none when the
// two lie apart.
// `moved`, when given, moves the second from where the files place it, as a
// fit found (register.h).
std::shared_ptr<const Volume> resample(const Volume &moving, const Volume &fixed, int time = 0,
                                       qsizetype *covered = nullptr, const Rigid *moved = nullptr);
// Where a voxel of `fixed` falls in the voxels of `moving`, as resample puts
// one on the other, moved by `moved` when given: voxel v of fixed is at
// map[b][0] * v.x + map[b][1] * v.y + map[b][2] * v.z + map[b][3] along
// moving's axis b.
using Affine = std::array<std::array<double, 4>, 3>;
Affine placement(const Volume &moving, const Volume &fixed, const Rigid *moved = nullptr);
// A slice of `base` as renderSlice draws it, with the same slice of `top`
// (on the same grid, its first volume) drawn over it, `opacity` from 0 to 1
// strong, through top's own window. In colour, top runs from black through
// red and yellow to white, and is see-through wherever its value is at or
// below its window's low end; in gray the two are mixed. Wherever top has no
// value (NaN, outside what it covers), base shows alone.
QImage overlay(const QImage &base, const Volume &top, int plane, int slice, double level, double width, double opacity,
               bool colored);

LoadResult loadNifti(const QByteArray &file);
LoadResult loadDicom(const QString &path, bool isFolder, const QString &seriesId);
bool looksLikeNifti(const QByteArray &start);
LoadResult failure(const QString &error, const QString &detail = {});
}
