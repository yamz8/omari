#include "cli.h"

#include <QCommandLineParser>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

#include <cmath>
#include <cstdio>

#include "grow.h"
#include "picture.h"
#include "register.h"
#include "render3d.h"
#include "sidecar.h"
#include "volume.h"

namespace {

void print(FILE *to, const QString &text) {
    fputs((text + "\n").toUtf8().constData(), to);
}

void print(const QJsonObject &object) {
    fputs(QJsonDocument(object).toJson().constData(), stdout);
}

int fail(const QString &message) {
    print(stderr, "omari: " + message);
    return 1;
}

// The sentence for a scan that couldn't be read. The window says the same in
// the user's language; a command says it in English.
QString reason(const LoadResult &result, const QString &path) {
    const QString &e = result.error;
    return e == "missing"        ? "Can't read " + path
           : e == "compressed"   ? "Compressed with " + result.detail + ", which omari can't read"
           : e == "color"        ? "A color image, not a scan"
           : e == "unsupported"  ? "omari can't read " + result.detail + " files"
           : e == "truncated"    ? "The scan is cut short or damaged" + (result.detail.isEmpty() ? "" : ": " + result.detail)
           : e == "too-large"    ? "The scan is too large for this computer's memory, or damaged" + (result.detail.isEmpty() ? "" : ": " + result.detail)
           : e == "empty-folder" ? "No DICOM images in " + path
           : e == "ffmpeg"       ? "Reading " + result.detail + " images needs ffmpeg"
           : e == "apart"        ? "The scans don't overlap: " + path + " lies wholly outside the first"
           : e == "no-series"    ? result.detail
                                 : path + " isn't a NIfTI or DICOM scan";
}

// Reads a command's arguments, and answers --help itself, with the command
// in the line that says how it is used: Qt's own names the program alone.
bool helped(QCommandLineParser &parser, const QStringList &arguments, const QString &command) {
    const QStringList given = QStringList{arguments[0]} + arguments.mid(2);
    if (given.contains("--help") || given.contains("-h") || given.contains("--help-all")) {
        parser.parse(given);
        QString text = parser.helpText();
        const qsizetype end = text.indexOf('\n');
        const qsizetype options = text.indexOf(" [options]");
        if (options >= 0 && options < end)
            text.replace(0, options, "Usage: omari " + command);
        fputs(qPrintable(text), stdout);
        return true;
    }
    parser.process(given);
    return false;
}

// The scan a command is given, of the series it names with `option`: by its
// id, or by its number where one series has that number. A series that isn't
// there is no scan at all, rather than another one read in its place.
LoadResult scanOf(const QString &path, const QCommandLineParser &parser, const QString &option) {
    if (!parser.isSet(option))
        return loadScan(path);
    const QString asked = parser.value(option);
    LoadResult result = loadScan(path, asked);
    if (!result.volume || result.seriesId == asked)
        return result;
    LoadResult none;
    none.error = "no-series";
    if (result.series.isEmpty()) {
        none.detail = QString("--%1 picks a DICOM series, and %2 isn't one.").arg(option, path);
        return none;
    }
    QStringList numbered, all;
    for (const SeriesInfo &s : std::as_const(result.series)) {
        if (QString::number(s.number) == asked)
            numbered << s.id;
        all << QString("%1 (series %2)").arg(s.id).arg(s.number);
    }
    if (numbered.size() == 1)
        return loadScan(path, numbered.constFirst());
    none.detail = numbered.size() > 1
                      ? QString("Series %1 of %2 is in %3 parts: give --%4 the id of one, %5.").arg(asked, path).arg(numbered.size()).arg(option, numbered.join(", "))
                      : QString("No series %1 in %2. --%3 takes an id or a number: %4.").arg(asked, path, option, all.join(", "));
    return none;
}

// Why a picture isn't written where it was asked for, or nothing: it is a
// PNG and named as one, which also keeps it off a scan given in its place.
QString badOutput(const QString &output, const QStringList &scans) {
    if (!output.endsWith(".png", Qt::CaseInsensitive))
        return "The picture is a PNG: give it a name that ends in .png, not " + output + ".";
    const QString target = QFileInfo(output).absoluteFilePath();
    for (const QString &scan : scans)
        if (!scan.isEmpty() && (QFileInfo(scan).absoluteFilePath() == target
                                || (QFileInfo::exists(output) && QFileInfo(scan).canonicalFilePath() == QFileInfo(output).canonicalFilePath())))
            return "That would write the picture over " + scan + ".";
    return QString();
}

// Why a fit couldn't be found, in English, as the window says it.
QString fitReason(const QString &failure) {
    return failure == "flat"        ? "one of the two scans is blank"
           : failure == "overlap"   ? "too little of the two scans overlaps"
           : failure == "bounds"    ? "no good fit within 50 mm and 30 degrees"
           : failure == "unrelated" ? "the two pictures share too little"
           : failure == "no-gain"   ? "nothing fits better than where the files place the second"
                                    : failure;
}

// A fit as JSON: whether it fitted and why not, the movement from where the
// files place the second, in millimeters and degrees along and about left,
// posterior and superior, as a matrix taking a point of the first's patient
// space to the second's, and how alike the two are before and after.
QJsonObject fitJson(const scan::Fit &fit) {
    const Rigid &m = fit.moved;
    QJsonArray matrix;
    for (int r = 0; r < 3; ++r) {
        double offset = m.centre[r] + m.shift[r];
        for (int c = 0; c < 3; ++c)
            offset -= m.rotation[r][c] * m.centre[c];
        matrix << QJsonArray{m.rotation[r][0], m.rotation[r][1], m.rotation[r][2], offset};
    }
    matrix << QJsonArray{0, 0, 0, 1};
    QJsonObject json{{"fitted", fit.fitted()},
                     {"shift_mm", QJsonArray{fit.shift[0], fit.shift[1], fit.shift[2]}},
                     {"distance_mm", fit.distance},
                     {"rotation_degrees", QJsonArray{fit.degrees[0], fit.degrees[1], fit.degrees[2]}},
                     {"angle_degrees", fit.angle},
                     {"centre_mm", QJsonArray{m.centre[0], m.centre[1], m.centre[2]}},
                     {"matrix", matrix},
                     {"score", QJsonObject{{"before", fit.before}, {"after", fit.after}}},
                     {"overlap", fit.overlap},
                     {"seconds", fit.seconds}};
    if (!fit.fitted())
        json.insert("reason", fit.failure);
    return json;
}

const QStringList planes{"axial", "coronal", "sagittal"};

// A series' description, and for a part of a series cut in parts, which.
QString seriesName(const SeriesInfo &s) {
    QStringList name{s.description.isEmpty() ? "-" : s.description};
    if (s.plane >= 0)
        name << planes[s.plane];
    if (s.part > 0)
        name << QString("part %1").arg(s.part);
    return name.join(", ");
}

// Where a scan's measurements are kept, as the window keeps them.
QString sidecarOf(const LoadResult &result, const QString &path) {
    return sidecar::pathFor(QFileInfo(path).absoluteFilePath(), result.seriesFolder, result.seriesId);
}

// The sentence for a file of measurements that couldn't be read.
QString sidecarReason(const sidecar::Read &read, const QString &file) {
    const QString &e = read.error;
    return e == "unreadable"  ? "Can't read " + file
           : e == "too-large" ? file + " is too large to be measurements"
           : e == "version"   ? file + " was written by a later omari"
           : e == "grid"      ? file + " holds measurements of a scan with another grid"
           : e == "partial"   ? QString("%1 of the measurements in %2 don't fit the scan").arg(read.skipped).arg(file)
                              : file + " is damaged";
}

// The voxel's size along each axis, null where the file doesn't give it.
QJsonArray voxelSizes(const Volume &v) {
    const double size[3] = {v.sx, v.sy, v.sz};
    QJsonArray sizes;
    for (int a = 0; a < 3; ++a)
        sizes << (v.sized[a] ? QJsonValue(size[a]) : QJsonValue(QJsonValue::Null));
    return sizes;
}

// Puts a length or an area under the name of its unit, millimeters or where
// the file doesn't say how large a pixel is, pixels, with the other null.
void insertMeasured(QJsonObject *json, const char *mm, const char *px, double value, bool inMillimeters) {
    json->insert(mm, inMillimeters ? QJsonValue(value) : QJsonValue(QJsonValue::Null));
    if (!inMillimeters)
        json->insert(px, value);
}

// The saved volumes grown again from the scan, one for each entry that is
// read and nothing for the other kinds. A volume that comes out as another
// region than was saved, as from a scan that was replaced by another on
// the same grid, doesn't fit the scan: its entry is taken out and counted
// among the skipped, as the window does.
QList<std::shared_ptr<const scan::Grown>> grownAgain(const Volume &v, sidecar::Read *saved) {
    QList<std::shared_ptr<const scan::Grown>> regions;
    for (int i = 0; i < saved->entries.size();) {
        const sidecar::Entry &e = saved->entries.at(i);
        std::shared_ptr<const scan::Grown> region;
        if (e.kind == 3) {
            region = scan::grow(v, e.seed[0], e.seed[1], e.seed[2], e.time, e.tolerance);
            if (!sidecar::fits(e, region->count, region->shape)) {
                saved->entries.removeAt(i);
                ++saved->skipped;
                saved->error = "partial";
                continue;
            }
        }
        regions << region;
        ++i;
    }
    return regions;
}

// The saved measurements on one slice, labeled as the window labels them.
QVariantList annotationsOn(const Volume &v, int plane, int slice, int volume, const QList<sidecar::Entry> &entries,
                           const QList<std::shared_ptr<const scan::Grown>> &regions) {
    const char *unit = scan::inMillimeters(v, plane) ? "mm" : "px";
    const QLocale english(QLocale::English);
    auto value = [&](double number) {
        const double size = std::abs(number);
        return english.toString(number, 'f', number == std::round(number) || size >= 100 ? 0 : size >= 10 ? 1 : 2);
    };
    QVariantList out;
    for (int i = 0; i < entries.size(); ++i) {
        const sidecar::Entry &e = entries.at(i);
        if (e.kind == 3) {
            // A volume shows on every slice it crosses, and says how large
            // it is on those through the voxel it was grown from.
            const auto &region = regions.at(i);
            QVariantMap drawn = drawnSection(*region, plane, slice);
            if (drawn.isEmpty())
                continue;
            const bool large = region->millimeters && region->volume >= 1000;
            const QString size = !region->millimeters ? english.toString(region->count) + " voxels"
                                 : QString("≈ %1 %2").arg(english.toString(large ? region->volume / 1000 : region->volume, 'f',
                                                                         large || region->volume < 10 ? 1 : 0),
                                                        large ? "cm³" : "mm³");
            drawn["kind"] = sidecar::kindName(e.kind);
            drawn["label"] = !drawn.contains("from") ? QStringList() : e.note.isEmpty() ? QStringList{size} : QStringList{e.note, size};
            drawn["brief"] = drawn.contains("from") ? size : QString();
            out << drawn;
            continue;
        }
        if (e.plane != plane || e.slice != slice)
            continue;
        const QList<QPointF> &p = e.points;
        QVariantList points;
        for (const QPointF &point : p)
            points << point;
        QStringList label;
        QString brief;
        if (e.kind == 0) {
            brief = QString("%1 %2").arg(scan::distance(v, plane, p[0], p[1]), 0, 'f', 1).arg(unit);
            label << brief;
        } else if (e.kind == 1) {
            brief = QString("%1°").arg(scan::angle(v, plane, p[0], p[1], p[2]), 0, 'f', 1);
            label << brief;
        } else {
            const QPointF center = (p[0] + p[1]) / 2;
            const scan::RegionStats s = scan::ellipseStats(v, plane, slice, volume, center.x(), center.y(),
                                                           std::abs(p[1].x() - p[0].x()) / 2, std::abs(p[1].y() - p[0].y()) / 2);
            if (s.count > 0) {
                brief = "Mean " + value(s.mean);
                label << brief + " · SD " + value(s.sd);
            }
            const bool large = s.area >= 100 && scan::inMillimeters(v, plane);
            label << QString("%1 %2² · %3 voxels").arg(english.toString(large ? s.area / 100 : s.area, 'f', large || s.area < 10 ? 1 : 0),
                                                       large ? "cm" : unit, english.toString(s.count));
        }
        // What it is, where the file says, above its numbers.
        if (!e.note.isEmpty())
            label.prepend(e.note);
        out << QVariantMap{{"kind", sidecar::kindName(e.kind)}, {"points", points}, {"handles", points},
                           {"label", label}, {"brief", brief}};
    }
    return out;
}

int info(const QStringList &arguments) {
    QCommandLineParser parser;
    parser.setApplicationDescription("Describe a scan: its size, voxels, and the series beside it.");
    parser.addHelpOption();
    parser.addPositionalArgument("scan", "A NIfTI file, a DICOM file, or a folder of DICOM files");
    parser.addOption({"series", "The DICOM series to describe, by its id or its number", "id"});
    parser.addOption({"json", "Print JSON"});
    if (helped(parser, arguments, "info"))
        return 0;
    if (parser.positionalArguments().size() != 1)
        return fail("info takes one scan. See omari info --help.");
    const QString path = parser.positionalArguments().constFirst();
    const LoadResult result = scanOf(path, parser, "series");
    if (!result.volume)
        return fail(reason(result, path));
    const Volume &v = *result.volume;
    const QString file = sidecarOf(result, path);
    // As `measurements` counts them: a saved volume that no longer grows
    // as it was saved doesn't fit the scan.
    sidecar::Read saved = sidecar::read(file, sidecar::gridOf(v));
    grownAgain(v, &saved);

    if (parser.isSet("json")) {
        QJsonObject details;
        for (const Detail &detail : v.details)
            details.insert(detail.key, detail.value);
        QJsonArray series;
        for (const SeriesInfo &s : result.series) {
            series << QJsonObject{{"id", s.id}, {"number", s.number}, {"description", s.description},
                                  {"modality", s.modality}, {"images", s.images}, {"columns", s.columns},
                                  {"rows", s.rows}, {"open", s.id == result.seriesId},
                                  {"plane", s.plane >= 0 ? QJsonValue(planes[s.plane]) : QJsonValue(QJsonValue::Null)},
                                  {"part", s.part > 0 ? QJsonValue(s.part) : QJsonValue(QJsonValue::Null)}};
        }
        QJsonArray windows;
        for (const ValueWindow &w : v.windows)
            windows << QJsonObject{{"name", w.name}, {"width", w.width}, {"level", w.level}};
        print(QJsonObject{{"description", v.description},
                          {"modality", v.modality},
                          {"size", QJsonArray{v.nx, v.ny, v.nz}},
                          {"volumes", v.nt},
                          {"voxel_mm", voxelSizes(v)},
                          {"oriented", v.oriented},
                          {"slices", QJsonObject{{"axial", v.nz}, {"coronal", v.ny}, {"sagittal", v.nx}}},
                          {"min", v.min},
                          {"max", v.max},
                          {"window", QJsonObject{{"width", v.high - v.low}, {"level", (v.high + v.low) / 2.0}}},
                          {"file_windows", windows},
                          {"origin_mm", v.located ? QJsonValue(QJsonArray{v.origin[0], v.origin[1], v.origin[2]})
                                                  : QJsonValue(QJsonValue::Null)},
                          {"details", details},
                          {"series", series},
                          {"measurements", QJsonObject{{"file", file},
                                                       {"count", saved.entries.size()},
                                                       {"error", saved.error.isEmpty() ? QJsonValue(QJsonValue::Null)
                                                                                       : QJsonValue(saved.error)}}}});
        return 0;
    }
    if (!v.description.isEmpty())
        print(stdout, v.description);
    auto size = [](double mm, bool known) { return known ? QString::number(mm) : QString("?"); };
    print(stdout, QString("%1 x %2 x %3 voxels of %4 x %5 x %6 mm").arg(v.nx).arg(v.ny).arg(v.nz)
                      .arg(size(v.sx, v.sized[0]), size(v.sy, v.sized[1]), size(v.sz, v.sized[2])));
    if (!v.sized[0] || !v.sized[1] || !v.sized[2])
        print(stdout, "The file doesn't give the voxel's size: lengths across it are in pixels");
    if (v.nt > 1)
        print(stdout, QString("%1 volumes").arg(v.nt));
    print(stdout, QString("Values %1 to %2").arg(v.min).arg(v.max));
    for (const ValueWindow &w : v.windows)
        print(stdout, QString("The file asks for window %1, level %2%3").arg(w.width).arg(w.level)
                          .arg(w.name.isEmpty() ? QString() : " (" + w.name + ")"));
    print(stdout, v.oriented ? "Turned to the patient: x to the left, y to the back, z to the head"
                             : "No orientation in the file: the axes are the file's own");
    if (v.located)
        print(stdout, QString("First voxel at %1, %2, %3 mm").arg(v.origin[0]).arg(v.origin[1]).arg(v.origin[2]));
    for (const SeriesInfo &s : result.series) {
        print(stdout, QString("%1 series %2  %3  %4  %5 x %6  %7")
                          .arg(s.id == result.seriesId ? "*" : " ")
                          .arg(s.number)
                          .arg(seriesName(s))
                          .arg(s.images == 1 ? QString("1 image") : QString("%1 images").arg(s.images))
                          .arg(s.columns)
                          .arg(s.rows)
                          .arg(s.id));
    }
    if (!saved.error.isEmpty())
        print(stdout, "Saved measurements: " + sidecarReason(saved, file));
    else if (saved.exists)
        print(stdout, QString("%1 saved measurements in %2").arg(saved.entries.size()).arg(file));
    for (const Detail &detail : v.details)
        print(stdout, detail.key + ": " + detail.value);
    return 0;
}

// One saved measurement with its numbers, worked out from the scan as the
// window does, of its first volume: as JSON, and as a line to read. A
// volume's `region` is the one grown again from its voxel.
QJsonObject measured(const Volume &v, const sidecar::Entry &e, const std::shared_ptr<const scan::Grown> &region, QString *line) {
    const QList<QPointF> &p = e.points;
    QJsonArray points;
    for (const QPointF &point : p)
        points << QJsonArray{point.x(), point.y()};
    QJsonObject item{{"kind", sidecar::kindName(e.kind)}, {"plane", planes[e.plane]}, {"slice", e.slice + 1},
                     {"points", points}};
    const bool mm = scan::inMillimeters(v, e.plane);
    const QString unit = mm ? "mm" : "px";
    const QString where = QString("%1 slice %2").arg(planes[e.plane]).arg(e.slice + 1);
    if (e.kind == 3) {
        // Grown again from its voxel, in the volume it was grown in,
        // and its numbers those of the first volume, as a region's.
        const scan::RegionStats s = scan::grownStats(v, *region, 0);
        item.remove("points");
        item.insert("seed", QJsonArray{e.seed[0] + 1, e.seed[1] + 1, e.seed[2] + 1});
        item.insert("grown_in_volume", e.time + 1);
        item.insert("tolerance", e.tolerance);
        item.insert("count", double(region->count));
        item.insert("mean", s.mean);
        item.insert("sd", s.sd);
        item.insert("min", s.min);
        item.insert("max", s.max);
        insertMeasured(&item, "volume_mm3", "volume_voxels", region->volume, region->millimeters);
        const QString size = region->millimeters ? QString("%1 cm3").arg(region->volume / 1000, 0, 'f', 2) : QString("of a size the file doesn't give");
        // In a time series the two volumes are named apart: the one it
        // was grown in, and the first, which the numbers are of.
        const QString where = v.nt > 1 ? QString(" grown in volume %1").arg(e.time + 1) : QString();
        const QString of = v.nt > 1 ? "in volume 1: " : "";
        *line = QString("volume from voxel %1,%2,%3%10: %4 voxels, %5, %11mean %6, sd %7, min %8, max %9")
                     .arg(e.seed[0] + 1).arg(e.seed[1] + 1).arg(e.seed[2] + 1).arg(region->count).arg(size)
                     .arg(s.mean).arg(s.sd).arg(s.min).arg(s.max).arg(where, of);
        if (!e.note.isEmpty())
            item.insert("note", e.note);
        return item;
    }
    if (e.kind == 0) {
        const double length = scan::distance(v, e.plane, p[0], p[1]);
        insertMeasured(&item, "length_mm", "length_px", length, mm);
        *line = QString("ruler on %1: %2 %3").arg(where).arg(length, 0, 'f', 2).arg(unit);
    } else if (e.kind == 1) {
        const double degrees = scan::angle(v, e.plane, p[0], p[1], p[2]);
        item.insert("degrees", degrees);
        *line = QString("angle on %1: %2 degrees").arg(where).arg(degrees, 0, 'f', 2);
    } else {
        const QPointF center = (p[0] + p[1]) / 2;
        const double across = std::abs(p[1].x() - p[0].x()) / 2, down = std::abs(p[1].y() - p[0].y()) / 2;
        const scan::RegionStats s = scan::ellipseStats(v, e.plane, e.slice, 0, center.x(), center.y(), across, down);
        item.insert("count", double(s.count));
        item.insert("mean", s.mean);
        item.insert("sd", s.sd);
        item.insert("min", s.min);
        item.insert("max", s.max);
        insertMeasured(&item, "area_mm2", "area_px2", s.area, mm);
        *line = (s.count > 0 ? QString("region on %1: %2 voxels, %3 %8, mean %4, sd %5, min %6, max %7")
                                    .arg(where).arg(s.count).arg(s.area, 0, 'f', 2).arg(s.mean).arg(s.sd).arg(s.min).arg(s.max).arg(unit + "2")
                              : QString("region on %1: no voxels inside, %2 %3").arg(where).arg(s.area, 0, 'f', 2).arg(unit + "2"));
    }
    if (!e.note.isEmpty())
        item.insert("note", e.note);
    return item;
}

int measurements(const QStringList &arguments) {
    QCommandLineParser parser;
    parser.setApplicationDescription("List the measurements saved beside a scan in the viewer, with their numbers: "
                                     "rulers, angles, regions and grown volumes.");
    parser.addHelpOption();
    parser.addPositionalArgument("scan", "A NIfTI file, a DICOM file, or a folder of DICOM files");
    parser.addOption({"series", "The DICOM series, by its id or its number", "id"});
    parser.addOption({"json", "Print JSON"});
    if (helped(parser, arguments, "measurements"))
        return 0;
    if (parser.positionalArguments().size() != 1)
        return fail("measurements takes one scan. See omari measurements --help.");
    const QString path = parser.positionalArguments().constFirst();
    const LoadResult result = scanOf(path, parser, "series");
    if (!result.volume)
        return fail(reason(result, path));
    const Volume &v = *result.volume;
    const QString file = sidecarOf(result, path);
    sidecar::Read saved = sidecar::read(file, sidecar::gridOf(v));
    // A file that couldn't be read at all is an error; one read in part
    // gives what it could, and says what it couldn't.
    if (!saved.error.isEmpty() && saved.error != "partial")
        return fail(sidecarReason(saved, file));
    const auto regions = grownAgain(v, &saved);
    if (saved.error == "partial")
        print(stderr, "omari: " + sidecarReason(saved, file));

    QJsonArray list;
    QStringList lines;
    for (int i = 0; i < saved.entries.size(); ++i) {
        QString line;
        list << measured(v, saved.entries.at(i), regions.at(i), &line);
        const QString &note = saved.entries.at(i).note;
        lines << (note.isEmpty() ? line : note + ": " + line);
    }
    if (parser.isSet("json")) {
        print(QJsonObject{{"file", file}, {"exists", saved.exists}, {"skipped", saved.skipped}, {"measurements", list}});
        return 0;
    }
    if (!saved.exists)
        print(stdout, "No measurements saved beside the scan; they would be in " + file);
    else
        print(stdout, QString("%1 measurements in %2").arg(list.size()).arg(file));
    for (const QString &line : lines)
        print(stdout, line);
    return 0;
}

// Two numbers given as "a,b", or one standing for both when `single` is allowed.
bool pair(const QString &text, double *a, double *b, bool single) {
    const QStringList parts = text.split(',');
    if (parts.size() > 2 || (parts.size() == 1 && !single))
        return false;
    bool okA = false, okB = false;
    *a = parts[0].trimmed().toDouble(&okA);
    *b = parts.size() == 2 ? parts[1].trimmed().toDouble(&okB) : *a;
    return okA && (parts.size() == 1 || okB) && std::isfinite(*a) && std::isfinite(*b);
}

// The region grown from a voxel (counted from 1) in a volume (from 1), at a
// tolerance or below 0 at the one worked out from the scan. Null where
// there is none to give, with why.
std::shared_ptr<const scan::Grown> regionAround(const Volume &v, const int seed[3], int volume, double tolerance, QString *why) {
    const bool automatic = tolerance < 0;
    const auto flood = scan::flood(v, seed[0] - 1, seed[1] - 1, seed[2] - 1, volume - 1, tolerance);
    // A flood stops at the most voxels it takes. Stopped among voxels that
    // are all one value, it has no region to give at any tolerance, only
    // the part of them it came to first.
    const char *flat = "Nothing to measure there: that voxel and what is around it are one value, through more of the "
                       "scan than one thing takes. No --tolerance makes a region of it.";
    if (flood->capped && flood->limit < 0) {
        *why = flat;
        return nullptr;
    }
    if (automatic && flood->automatic < 0) {
        *why = flood->failure == "outside"
                   ? "That voxel holds no value."
                   : flood->failure == "small"
                         ? "Nothing stands out to measure there: hardly a voxel around that one is like it. "
                           "Give a --tolerance to say how much to take in."
                         : "Nothing stands out to measure there: what is around that voxel runs on into its "
                           "surroundings. Give a --tolerance to say how much to take in.";
        return nullptr;
    }
    const auto region = scan::grownAt(v, *flood, automatic ? flood->automatic : tolerance);
    if (region->capped && region->count == 0) {
        *why = flat;
        return nullptr;
    }
    return region;
}

// The volume of the thing around one voxel, for stats --grow.
int grown(const QCommandLineParser &parser, const QString &path) {
    const QStringList parts = parser.value("grow").split(',');
    int seed[3] = {0, 0, 0};
    bool ok = parts.size() == 3;
    for (int a = 0; a < 3 && ok; ++a)
        seed[a] = parts[a].trimmed().toInt(&ok);
    if (!ok)
        return fail("--grow is a voxel as x,y,z, counted from 1, as 62,169,197.");
    double tolerance = -1;
    if (parser.isSet("tolerance")) {
        tolerance = parser.value("tolerance").toDouble(&ok);
        if (!ok || !std::isfinite(tolerance) || tolerance < 0)
            return fail("--tolerance is a number, 0 or above.");
    }
    const LoadResult result = scanOf(path, parser, "series");
    if (!result.volume)
        return fail(reason(result, path));
    const Volume &v = *result.volume;
    if (seed[0] < 1 || seed[0] > v.nx || seed[1] < 1 || seed[1] > v.ny || seed[2] < 1 || seed[2] > v.nz)
        return fail(QString("--grow is a voxel of the scan: up to %1,%2,%3.").arg(v.nx).arg(v.ny).arg(v.nz));
    const int volume = parser.value("volume").toInt(&ok);
    if (!ok || volume < 1 || volume > v.nt)
        return fail(QString("--volume is 1 to %1 for this scan.").arg(v.nt));

    const bool automatic = tolerance < 0;
    QString why;
    const auto region = regionAround(v, seed, volume, tolerance, &why);
    if (!region)
        return fail(why);
    const scan::RegionStats s = scan::grownStats(v, *region, volume - 1);
    // Stopped short of the tolerance asked for, the region is the one of a
    // smaller tolerance, and that is said wherever the number is. Not that
    // it is full: it may be the thing alone, where the next step would
    // run on through what surrounds it.
    const QString short_ = QString("stopped at tolerance %1: at the %2 asked for it would take in more than one region holds")
                               .arg(region->tolerance).arg(tolerance);
    if (region->capped)
        print(stderr, "omari: The region was " + short_ + ".");
    if (parser.isSet("json")) {
        QJsonObject json{{"seed", QJsonArray{seed[0], seed[1], seed[2]}}, {"volume", volume},
                         {"tolerance", region->tolerance}, {"automatic", automatic}, {"capped", region->capped},
                         {"count", double(region->count)}, {"mean", s.mean}, {"sd", s.sd}, {"min", s.min}, {"max", s.max}};
        if (region->capped)
            json.insert("tolerance_asked", tolerance);
        insertMeasured(&json, "volume_mm3", "volume_voxels", region->volume, region->millimeters);
        print(json);
    } else {
        const QString size = !region->millimeters ? QString("%1 voxels, of a size the file doesn't give").arg(region->count)
                             : QString("%1 voxels, %2 cm3 (%3 mm3)").arg(region->count).arg(region->volume / 1000, 0, 'f', 2).arg(region->volume, 0, 'f', 1);
        print(stdout, QString("%1 grown from voxel %2,%3,%4 at tolerance %5%6").arg(size).arg(seed[0]).arg(seed[1]).arg(seed[2])
                          .arg(region->tolerance).arg(automatic ? " (worked out from the scan)" : region->capped ? " (" + short_ + ")" : ""));
        print(stdout, QString("Mean %1, sd %2, min %3, max %4").arg(s.mean).arg(s.sd).arg(s.min).arg(s.max));
    }
    return 0;
}

// Numbers given as "a,b,c": as many as `count`, each finite.
bool numbers(const QString &text, int count, double *out) {
    const QStringList parts = text.split(',');
    if (parts.size() != count)
        return false;
    for (int i = 0; i < count; ++i) {
        bool ok = false;
        out[i] = parts[i].trimmed().toDouble(&ok);
        if (!ok || !std::isfinite(out[i]))
            return false;
    }
    return true;
}

// Adds a measurement to the file beside a scan, or takes one out: the one
// command that writes there. The window, when it has the scan open, shows
// what the file now holds.
int measure(const QStringList &arguments) {
    QCommandLineParser parser;
    parser.setApplicationDescription("Add a measurement to those saved beside a scan, where the viewer shows it: a ruler, "
                                     "the values in an ellipse, or the volume of what is around a voxel. Or take one out.");
    parser.addHelpOption();
    parser.addPositionalArgument("scan", "A NIfTI file, a DICOM file, or a folder of DICOM files");
    parser.addOption({"ruler", "A ruler from one point of a slice to another, in its pixels", "column,row,column,row"});
    parser.addOption({"center", "An ellipse: its centre in the slice's pixels, with --radius", "column,row"});
    parser.addOption({"radius", "The ellipse's radii in pixels, across and down; one for a circle of pixels", "a[,b]"});
    parser.addOption({"grow", "A volume: the region grown from this voxel, as x,y,z counted from 1, as stats --grow "
                              "grows it", "x,y,z"});
    parser.addOption({"tolerance", "With --grow, how large a step from one voxel's value to the next the region may "
                                   "take; worked out from the scan when left out", "number"});
    parser.addOption({"plane", "The plane of the slice: axial (the default), coronal or sagittal", "plane", "axial"});
    parser.addOption({"slice", "The slice, counted from 1; the middle one by default", "number"});
    parser.addOption({"volume", "With --grow, the volume of a time series to grow it in, counted from 1", "number", "1"});
    parser.addOption({"note", QString("A few words on what it is, shown with it: up to %1 characters").arg(sidecar::maxNote), "text"});
    parser.addOption({"remove", "Take out a measurement instead, by its place in the list of omari measurements, from 1", "number"});
    parser.addOption({"clear", "Take them all out instead"});
    parser.addOption({"series", "The DICOM series, by its id or its number", "id"});
    parser.addOption({"json", "Print JSON"});
    if (helped(parser, arguments, "measure"))
        return 0;
    if (parser.positionalArguments().size() != 1)
        return fail("measure takes one scan. See omari measure --help.");
    const QString path = parser.positionalArguments().constFirst();
    if (parser.isSet("center") != parser.isSet("radius"))
        return fail("An ellipse takes both --center and --radius.");
    const QStringList asked{parser.isSet("ruler") ? "ruler" : "", parser.isSet("center") ? "region" : "",
                            parser.isSet("grow") ? "volume" : "", parser.isSet("remove") ? "remove" : "",
                            parser.isSet("clear") ? "clear" : ""};
    if (asked.count("") != asked.size() - 1)
        return fail("measure does one thing at a time: --ruler, --center with --radius, --grow, --remove or --clear.");
    const QString what = asked.join("");
    const bool adds = what == "ruler" || what == "region" || what == "volume";
    if (!adds && parser.isSet("note"))
        return fail("--note goes with a measurement that is added.");
    if (what != "volume" && (parser.isSet("tolerance") || parser.isSet("volume")))
        return fail("--tolerance and --volume go with --grow.");
    if ((what == "remove" || what == "clear") && (parser.isSet("plane") || parser.isSet("slice")))
        return fail("--plane and --slice go with a measurement that is added.");
    if (what == "volume" && parser.isSet("slice"))
        return fail("--slice doesn't go with --grow: a volume is on the slice through its voxel.");
    const QString note = parser.value("note").trimmed();
    if (!sidecar::goodNote(note))
        return fail(QString("--note is one line of up to %1 characters.").arg(sidecar::maxNote));
    const int plane = planes.indexOf(parser.value("plane"));
    if (plane < 0)
        return fail("--plane is axial, coronal or sagittal.");

    const LoadResult result = scanOf(path, parser, "series");
    if (!result.volume)
        return fail(reason(result, path));
    const Volume &v = *result.volume;
    const sidecar::Grid grid = sidecar::gridOf(v);
    const QString file = sidecarOf(result, path);
    // A file that can't be read whole is left as it is: writing would lose
    // what is in it. So is a link, which could lead back to the scan.
    if (QFileInfo(file).isSymLink())
        return fail(file + " is a link, which omari doesn't write through.");
    sidecar::Read saved = sidecar::read(file, grid);
    if (!saved.error.isEmpty())
        return fail(sidecarReason(saved, file) + ". It is left as it is.");
    QList<sidecar::Entry> list = saved.entries;

    sidecar::Entry e;
    std::shared_ptr<const scan::Grown> region;
    e.plane = plane;
    e.note = note;
    const int count = plane == 0 ? v.nz : plane == 1 ? v.ny : v.nx;
    bool ok = true;
    const int slice = parser.isSet("slice") ? parser.value("slice").toInt(&ok) : count / 2 + 1;
    if (!ok || slice < 1 || slice > count)
        return fail(QString("--slice is 1 to %1 for this plane.").arg(count));
    e.slice = slice - 1;
    const QRectF bounds = grid.pointBounds(plane);
    const QString off = QString("That is too far off the slice, which is %1 columns by %2 rows.")
                            .arg(plane == 2 ? v.ny : v.nx).arg(plane == 0 ? v.ny : v.nz);
    int removed = -1;
    if (what == "ruler") {
        double at[4];
        if (!numbers(parser.value("ruler"), 4, at))
            return fail("--ruler is two points of the slice, as column,row,column,row.");
        e.kind = 0;
        e.points = {QPointF(at[0], at[1]), QPointF(at[2], at[3])};
        if (!bounds.contains(e.points[0]) || !bounds.contains(e.points[1]))
            return fail(off);
        if (e.points[0] == e.points[1])
            return fail("A ruler runs from one point to another.");
    } else if (what == "region") {
        double column = 0, row = 0, across = 0, down = 0;
        if (!pair(parser.value("center"), &column, &row, false))
            return fail("--center is the ellipse's centre, as column,row.");
        if (!pair(parser.value("radius"), &across, &down, true) || across <= 0 || down <= 0)
            return fail("--radius is one or two numbers above 0, as 10 or 10,6.");
        e.kind = 2;
        e.points = {QPointF(column - across, row - down), QPointF(column + across, row + down)};
        if (!bounds.contains(e.points[0]) || !bounds.contains(e.points[1]))
            return fail(off);
    } else if (what == "volume") {
        double at[3];
        if (!numbers(parser.value("grow"), 3, at) || at[0] != std::floor(at[0]) || at[1] != std::floor(at[1]) || at[2] != std::floor(at[2]))
            return fail("--grow is a voxel as x,y,z, counted from 1, as 62,169,197.");
        if (at[0] < 1 || at[0] > v.nx || at[1] < 1 || at[1] > v.ny || at[2] < 1 || at[2] > v.nz)
            return fail(QString("--grow is a voxel of the scan: up to %1,%2,%3.").arg(v.nx).arg(v.ny).arg(v.nz));
        const int seed[3] = {int(at[0]), int(at[1]), int(at[2])};
        double tolerance = -1;
        if (parser.isSet("tolerance")) {
            tolerance = parser.value("tolerance").toDouble(&ok);
            if (!ok || !std::isfinite(tolerance) || tolerance < 0)
                return fail("--tolerance is a number, 0 or above.");
        }
        const int volume = parser.value("volume").toInt(&ok);
        if (!ok || volume < 1 || volume > v.nt)
            return fail(QString("--volume is 1 to %1 for this scan.").arg(v.nt));
        QString why;
        const auto found = regionAround(v, seed, volume, tolerance, &why);
        if (!found)
            return fail(why);
        if (found->capped)
            print(stderr, QString("omari: The region was stopped at tolerance %1: at the %2 asked for it would take in "
                                  "more than one region holds.").arg(found->tolerance).arg(tolerance));
        e.kind = 3;
        for (int a = 0; a < 3; ++a)
            e.seed[a] = seed[a] - 1;
        e.slice = e.seed[2 - plane];
        e.time = volume - 1;
        e.tolerance = found->tolerance;
        // Kept as the window keeps one: grown again from its voxel and its
        // tolerance when the file is read, and it must come out the same.
        region = scan::grow(v, e.seed[0], e.seed[1], e.seed[2], e.time, e.tolerance);
        e.voxels = region->count;
        e.shape = region->shape;
        if (region->count == 0 || e.tolerance > sidecar::maxTolerance)
            return fail("That region can't be kept beside the scan.");
    } else if (what == "remove") {
        removed = parser.value("remove").toInt(&ok);
        if (!ok || removed < 1 || removed > list.size())
            return fail(list.isEmpty() ? "There are no measurements beside the scan to take out."
                                       : QString("--remove is 1 to %1, as omari measurements lists them.").arg(list.size()));
        list.removeAt(removed - 1);
    } else {
        list.clear();
    }
    if (adds) {
        int volumes = e.kind == 3 ? 1 : 0;
        for (const sidecar::Entry &other : std::as_const(list))
            volumes += other.kind == 3 ? 1 : 0;
        if (list.size() >= sidecar::maxMeasurements || volumes > sidecar::maxVolumes)
            return fail(QString("The file is full: it holds up to %1 measurements, %2 of them volumes.")
                            .arg(sidecar::maxMeasurements).arg(sidecar::maxVolumes));
        list << e;
    }

    if (list.isEmpty()) {
        if (saved.exists && !QFile::remove(file))
            return fail("Couldn't take away " + file);
    } else {
        // Whole or not at all, and only what reads back as it was written.
        const QByteArray bytes = sidecar::format(list, grid);
        const sidecar::Read back = sidecar::parse(bytes, grid);
        if (!back.error.isEmpty() || back.entries != list)
            return fail("Those measurements couldn't be read back, so nothing was written.");
        QSaveFile out(file);
        out.setDirectWriteFallback(false);
        if (!out.open(QIODevice::WriteOnly) || out.write(bytes) != bytes.size() || !out.commit())
            return fail("Couldn't write " + file);
    }

    QJsonObject json{{"file", file}, {"count", int(list.size())}};
    QString line;
    if (adds) {
        QJsonObject item = measured(v, e, region, &line);
        item.insert("number", int(list.size()));
        json.insert("added", item);
        line = QString("Added %1 as number %2 of %3 in %4").arg(note.isEmpty() ? line : note + ": " + line).arg(list.size()).arg(list.size()).arg(file);
    } else {
        json.insert("removed", what == "clear" ? int(saved.entries.size()) : 1);
        line = list.isEmpty() ? (saved.exists ? "No measurements are left, and " + file + " is gone" : "There were no measurements beside the scan")
                              : QString("Took out number %1: %2 are left in %3").arg(removed).arg(list.size()).arg(file);
    }
    if (parser.isSet("json"))
        print(json);
    else
        print(stdout, line);
    return 0;
}

int stats(const QStringList &arguments) {
    QCommandLineParser parser;
    parser.setApplicationDescription("Measure the voxels inside an ellipse on one slice of a scan; or with --grow, the "
                                     "volume of the thing around one voxel; or with --voxel, one voxel in every volume.");
    parser.addHelpOption();
    parser.addPositionalArgument("scan", "A NIfTI file, a DICOM file, or a folder of DICOM files");
    parser.addOption({"plane", "axial (the default), coronal or sagittal", "plane", "axial"});
    parser.addOption({"slice", "The slice, counted from 1; the middle one by default", "number"});
    parser.addOption({"volume", "The volume of a time series, counted from 1", "number", "1"});
    parser.addOption({"series", "The DICOM series, by its id or its number", "id"});
    parser.addOption({"center", "The ellipse's centre in the slice's pixels, as column,row", "column,row"});
    parser.addOption({"radius", "The ellipse's radii in pixels, across and down; one for a circle of pixels", "a[,b]"});
    parser.addOption({"grow", "Measure a volume instead: grow a region from this voxel, as x,y,z counted from 1, through "
                              "the neighbours that are like it. The volume is an estimate: a voxel on the edge of the "
                              "thing counts whole or not at all", "x,y,z"});
    parser.addOption({"tolerance", "With --grow, how large a step from one voxel's value to the next the region may "
                                   "cross; worked out from the scan by default", "value"});
    parser.addOption({"voxel", "Instead of an ellipse: one voxel's value in every volume, as x,y,z counted from 1", "x,y,z"});
    parser.addOption({"json", "Print JSON"});
    if (helped(parser, arguments, "stats"))
        return 0;
    if (parser.positionalArguments().size() != 1)
        return fail("stats takes one scan. See omari stats --help.");
    const QString path = parser.positionalArguments().constFirst();
    // One thing is measured at a time: an option of another's is a mistake,
    // not something to pass over.
    if (parser.isSet("grow")) {
        for (const char *other : {"voxel", "center", "radius", "slice"})
            if (parser.isSet(other))
                return fail(QString("--%1 doesn't go with --grow, which measures a volume from one voxel.").arg(other));
        if (parser.isSet("plane"))
            return fail("--plane doesn't go with --grow, which measures a volume from one voxel.");
        return grown(parser, path);
    }
    if (parser.isSet("tolerance"))
        return fail("--tolerance goes with --grow.");
    if (parser.isSet("voxel"))
        for (const char *other : {"center", "radius", "slice", "volume", "plane"})
            if (parser.isSet(other))
                return fail(QString("--%1 doesn't go with --voxel, which gives one voxel's value in every volume.").arg(other));
    const int plane = planes.indexOf(parser.value("plane"));
    if (plane < 0)
        return fail("--plane is axial, coronal or sagittal.");
    const bool voxel = parser.isSet("voxel");
    double column = 0, row = 0, across = 0, down = 0;
    if (!voxel && (!parser.isSet("center") || !pair(parser.value("center"), &column, &row, false)))
        return fail("--center is the column and row of the ellipse's centre, as 40,52.");
    if (!voxel && (!parser.isSet("radius") || !pair(parser.value("radius"), &across, &down, true) || across <= 0 || down <= 0))
        return fail("--radius is one radius above 0, or two as 10,6.");

    const LoadResult result = scanOf(path, parser, "series");
    if (!result.volume)
        return fail(reason(result, path));
    const Volume &v = *result.volume;
    // One voxel across the volumes, numbered as the window's readout does.
    if (voxel) {
        const QStringList given = parser.value("voxel").split(',');
        const int size[3] = {v.nx, v.ny, v.nz};
        int at[3] = {0, 0, 0};
        bool inside = given.size() == 3;
        for (int axis = 0; inside && axis < 3; ++axis) {
            at[axis] = given[axis].trimmed().toInt(&inside);
            inside = inside && at[axis] >= 1 && at[axis] <= size[axis];
        }
        if (!inside)
            return fail(QString("--voxel is x,y,z, from 1,1,1 to %1,%2,%3 for this scan.").arg(v.nx).arg(v.ny).arg(v.nz));
        QJsonArray values;
        QStringList said;
        for (int t = 0; t < v.nt; ++t) {
            const double value = v.at(at[0] - 1, at[1] - 1, at[2] - 1, t);
            values << value;
            said << QString::number(value);
        }
        if (parser.isSet("json"))
            print(QJsonObject{{"voxel", QJsonArray{at[0], at[1], at[2]}}, {"values", values}});
        else
            print(stdout, said.join(' '));
        return 0;
    }
    const int count = scan::sliceCount(v, plane);
    bool ok = true;
    const int slice = parser.isSet("slice") ? parser.value("slice").toInt(&ok) : count / 2 + 1;
    if (!ok || slice < 1 || slice > count)
        return fail(QString("--slice is 1 to %1 for this plane.").arg(count));
    const int volume = parser.value("volume").toInt(&ok);
    if (!ok || volume < 1 || volume > v.nt)
        return fail(QString("--volume is 1 to %1 for this scan.").arg(v.nt));

    const scan::RegionStats s = scan::ellipseStats(v, plane, slice - 1, volume - 1, column, row, across, down);
    // Nothing inside has no mean to give, and noughts would read as one.
    if (s.count == 0)
        return fail(QString("No voxel of %1 slice %2 is inside that ellipse: the slice is %3 columns by %4 rows, counted from 0.")
                        .arg(planes[plane]).arg(slice).arg(scan::renderSlice(v, plane, slice - 1, volume - 1, 0, 1).width())
                        .arg(scan::renderSlice(v, plane, slice - 1, volume - 1, 0, 1).height()));
    const bool mm = scan::inMillimeters(v, plane);
    const QString unit = mm ? "mm2" : "px2";
    if (parser.isSet("json")) {
        QJsonObject json{{"plane", planes[plane]}, {"slice", slice}, {"volume", volume},
                         {"center", QJsonArray{column, row}}, {"radius", QJsonArray{across, down}},
                         {"count", double(s.count)}, {"mean", s.mean}, {"sd", s.sd}, {"min", s.min}, {"max", s.max}};
        insertMeasured(&json, "area_mm2", "area_px2", s.area, mm);
        print(json);
    } else {
        print(stdout, QString("%1 voxels on %2 slice %3, %4 %5").arg(s.count).arg(planes[plane]).arg(slice).arg(s.area).arg(unit));
        print(stdout, QString("Mean %1, sd %2, min %3, max %4").arg(s.mean).arg(s.sd).arg(s.min).arg(s.max));
    }
    return 0;
}

int exportSlice(const QStringList &arguments) {
    QCommandLineParser parser;
    parser.setApplicationDescription("Save one slice of a scan as a PNG with square pixels.");
    parser.addHelpOption();
    parser.addPositionalArgument("scan", "A NIfTI file, a DICOM file, or a folder of DICOM files");
    parser.addPositionalArgument("output", "The PNG to write");
    parser.addOption({"plane", "axial (the default, but for one image that lies another way), coronal or sagittal", "plane", "axial"});
    parser.addOption({"slice", "The slice, counted from 1; the middle one by default", "number"});
    parser.addOption({"volume", "The volume of a time series, counted from 1", "number", "1"});
    parser.addOption({"series", "The DICOM series, by its id or its number", "id"});
    parser.addOption({"window", "The width of the range of values shown", "width"});
    parser.addOption({"level", "The middle of the range of values shown", "level"});
    parser.addOption({"overlay", "A second scan to draw over the slice, lined up through where each lies in the patient", "scan"});
    parser.addOption({"overlay-series", "The second scan's DICOM series, by its id or its number", "id"});
    parser.addOption({"opacity", "How strongly the overlay shows, 0 to 100", "percent", "50"});
    parser.addOption({"annotate", "Draw the measurements saved beside the scan and the sides of the patient on it, "
                                  "large enough to read"});
    parser.addOption({"register", "Fit the overlay to the scan by the pictures first, as F does in the window"});
    parser.addOption({"json", "Print JSON"});
    if (helped(parser, arguments, "export"))
        return 0;
    if (parser.positionalArguments().size() != 2)
        return fail("export takes a scan and an output file. See omari export --help.");
    const QString path = parser.positionalArguments().at(0);
    const QString output = parser.positionalArguments().at(1);
    int plane = planes.indexOf(parser.value("plane"));
    if (plane < 0)
        return fail("--plane is axial, coronal or sagittal.");
    if (const QString bad = badOutput(output, {path, parser.value("overlay")}); !bad.isEmpty())
        return fail(bad);
    for (const char *other : {"overlay-series", "opacity", "register"})
        if (parser.isSet(other) && !parser.isSet("overlay"))
            return fail(QString("--%1 is for the scan --overlay draws over the slice, and there is none.").arg(other));

    const LoadResult result = scanOf(path, parser, "series");
    if (!result.volume)
        return fail(reason(result, path));
    const Volume &v = *result.volume;
    // One image lying another way is shown as it lies.
    if (!parser.isSet("plane"))
        plane = scan::firstPlane(v);
    const int count = scan::sliceCount(v, plane);
    bool ok = true;
    const int slice = parser.isSet("slice") ? parser.value("slice").toInt(&ok) : count / 2 + 1;
    if (!ok || slice < 1 || slice > count)
        return fail(QString("--slice is 1 to %1 for this plane.").arg(count));
    const int volume = parser.value("volume").toInt(&ok);
    if (!ok || volume < 1 || volume > v.nt)
        return fail(QString("--volume is 1 to %1 for this scan.").arg(v.nt));
    bool widthOk = true, levelOk = true;
    const double width = parser.isSet("window") ? parser.value("window").toDouble(&widthOk) : v.high - v.low;
    const double level = parser.isSet("level") ? parser.value("level").toDouble(&levelOk) : (v.high + v.low) / 2.0;
    if (!widthOk || !levelOk || !(width > 0) || !std::isfinite(width) || !std::isfinite(level))
        return fail("--window is a width above 0, and --level a number.");
    const int opacity = parser.value("opacity").toInt(&ok);
    if (!ok || opacity < 0 || opacity > 100)
        return fail("--opacity is 0 to 100.");

    QImage slicePicture = scan::renderSlice(v, plane, slice - 1, volume - 1, level, width);
    QJsonValue overlay;
    if (parser.isSet("overlay")) {
        // As the window shows a second scan: its first volume, on this scan's
        // grid, in the warm colour map through its own default window.
        const QString second = parser.value("overlay");
        const LoadResult read = scanOf(second, parser, "overlay-series");
        if (!read.volume)
            return fail(reason(read, second));
        const Volume &moving = *read.volume;
        qsizetype covered = 0;
        auto top = scan::resample(moving, v, 0, &covered);
        if (covered == 0)
            return fail(reason(scan::failure("apart"), second));
        QString linedUpBy = moving.located && v.located ? "position" : "centers";
        QJsonValue fitted;
        if (parser.isSet("register")) {
            // A picture asked for fitted is never written unfitted, or it
            // would pass for one. Only when nothing fits better than where
            // the files place the second is that the fit asked for.
            const scan::Fit fit = scan::fitRigid(moving, v);
            if (fit.fitted()) {
                top = scan::resample(moving, v, 0, nullptr, &fit.moved);
                linedUpBy = "fit";
            } else if (fit.failure == "no-gain") {
                print(stderr, "omari: " + second + " stays where the files place it: " + fitReason(fit.failure) + ".");
            } else {
                return fail("Couldn't fit " + second + ": " + fitReason(fit.failure) + ". Nothing was written.");
            }
            fitted = fitJson(fit);
        }
        const double topWidth = moving.high - moving.low;
        const double topLevel = (moving.high + moving.low) / 2.0;
        slicePicture = scan::overlay(slicePicture, *top, plane, slice - 1, topLevel, topWidth, opacity / 100.0, true);
        QJsonObject about{{"scan", QFileInfo(second).absoluteFilePath()},
                          {"opacity", opacity},
                          {"lined_up_by", linedUpBy},
                          {"window", QJsonObject{{"width", topWidth}, {"level", topLevel}}}};
        if (!fitted.isUndefined())
            about.insert("fit", fitted);
        overlay = about;
    }

    QImage image;
    int drawn = 0;
    if (parser.isSet("annotate")) {
        const QString file = sidecarOf(result, path);
        sidecar::Read saved = sidecar::read(file, sidecar::gridOf(v));
        // A picture without measurements that are there would pass for one
        // of a slice that has none.
        if (!saved.error.isEmpty() && saved.error != "partial")
            return fail(sidecarReason(saved, file));
        const auto regions = grownAgain(v, &saved);
        if (saved.error == "partial")
            print(stderr, "omari: " + sidecarReason(saved, file));
        const QVariantList annotations = annotationsOn(v, plane, slice - 1, volume - 1, saved.entries, regions);
        drawn = int(annotations.size());
        const QSizeF mm = scan::pixelSize(v, plane);
        static const QStringList edges[3] = {{"R", "L", "A", "P"}, {"R", "L", "S", "I"}, {"A", "P", "S", "I"}};
        image = drawPicture({slicePicture, slicePicture.width() * mm.width() / (slicePicture.height() * mm.height()),
                             annotations, QColor("#ffd60a"), 0, v.oriented ? edges[plane] : QStringList()});
    } else {
        image = scan::squarePixels(v, plane, slicePicture);
    }
    if (!scan::savePng(image, output))
        return fail("Couldn't write " + output);
    if (parser.isSet("json")) {
        QJsonObject json{{"output", QFileInfo(output).absoluteFilePath()}, {"plane", planes[plane]}, {"slice", slice},
                         {"slices", count}, {"volume", volume}, {"width", image.width()}, {"height", image.height()},
                         {"window", QJsonObject{{"width", width}, {"level", level}}}};
        if (!overlay.isUndefined())
            json.insert("overlay", overlay);
        if (parser.isSet("annotate"))
            json.insert("measurements", drawn);
        print(json);
    } else {
        print(stdout, QString("Wrote %1: %2 slice %3 of %4, %5 x %6").arg(output, planes[plane]).arg(slice).arg(count).arg(image.width()).arg(image.height()));
        if (parser.isSet("annotate"))
            print(stdout, QString("%1 saved measurements drawn on it").arg(drawn));
        if (!overlay.isUndefined() && overlay.toObject().value("lined_up_by") == "centers")
            print(stdout, "Lined up by their centers: the scans don't both say where they lie");
        const QJsonObject fit = overlay.toObject().value("fit").toObject();
        if (fit.value("fitted").toBool())
            print(stdout, QString("Fitted by the pictures: moved %1 mm, turned %2 degrees")
                              .arg(fit.value("distance_mm").toDouble(), 0, 'f', 1)
                              .arg(fit.value("angle_degrees").toDouble(), 0, 'f', 1));
    }
    return 0;
}

// Three numbers given as "a,b,c".
bool triple(const QString &text, double out[3]) {
    const QStringList parts = text.split(',');
    if (parts.size() != 3)
        return false;
    for (int i = 0; i < 3; ++i) {
        bool ok = false;
        out[i] = parts[i].trimmed().toDouble(&ok);
        if (!ok || !std::isfinite(out[i]))
            return false;
    }
    return true;
}

const QStringList styles{"cut", "whole", "see-through", "cut-see-through"};

int render(const QStringList &arguments) {
    QCommandLineParser parser;
    parser.setApplicationDescription(
        "Save a picture of a scan in 3D: the surface of the patient, cut open at a point to show the scan's own "
        "values on the cut faces.");
    parser.addHelpOption();
    parser.addPositionalArgument("scan", "A NIfTI file, a DICOM file, or a folder of DICOM files");
    parser.addPositionalArgument("output", "The PNG to write");
    parser.addOption({"size", "The picture's size in pixels, as 1024x1024 (the default)", "WxH", "1024x1024"});
    parser.addOption({"azimuth", "Where the eye is around the patient, in degrees: 0 in front, 90 at the patient's "
                                 "left, 180 behind (35 by default)", "degrees", "35"});
    parser.addOption({"elevation", "How far above the eye is, in degrees, -89 to 89 (15 by default)", "degrees", "15"});
    parser.addOption({"zoom", "How much larger than fitted the scan is drawn (1 by default)", "factor", "1"});
    parser.addOption({"style", "cut (the default), whole, see-through or cut-see-through", "style", "cut"});
    parser.addOption({"point", "The voxel the cut goes through, as x,y,z counted from 1; the middle by default", "x,y,z"});
    parser.addOption({"volume", "The volume of a time series, counted from 1", "number", "1"});
    parser.addOption({"series", "The DICOM series, by its id or its number", "id"});
    parser.addOption({"window", "The width of the range of values the cut faces show", "width"});
    parser.addOption({"level", "The middle of the range of values the cut faces show", "level"});
    parser.addOption({"mark", "A second scan whose voxels above zero are drawn in the highlight color, such as a "
                              "segmentation of this one", "scan"});
    parser.addOption({"measured", "Draw the volumes saved beside the scan in the highlight color, as the window does"});
    parser.addOption({"background", "The color behind the scan (black by default)", "color", "#000000"});
    parser.addOption({"highlight", "The color of what is marked", "color", "#ffd60a"});
    parser.addOption({"json", "Print JSON"});
    if (helped(parser, arguments, "render"))
        return 0;
    if (parser.positionalArguments().size() != 2)
        return fail("render takes a scan and an output file. See omari render --help.");
    const QString path = parser.positionalArguments().at(0);
    const QString output = parser.positionalArguments().at(1);
    if (const QString bad = badOutput(output, {path, parser.value("mark")}); !bad.isEmpty())
        return fail(bad);

    scan::View3D view;
    const QStringList size = parser.value("size").split('x');
    bool wide = false, tall = false;
    view.size = size.size() == 2 ? QSize(size[0].toInt(&wide), size[1].toInt(&tall)) : QSize();
    if (!wide || !tall || view.size.width() < 16 || view.size.height() < 16 || view.size.width() > 8192 || view.size.height() > 8192)
        return fail("--size is a width and a height from 16 to 8192, as 1024x768.");
    bool turned = false, lifted = false, zoomed = false;
    view.azimuth = parser.value("azimuth").toDouble(&turned);
    view.elevation = parser.value("elevation").toDouble(&lifted);
    view.zoom = parser.value("zoom").toDouble(&zoomed);
    if (!turned || !lifted || !std::isfinite(view.azimuth) || !(view.elevation >= -89 && view.elevation <= 89))
        return fail("--azimuth is a number of degrees, and --elevation one from -89 to 89.");
    if (!zoomed || !(view.zoom >= 0.1 && view.zoom <= 20))
        return fail("--zoom is 0.1 to 20.");
    const int style = styles.indexOf(parser.value("style"));
    if (style < 0)
        return fail("--style is cut, whole, see-through or cut-see-through.");
    if (parser.isSet("mark") && parser.isSet("measured"))
        return fail("--mark and --measured each say what to draw in the highlight color: give one of them.");
    if (style == 1 && (parser.isSet("mark") || parser.isSet("measured")))
        return fail("What is marked shows on the cut faces or through a see-through shell: with --style whole nothing of it would.");
    view.cut = style == 0 || style == 3;
    view.glass = style >= 2;
    view.background = QColor::fromString(parser.value("background"));
    view.highlight = QColor::fromString(parser.value("highlight"));
    if (!view.background.isValid() || !view.highlight.isValid())
        return fail("--background and --highlight are colors, as #1e1e2e.");

    const LoadResult result = scanOf(path, parser, "series");
    if (!result.volume)
        return fail(reason(result, path));
    const Volume &v = *result.volume;
    bool ok = true;
    const int volume = parser.value("volume").toInt(&ok);
    if (!ok || volume < 1 || volume > v.nt)
        return fail(QString("--volume is 1 to %1 for this scan.").arg(v.nt));
    bool widthOk = true, levelOk = true;
    view.width = parser.isSet("window") ? parser.value("window").toDouble(&widthOk) : v.high - v.low;
    view.level = parser.isSet("level") ? parser.value("level").toDouble(&levelOk) : (v.high + v.low) / 2.0;
    if (!widthOk || !levelOk || !(view.width > 0) || !std::isfinite(view.width) || !std::isfinite(view.level))
        return fail("--window is a width above 0, and --level a number.");
    double point[3] = {v.nx / 2 + 1.0, v.ny / 2 + 1.0, v.nz / 2 + 1.0};
    const int counts[3] = {v.nx, v.ny, v.nz};
    if (parser.isSet("point") && !triple(parser.value("point"), point))
        return fail("--point is a voxel as x,y,z.");
    for (int a = 0; a < 3; ++a) {
        if (point[a] < 1 || point[a] > counts[a])
            return fail(QString("--point is within 1,1,1 and %1,%2,%3 for this scan.").arg(v.nx).arg(v.ny).arg(v.nz));
        view.point[a] = point[a] - 1;
    }

    QElapsedTimer timer;
    timer.start();
    const auto solid = scan::Solid::prepare(result.volume, volume - 1);
    if (solid->problem() == "thin")
        return fail("The scan is too thin to draw in 3D: it has fewer than 8 voxels along an axis.");
    if (!solid->problem().isEmpty())
        return fail("There is nothing in the scan to draw in 3D: no patient to tell from the air.");
    std::shared_ptr<const scan::Marked> marked;
    qsizetype markedVoxels = 0;
    if (parser.isSet("mark")) {
        // Put on this scan's grid through where each lies in the patient, as
        // an overlay is, and marked where more than half a voxel is above
        // zero. So it is made a scan of ones and zeros first: put on the grid
        // as it is, a label of 4 would mark what is an eighth inside it, and
        // a map of likelihoods below a half nothing at all.
        const QString second = parser.value("mark");
        const LoadResult read = loadScan(second);
        if (!read.volume)
            return fail(reason(read, second));
        Volume above = *read.volume;
        bool any = false;
        for (float &value : above.voxels) {
            value = value > 0 ? 1.0f : 0.0f;
            any = any || value > 0;
        }
        qsizetype covered = 0;
        const auto placed = scan::resample(above, v, 0, &covered);
        if (covered == 0)
            return fail(reason(scan::failure("apart"), second));
        auto mask = std::make_shared<QVector<quint8>>(qsizetype(v.nx) * v.ny * v.nz, 0);
        for (qsizetype i = 0; i < mask->size(); ++i)
            if (placed->voxels[i] > 0.5f) {
                (*mask)[i] = 1;
                ++markedVoxels;
            }
        marked = solid->mark(mask);
        if (!marked)
            return fail(any ? "What is above zero in " + second + " covers less than half of any voxel of the scan, so "
                              "nothing is marked."
                            : "Nothing in " + second + " is above zero, so nothing is marked.");
    }
    int measuredVolumes = 0;
    if (parser.isSet("measured")) {
        const QString file = sidecarOf(result, path);
        sidecar::Read saved = sidecar::read(file, sidecar::gridOf(v));
        if (!saved.error.isEmpty() && saved.error != "partial")
            return fail(sidecarReason(saved, file));
        const auto regions = grownAgain(v, &saved);
        if (saved.error == "partial")
            print(stderr, "omari: " + sidecarReason(saved, file));
        QList<scan::MarkBox> boxes;
        for (const auto &region : regions) {
            if (!region)
                continue;
            scan::MarkBox box;
            std::copy_n(region->from, 3, box.from);
            std::copy_n(region->size, 3, box.size);
            box.mask = region->mask;
            boxes << box;
            markedVoxels += region->count;
            ++measuredVolumes;
        }
        marked = solid->mark(boxes);
        if (!marked)
            return fail("No volume is saved beside the scan to draw: omari measure --grow adds one, and so does Shift+G "
                        "in the window, saved with Ctrl+S.");
    }
    const double prepared = timer.restart() / 1000.0;
    const QImage image = solid->render(view, marked.get());
    const double drawn = timer.elapsed() / 1000.0;
    if (!scan::savePng(image, output))
        return fail("Couldn't write " + output);
    if (parser.isSet("json")) {
        QJsonObject json{{"output", QFileInfo(output).absoluteFilePath()}, {"width", image.width()}, {"height", image.height()},
                         {"azimuth", view.azimuth}, {"elevation", view.elevation}, {"zoom", view.zoom},
                         {"style", styles[style]}, {"point", QJsonArray{point[0], point[1], point[2]}}, {"volume", volume},
                         {"window", QJsonObject{{"width", view.width}, {"level", view.level}}},
                         {"oriented", v.oriented},
                         {"seconds", QJsonObject{{"prepare", prepared}, {"render", drawn}}}};
        if (marked)
            json.insert("marked_voxels", double(markedVoxels));
        if (parser.isSet("measured"))
            json.insert("measured_volumes", measuredVolumes);
        print(json);
    } else {
        print(stdout, QString("Wrote %1: %2 x %3, %4, from %5 degrees around and %6 above").arg(output).arg(image.width()).arg(image.height())
                          .arg(styles[style]).arg(view.azimuth).arg(view.elevation));
        if (!v.oriented)
            print(stdout, "No orientation in the file: the axes are the file's own, and the sides may be swapped");
    }
    return 0;
}

int registerScans(const QStringList &arguments) {
    QCommandLineParser parser;
    parser.setApplicationDescription(
        "Fit a second scan to the first by the pictures: the rigid movement (three shifts, three turns) that lays it "
        "best on the first, from where the files place it, for a patient who moved between the two.");
    parser.addHelpOption();
    parser.addPositionalArgument("first", "The scan to fit to");
    parser.addPositionalArgument("second", "The scan to move; of a time series, its first volume");
    parser.addOption({"series", "The first scan's DICOM series, by its id", "id"});
    parser.addOption({"second-series", "The second scan's DICOM series, by its id or its number", "id"});
    parser.addOption({"json", "Print JSON"});
    if (helped(parser, arguments, "register"))
        return 0;
    if (parser.positionalArguments().size() != 2)
        return fail("register takes two scans. See omari register --help.");
    const QString firstPath = parser.positionalArguments().at(0), secondPath = parser.positionalArguments().at(1);
    const LoadResult first = scanOf(firstPath, parser, "series");
    if (!first.volume)
        return fail(reason(first, firstPath));
    const LoadResult second = scanOf(secondPath, parser, "second-series");
    if (!second.volume)
        return fail(reason(second, secondPath));
    qsizetype covered = 0;
    scan::resample(*second.volume, *first.volume, 0, &covered);
    if (covered == 0)
        return fail(reason(scan::failure("apart"), secondPath));

    const scan::Fit fit = scan::fitRigid(*second.volume, *first.volume);
    const bool centred = !first.volume->located || !second.volume->located;
    if (parser.isSet("json")) {
        QJsonObject json = fitJson(fit);
        json.insert("started_from", centred ? "centers" : "position");
        print(json);
    } else if (fit.fitted()) {
        print(stdout, QString("Fitted: moved %1 mm (%2, %3, %4 along left, posterior, superior), turned %5 degrees "
                              "(%6, %7, %8 about them)")
                          .arg(fit.distance, 0, 'f', 2)
                          .arg(fit.shift[0], 0, 'f', 2)
                          .arg(fit.shift[1], 0, 'f', 2)
                          .arg(fit.shift[2], 0, 'f', 2)
                          .arg(fit.angle, 0, 'f', 2)
                          .arg(fit.degrees[0], 0, 'f', 2)
                          .arg(fit.degrees[1], 0, 'f', 2)
                          .arg(fit.degrees[2], 0, 'f', 2));
        print(stdout, QString("Alike %1 before, %2 after (normalized mutual information, 1 to 2); %3% of the first "
                              "covered; %4 s")
                          .arg(fit.before, 0, 'f', 3)
                          .arg(fit.after, 0, 'f', 3)
                          .arg(fit.overlap * 100, 0, 'f', 0)
                          .arg(fit.seconds, 0, 'f', 2));
        if (centred)
            print(stdout, "Started from their centers: the scans don't both say where they lie");
    }
    if (!fit.fitted())
        return fail("Couldn't fit " + secondPath + ": " + fitReason(fit.failure) + ".");
    return 0;
}

// As Hype does: one shared copy, linked into Claude Code, found directly by Codex.
int skill(const QStringList &arguments) {
    QCommandLineParser parser;
    parser.setApplicationDescription("Print the skill for coding agents, or install it in ~/.agents/skills/omari "
                                     "and link it for Claude Code.");
    parser.addHelpOption();
    parser.addOption({"json", "Print JSON"});
    if (helped(parser, arguments, "skill [install]"))
        return 0;
    const QStringList args = parser.positionalArguments();
    if (!args.isEmpty() && args != QStringList{"install"})
        return fail("Use omari skill to print the skill, or omari skill install.");

    QFile bundled(":/skill.md");
    if (!bundled.open(QIODevice::ReadOnly))
        return fail("Could not read the bundled skill.");
    const QByteArray text = bundled.readAll();
    if (args.isEmpty()) {
        if (parser.isSet("json"))
            print(QJsonObject{{"skill", QString::fromUtf8(text)}});
        else
            fputs(text.constData(), stdout);
        return 0;
    }

    const QDir home = QDir::home();
    const QString directory = home.filePath(".agents/skills/omari");
    const bool claude = home.exists(".claude");
    const QDir claudeSkills(home.filePath(".claude/skills"));
    const QString link = claudeSkills.filePath("omari");
    const QFileInfo folder(directory);
    if (folder.isSymLink() && !folder.isDir())
        return fail(directory + " is a link that doesn't lead to a folder. Leaving it alone.");
    QSaveFile file(directory + "/SKILL.md");
    file.setDirectWriteFallback(false);
    if (QFileInfo(file.fileName()).isSymLink())
        return fail(file.fileName() + " is a link to another file. Leaving it alone.");
    if (!QDir().mkpath(directory))
        return fail("Could not write " + file.fileName());

    // The two skills folders may already be the same through a parent
    // link. On a first install that link may only resolve after mkpath.
    const QFileInfo existing(link);
    const bool needsLink = claude && !existing.exists() && !existing.isSymLink();
    if (claude && !needsLink) {
        const QString target = QFileInfo(directory).canonicalFilePath();
        if (target.isEmpty() || existing.canonicalFilePath() != target)
            return fail(link + " already points elsewhere. Leaving it alone.");
    }
    if (needsLink && !home.mkpath(".claude/skills"))
        return fail("Could not link " + link);
    if (!file.open(QIODevice::WriteOnly) || file.write(text) != text.size() || !file.commit())
        return fail("Could not write " + file.fileName());
    if (needsLink && !QFile::link(QDir(claudeSkills.canonicalPath()).relativeFilePath(directory), link))
        return fail("Could not link " + link);
    if (parser.isSet("json")) {
        print(QJsonObject{{"file", file.fileName()}, {"link", claude ? QJsonValue(link) : QJsonValue::Null}});
    } else {
        print(stdout, "Installed " + file.fileName());
        if (claude)
            print(stdout, "Linked " + link);
    }
    return 0;
}

}

QString cliSummary() {
    return "Viewer:\n"
           "  [open] [scan] [second]        Open the viewer, on a scan if one is given,\n"
           "                                compared with a second if one follows\n\n"
           "Commands that need no display (omari <command> --help for options):\n"
           "  info <scan>                   Describe a scan and the series beside it\n"
           "  export <scan> <output.png>    Save one slice as a PNG, with --annotate its\n"
           "                                measurements, with --overlay <scan> drawn over it\n"
           "  render <scan> <output.png>    Save a picture of the scan in 3D, cut open at a point\n"
           "  stats <scan>                  Measure the voxels in an ellipse on a slice, with\n"
           "                                --grow x,y,z the volume of what is there, or with\n"
           "                                --voxel x,y,z one voxel in every volume\n"
           "  measurements <scan>           List the measurements saved beside a scan\n"
           "  measure <scan>                Add a ruler, a region or a grown volume to them,\n"
           "                                with a --note, where the viewer shows it\n"
           "  register <first> <second>     Fit the second scan to the first by the pictures\n"
           "  skill [install]               Print the skill for coding agents, or install it\n\n"
           "A scan is a NIfTI file (.nii, .nii.gz), a DICOM file with the rest of its\n"
           "series, or a folder holding DICOM series.";
}

bool isCliCommand(const QString &word) {
    return QStringList{"info", "export", "render", "stats", "measurements", "measure", "register", "skill", "help"}.contains(word);
}

int runCli(const QStringList &arguments) {
    const QString command = arguments.value(1);
    if (command == "info")
        return info(arguments);
    if (command == "export")
        return exportSlice(arguments);
    if (command == "render")
        return render(arguments);
    if (command == "stats")
        return stats(arguments);
    if (command == "measurements")
        return measurements(arguments);
    if (command == "measure")
        return measure(arguments);
    if (command == "register")
        return registerScans(arguments);
    if (command == "skill")
        return skill(arguments);
    print(stdout, "Usage: omari [command] [options]\n\n" + cliSummary());
    return 0;
}
