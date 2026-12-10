#pragma once

#include <QList>
#include <QString>
#include <QVector>

#include <memory>

// A scan as the viewer holds it: one 3D grid of intensities, turned so that
// x runs to the patient's left, y to the back and z to the head whenever the
// file says how it was acquired. The planes are then plain cuts along an axis.
struct Volume {
    int nx = 0, ny = 0, nz = 0;
    // The size of a voxel along each axis, in millimeters.
    double sx = 1, sy = 1, sz = 1;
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
    QString description;
    QString modality;

    float at(int x, int y, int z, int t = 0) const {
        return voxels[((qsizetype(t) * nz + z) * ny + y) * nx + x];
    }
};

// One series of a DICOM study, for choosing between them.
struct SeriesInfo {
    QString id;
    QString description;
    QString modality;
    int number = 0;
    int images = 0;
    int columns = 0, rows = 0;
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
};

// Reads a NIfTI file (.nii, .nii.gz), a DICOM file together with the rest of
// its series in the same folder, or a folder holding a DICOM series. It only
// reads, and is safe to call off the GUI thread. A series id picks that
// series rather than the one the path points at.
LoadResult loadScan(const QString &path, const QString &seriesId = {});

namespace scan {
// directions[a][v] is how far voxel axis v runs along patient axis a (left,
// posterior, superior). Turns the grid to those patient axes by swapping and
// flipping its own, never resampling, and works out its display range.
std::shared_ptr<const Volume> finish(Volume volume, const double directions[3][3], bool oriented);
LoadResult loadNifti(const QByteArray &file);
LoadResult loadDicom(const QString &path, bool isFolder, const QString &seriesId);
bool looksLikeNifti(const QByteArray &start);
LoadResult failure(const QString &error, const QString &detail = {});
}
