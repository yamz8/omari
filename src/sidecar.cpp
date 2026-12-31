#include "sidecar.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

#include <cmath>

#include "volume.h"

namespace sidecar {

namespace {

const QStringList kinds{"ruler", "angle", "region", "volume"};
const QStringList planes{"axial", "coronal", "sagittal"};
const char *ending = ".omari.json";

// A whole number in a JSON value, or nothing.
bool integer(const QJsonValue &value, qint64 *out) {
    if (!value.isDouble())
        return false;
    const double d = value.toDouble();
    if (!std::isfinite(d) || d != std::floor(d) || std::abs(d) > 1e9)
        return false;
    *out = qint64(d);
    return true;
}

// Three numbers, each finite and above zero for a size or a spacing.
bool triple(const QJsonValue &value, double out[3]) {
    const QJsonArray array = value.toArray();
    if (array.size() != 3)
        return false;
    for (int i = 0; i < 3; ++i) {
        if (!array[i].isDouble() || !std::isfinite(array[i].toDouble()) || array[i].toDouble() <= 0)
            return false;
        out[i] = array[i].toDouble();
    }
    return true;
}

bool sameSpacing(double a, double b) {
    return std::abs(a - b) <= 1e-5 * std::max(std::abs(a), std::abs(b));
}

// Omari up to 0.4.0 took every NIfTI length for millimeters, so what it saved
// beside a scan in microns or meters names voxels a thousand times too large
// or small. The measurements are kept in voxels, and are as good as ever.
bool misreadSpacing(const double was[3], const Grid &grid) {
    for (const double factor : {1000.0, 0.001}) {
        if (sameSpacing(was[0], grid.sx * factor) && sameSpacing(was[1], grid.sy * factor)
            && sameSpacing(was[2], grid.sz * factor))
            return true;
    }
    return false;
}

// A measurement from the file, if it fits the grid: a kind and a plane by
// name, a slice the plane has, and the points the kind needs, each finite
// and no further off the slice than the slice is wide or tall, which is as
// far as a drag can take one.
bool entry(const QJsonValue &value, const Grid &grid, Entry *out) {
    const QJsonObject object = value.toObject();
    const int kind = kinds.indexOf(object.value("kind").toString());
    const int plane = planes.indexOf(object.value("plane").toString());
    qint64 slice = 0;
    if (kind < 0 || plane < 0 || !integer(object.value("slice"), &slice))
        return false;
    const int slices = plane == 0 ? grid.nz : plane == 1 ? grid.ny : grid.nx;
    if (slice < 1 || slice > slices)
        return false;
    Entry e;
    e.kind = kind;
    e.plane = plane;
    e.slice = int(slice - 1);
    if (object.contains("note")) {
        if (!object.value("note").isString() || !goodNote(object.value("note").toString()))
            return false;
        e.note = object.value("note").toString();
    }
    if (kind == 3) {
        // A voxel of the grid, on the slice it says it was clicked on, in a
        // volume the scan has, with a tolerance that is a distance.
        const QJsonArray seed = object.value("seed").toArray();
        const int size[3] = {grid.nx, grid.ny, grid.nz};
        qint64 at = 0, volume = 0;
        if (seed.size() != 3 || !integer(object.value("volume"), &volume) || volume < 1 || volume > grid.nt)
            return false;
        for (int a = 0; a < 3; ++a) {
            if (!integer(seed[a], &at) || at < 1 || at > size[a])
                return false;
            e.seed[a] = int(at - 1);
        }
        const QJsonValue tolerance = object.value("tolerance");
        if (e.seed[2 - plane] != e.slice || !tolerance.isDouble() || !std::isfinite(tolerance.toDouble())
            || tolerance.toDouble() < 0 || tolerance.toDouble() > maxTolerance)
            return false;
        // What the region was when it was saved, which it is held against
        // when it is grown again: without it nothing says that it is still
        // the same, so a volume without it isn't read.
        qint64 voxels = 0;
        const QString shape = object.value("shape").toString();
        static const QRegularExpression hex("^[0-9a-f]{16}$");
        if (!integer(object.value("voxels"), &voxels) || voxels < 1 || !hex.match(shape).hasMatch())
            return false;
        e.time = int(volume - 1);
        e.tolerance = tolerance.toDouble();
        e.voxels = voxels;
        e.shape = shape;
        *out = e;
        return true;
    }
    const QRectF bounds = grid.pointBounds(plane);
    const QJsonArray points = object.value("points").toArray();
    if (points.size() != (kind == 1 ? 3 : 2))
        return false;
    for (const QJsonValue &point : points) {
        const QJsonArray xy = point.toArray();
        if (xy.size() != 2 || !xy[0].isDouble() || !xy[1].isDouble())
            return false;
        const double x = xy[0].toDouble(), y = xy[1].toDouble();
        if (!std::isfinite(x) || !std::isfinite(y) || !bounds.contains(x, y))
            return false;
        e.points << QPointF(x, y);
    }
    *out = e;
    return true;
}

Read failed(const QString &error, bool exists = true) {
    Read read;
    read.exists = exists;
    read.error = error;
    return read;
}

}

Grid gridOf(const Volume &v) {
    return {v.nx, v.ny, v.nz, v.sx, v.sy, v.sz, v.nt};
}

QRectF Grid::pointBounds(int plane) const {
    const double width = plane == 2 ? ny : nx;
    const double height = plane == 0 ? ny : nz;
    return {-width, -height, 3 * width, 3 * height};
}

bool goodNote(const QString &note) {
    if (note.size() > maxNote)
        return false;
    for (const QChar c : note)
        if (!c.isPrint() && !c.isSurrogate())
            return false;
    return true;
}

bool fits(const Entry &entry, qint64 voxels, const QString &shape) {
    return entry.kind == 3 && voxels > 0 && voxels == entry.voxels && shape == entry.shape;
}

QString kindName(int kind) {
    return kinds.value(kind);
}

QString planeName(int plane) {
    return planes.value(plane);
}

bool isSidecar(const QString &path) {
    return path.endsWith(ending, Qt::CaseInsensitive);
}

QString pathFor(const QString &scanPath, const QString &seriesFolder, const QString &seriesId) {
    if (seriesFolder.isEmpty())
        return QDir::cleanPath(scanPath) + ending;
    // Sixteen hex digits are 64 bits: no two series of one folder share them.
    const QByteArray hash = QCryptographicHash::hash(seriesId.toUtf8(), QCryptographicHash::Sha256).toHex().left(16);
    return QDir(seriesFolder).filePath("series-" + QString::fromLatin1(hash) + ending);
}

QByteArray format(const QList<Entry> &entries, const Grid &grid) {
    QJsonArray list;
    int written = 1;
    for (const Entry &e : entries) {
        QJsonObject item{{"kind", kindName(e.kind)}, {"plane", planeName(e.plane)}, {"slice", e.slice + 1}};
        if (!e.note.isEmpty()) {
            written = 3;
            item.insert("note", e.note);
        }
        if (e.kind == 3) {
            written = std::max(written, 2);
            item.insert("seed", QJsonArray{e.seed[0] + 1, e.seed[1] + 1, e.seed[2] + 1});
            item.insert("volume", e.time + 1);
            item.insert("tolerance", e.tolerance);
            item.insert("voxels", e.voxels);
            item.insert("shape", e.shape);
        } else {
            QJsonArray points;
            for (const QPointF &p : e.points)
                points << QJsonArray{p.x(), p.y()};
            item.insert("points", points);
        }
        list << item;
    }
    const QJsonObject object{
        {"omari", "measurements"},
        {"version", written},
        {"grid", QJsonObject{{"size", QJsonArray{grid.nx, grid.ny, grid.nz}},
                             {"voxel_mm", QJsonArray{grid.sx, grid.sy, grid.sz}}}},
        {"measurements", list}};
    return QJsonDocument(object).toJson(QJsonDocument::Indented);
}

Read parse(const QByteArray &bytes, const Grid &grid) {
    if (bytes.size() > maxBytes)
        return failed("too-large");
    QJsonParseError problem;
    const QJsonDocument document = QJsonDocument::fromJson(bytes, &problem);
    if (problem.error != QJsonParseError::NoError || !document.isObject())
        return failed("json");
    const QJsonObject object = document.object();
    qint64 written = 0;
    if (object.value("omari").toString() != "measurements" || !integer(object.value("version"), &written) || written < 1)
        return failed("json");
    if (written > version)
        return failed("version");

    const QJsonObject on = object.value("grid").toObject();
    double size[3], spacing[3];
    if (!triple(on.value("size"), size) || !triple(on.value("voxel_mm"), spacing))
        return failed("json");
    const bool spaced = sameSpacing(spacing[0], grid.sx) && sameSpacing(spacing[1], grid.sy) && sameSpacing(spacing[2], grid.sz);
    if (size[0] != grid.nx || size[1] != grid.ny || size[2] != grid.nz || !(spaced || misreadSpacing(spacing, grid)))
        return failed("grid");

    if (!object.value("measurements").isArray())
        return failed("json");
    const QJsonArray list = object.value("measurements").toArray();
    if (list.size() > maxMeasurements)
        return failed("too-large");
    Read read;
    read.exists = true;
    int volumes = 0;
    for (const QJsonValue &value : list) {
        Entry e;
        if (entry(value, grid, &e) && (e.kind != 3 || ++volumes <= maxVolumes))
            read.entries << e;
        else
            ++read.skipped;
    }
    if (read.skipped > 0)
        read.error = "partial";
    return read;
}

Read read(const QString &path, const Grid &grid) {
    const QFileInfo info(path);
    if (!info.exists())
        return {};
    if (!info.isFile())
        return failed("unreadable");
    if (info.size() > maxBytes)
        return failed("too-large");
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return failed("unreadable");
    // Read no further than the bound, whatever the file has grown to since.
    const QByteArray bytes = file.read(maxBytes + 1);
    if (file.error() != QFileDevice::NoError)
        return failed("unreadable");
    return parse(bytes, grid);
}

}
