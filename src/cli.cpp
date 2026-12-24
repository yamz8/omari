#include "cli.h"

#include <QCommandLineParser>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

#include <cmath>
#include <cstdio>

#include "picture.h"
#include "register.h"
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
                                 : path + " isn't a NIfTI or DICOM scan";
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

// The saved measurements on one slice, labeled as the window labels them.
QVariantList annotationsOn(const Volume &v, int plane, int slice, int volume, const QList<sidecar::Entry> &entries) {
    const char *unit = scan::inMillimeters(v, plane) ? "mm" : "px";
    const QLocale english(QLocale::English);
    auto value = [&](double number) {
        const double size = std::abs(number);
        return english.toString(number, 'f', number == std::round(number) || size >= 100 ? 0 : size >= 10 ? 1 : 2);
    };
    QVariantList out;
    for (const sidecar::Entry &e : entries) {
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
    parser.addOption({"series", "The DICOM series to describe, by its id", "id"});
    parser.addOption({"json", "Print JSON"});
    parser.process(QStringList{arguments[0] + " info"} + arguments.mid(2));
    if (parser.positionalArguments().size() != 1)
        return fail("info takes one scan. See omari info --help.");
    const QString path = parser.positionalArguments().constFirst();
    const LoadResult result = loadScan(path, parser.isSet("series") ? parser.value("series") : QString());
    if (!result.volume)
        return fail(reason(result, path));
    const Volume &v = *result.volume;
    const QString file = sidecarOf(result, path);
    const sidecar::Read saved = sidecar::read(file, sidecar::gridOf(v));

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
        print(stdout, QString("Voxel 0,0,0 at %1, %2, %3 mm").arg(v.origin[0]).arg(v.origin[1]).arg(v.origin[2]));
    for (const SeriesInfo &s : result.series) {
        print(stdout, QString("%1 series %2  %3  %4 images  %5 x %6  %7")
                          .arg(s.id == result.seriesId ? "*" : " ")
                          .arg(s.number)
                          .arg(seriesName(s))
                          .arg(s.images)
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

int measurements(const QStringList &arguments) {
    QCommandLineParser parser;
    parser.setApplicationDescription("List the measurements saved beside a scan in the viewer, with their numbers.");
    parser.addHelpOption();
    parser.addPositionalArgument("scan", "A NIfTI file, a DICOM file, or a folder of DICOM files");
    parser.addOption({"series", "The DICOM series, by its id", "id"});
    parser.addOption({"json", "Print JSON"});
    parser.process(QStringList{arguments[0] + " measurements"} + arguments.mid(2));
    if (parser.positionalArguments().size() != 1)
        return fail("measurements takes one scan. See omari measurements --help.");
    const QString path = parser.positionalArguments().constFirst();
    const LoadResult result = loadScan(path, parser.isSet("series") ? parser.value("series") : QString());
    if (!result.volume)
        return fail(reason(result, path));
    const Volume &v = *result.volume;
    const QString file = sidecarOf(result, path);
    const sidecar::Read saved = sidecar::read(file, sidecar::gridOf(v));
    // A file that couldn't be read at all is an error; one read in part
    // gives what it could, and says what it couldn't.
    if (!saved.error.isEmpty() && saved.error != "partial")
        return fail(sidecarReason(saved, file));
    if (saved.error == "partial")
        print(stderr, "omari: " + sidecarReason(saved, file));

    // The numbers are worked out from the scan, as the window does, of its
    // first volume.
    QJsonArray list;
    QStringList lines;
    for (const sidecar::Entry &e : saved.entries) {
        const QList<QPointF> &p = e.points;
        QJsonArray points;
        for (const QPointF &point : p)
            points << QJsonArray{point.x(), point.y()};
        QJsonObject item{{"kind", sidecar::kindName(e.kind)}, {"plane", planes[e.plane]}, {"slice", e.slice + 1},
                         {"points", points}};
        const bool mm = scan::inMillimeters(v, e.plane);
        const QString unit = mm ? "mm" : "px";
        const QString where = QString("%1 slice %2").arg(planes[e.plane]).arg(e.slice + 1);
        if (e.kind == 0) {
            const double length = scan::distance(v, e.plane, p[0], p[1]);
            insertMeasured(&item, "length_mm", "length_px", length, mm);
            lines << QString("ruler on %1: %2 %3").arg(where).arg(length, 0, 'f', 2).arg(unit);
        } else if (e.kind == 1) {
            const double degrees = scan::angle(v, e.plane, p[0], p[1], p[2]);
            item.insert("degrees", degrees);
            lines << QString("angle on %1: %2 degrees").arg(where).arg(degrees, 0, 'f', 2);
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
            lines << (s.count > 0 ? QString("region on %1: %2 voxels, %3 %8, mean %4, sd %5, min %6, max %7")
                                        .arg(where).arg(s.count).arg(s.area, 0, 'f', 2).arg(s.mean).arg(s.sd).arg(s.min).arg(s.max).arg(unit + "2")
                                  : QString("region on %1: no voxels inside, %2 %3").arg(where).arg(s.area, 0, 'f', 2).arg(unit + "2"));
        }
        list << item;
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

int stats(const QStringList &arguments) {
    QCommandLineParser parser;
    parser.setApplicationDescription("Measure the voxels inside an ellipse on one slice of a scan.");
    parser.addHelpOption();
    parser.addPositionalArgument("scan", "A NIfTI file, a DICOM file, or a folder of DICOM files");
    parser.addOption({"plane", "axial (the default), coronal or sagittal", "plane", "axial"});
    parser.addOption({"slice", "The slice, counted from 1; the middle one by default", "number"});
    parser.addOption({"volume", "The volume of a time series, counted from 1", "number", "1"});
    parser.addOption({"series", "The DICOM series, by its id", "id"});
    parser.addOption({"center", "The ellipse's centre in the slice's pixels, as column,row", "column,row"});
    parser.addOption({"radius", "The ellipse's radii in pixels, across and down; one for a circle of pixels", "a[,b]"});
    parser.addOption({"json", "Print JSON"});
    parser.process(QStringList{arguments[0] + " stats"} + arguments.mid(2));
    if (parser.positionalArguments().size() != 1)
        return fail("stats takes one scan. See omari stats --help.");
    const QString path = parser.positionalArguments().constFirst();
    const int plane = planes.indexOf(parser.value("plane"));
    if (plane < 0)
        return fail("--plane is axial, coronal or sagittal.");
    double column = 0, row = 0, across = 0, down = 0;
    if (!parser.isSet("center") || !pair(parser.value("center"), &column, &row, false))
        return fail("--center is the column and row of the ellipse's centre, as 40,52.");
    if (!parser.isSet("radius") || !pair(parser.value("radius"), &across, &down, true) || across <= 0 || down <= 0)
        return fail("--radius is one radius above 0, or two as 10,6.");

    const LoadResult result = loadScan(path, parser.isSet("series") ? parser.value("series") : QString());
    if (!result.volume)
        return fail(reason(result, path));
    const Volume &v = *result.volume;
    const int count = scan::sliceCount(v, plane);
    bool ok = true;
    const int slice = parser.isSet("slice") ? parser.value("slice").toInt(&ok) : count / 2 + 1;
    if (!ok || slice < 1 || slice > count)
        return fail(QString("--slice is 1 to %1 for this plane.").arg(count));
    const int volume = parser.value("volume").toInt(&ok);
    if (!ok || volume < 1 || volume > v.nt)
        return fail(QString("--volume is 1 to %1 for this scan.").arg(v.nt));

    const scan::RegionStats s = scan::ellipseStats(v, plane, slice - 1, volume - 1, column, row, across, down);
    const bool mm = scan::inMillimeters(v, plane);
    const QString unit = mm ? "mm2" : "px2";
    if (parser.isSet("json")) {
        QJsonObject json{{"plane", planes[plane]}, {"slice", slice}, {"volume", volume},
                         {"center", QJsonArray{column, row}}, {"radius", QJsonArray{across, down}},
                         {"count", double(s.count)}, {"mean", s.mean}, {"sd", s.sd}, {"min", s.min}, {"max", s.max}};
        insertMeasured(&json, "area_mm2", "area_px2", s.area, mm);
        print(json);
    } else if (s.count == 0) {
        print(stdout, QString("No voxels inside, on %1 slice %2; the ellipse covers %3 %4").arg(planes[plane]).arg(slice).arg(s.area).arg(unit));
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
    parser.addOption({"plane", "axial (the default), coronal or sagittal", "plane", "axial"});
    parser.addOption({"slice", "The slice, counted from 1; the middle one by default", "number"});
    parser.addOption({"volume", "The volume of a time series, counted from 1", "number", "1"});
    parser.addOption({"series", "The DICOM series, by its id", "id"});
    parser.addOption({"window", "The width of the range of values shown", "width"});
    parser.addOption({"level", "The middle of the range of values shown", "level"});
    parser.addOption({"overlay", "A second scan to draw over the slice, lined up through where each lies in the patient", "scan"});
    parser.addOption({"overlay-series", "The second scan's DICOM series, by its id", "id"});
    parser.addOption({"opacity", "How strongly the overlay shows, 0 to 100", "percent", "50"});
    parser.addOption({"annotate", "Draw the measurements saved beside the scan and the sides of the patient on it, "
                                  "large enough to read"});
    parser.addOption({"register", "Fit the overlay to the scan by the pictures first, as F does in the window"});
    parser.addOption({"json", "Print JSON"});
    parser.process(QStringList{arguments[0] + " export"} + arguments.mid(2));
    if (parser.positionalArguments().size() != 2)
        return fail("export takes a scan and an output file. See omari export --help.");
    const QString path = parser.positionalArguments().at(0);
    const QString output = parser.positionalArguments().at(1);
    const int plane = planes.indexOf(parser.value("plane"));
    if (plane < 0)
        return fail("--plane is axial, coronal or sagittal.");

    const LoadResult result = loadScan(path, parser.isSet("series") ? parser.value("series") : QString());
    if (!result.volume)
        return fail(reason(result, path));
    const Volume &v = *result.volume;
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
    if (!widthOk || !levelOk || width <= 0)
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
        const LoadResult read = loadScan(second, parser.isSet("overlay-series") ? parser.value("overlay-series") : QString());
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
        const sidecar::Read saved = sidecar::read(file, sidecar::gridOf(v));
        // A picture without measurements that are there would pass for one
        // of a slice that has none.
        if (!saved.error.isEmpty() && saved.error != "partial")
            return fail(sidecarReason(saved, file));
        if (saved.error == "partial")
            print(stderr, "omari: " + sidecarReason(saved, file));
        const QVariantList annotations = annotationsOn(v, plane, slice - 1, volume - 1, saved.entries);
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

int registerScans(const QStringList &arguments) {
    QCommandLineParser parser;
    parser.setApplicationDescription(
        "Fit a second scan to the first by the pictures: the rigid movement (three shifts, three turns) that lays it "
        "best on the first, from where the files place it, for a patient who moved between the two.");
    parser.addHelpOption();
    parser.addPositionalArgument("first", "The scan to fit to");
    parser.addPositionalArgument("second", "The scan to move; of a time series, its first volume");
    parser.addOption({"series", "The first scan's DICOM series, by its id", "id"});
    parser.addOption({"second-series", "The second scan's DICOM series, by its id", "id"});
    parser.addOption({"json", "Print JSON"});
    parser.process(QStringList{arguments[0] + " register"} + arguments.mid(2));
    if (parser.positionalArguments().size() != 2)
        return fail("register takes two scans. See omari register --help.");
    const QString firstPath = parser.positionalArguments().at(0), secondPath = parser.positionalArguments().at(1);
    const LoadResult first = loadScan(firstPath, parser.isSet("series") ? parser.value("series") : QString());
    if (!first.volume)
        return fail(reason(first, firstPath));
    const LoadResult second = loadScan(secondPath, parser.isSet("second-series") ? parser.value("second-series") : QString());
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
    QFile bundled(":/skill.md");
    if (!bundled.open(QIODevice::ReadOnly))
        return 1;
    const QByteArray text = bundled.readAll();
    if (arguments.size() < 3) {
        fputs(text.constData(), stdout);
        return 0;
    }
    if (arguments.at(2) != "install")
        return fail("Use omari skill to print the skill, or omari skill install.");
    const QDir home = QDir::home();
    const QString directory = home.filePath(".agents/skills/omari");
    QSaveFile file(directory + "/SKILL.md");
    if (!QDir().mkpath(directory) || !file.open(QIODevice::WriteOnly) || file.write(text) < 0 || !file.commit())
        return fail("Could not write " + file.fileName());
    print(stdout, "Installed " + file.fileName());
    if (!home.exists(".claude"))
        return 0;
    const QString link = home.filePath(".claude/skills/omari");
    const QFileInfo existing(link);
    if (existing.isSymLink())
        QFile::remove(link);
    else if (existing.exists())
        return fail(link + " exists and is not a link; leaving it alone.");
    if (!home.mkpath(".claude/skills") || !QFile::link("../../.agents/skills/omari", link))
        return fail("Could not link " + link);
    print(stdout, "Linked " + link);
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
           "  stats <scan>                  Measure the voxels in an ellipse on a slice\n"
           "  measurements <scan>           List the measurements saved beside a scan\n"
           "  register <first> <second>     Fit the second scan to the first by the pictures\n"
           "  skill [install]               Print the skill for coding agents, or install it\n\n"
           "A scan is a NIfTI file (.nii, .nii.gz), a DICOM file with the rest of its\n"
           "series, or a folder holding DICOM series.";
}

bool isCliCommand(const QString &word) {
    return QStringList{"info", "export", "stats", "measurements", "register", "skill", "help"}.contains(word);
}

int runCli(const QStringList &arguments) {
    const QString command = arguments.value(1);
    if (command == "info")
        return info(arguments);
    if (command == "export")
        return exportSlice(arguments);
    if (command == "stats")
        return stats(arguments);
    if (command == "measurements")
        return measurements(arguments);
    if (command == "register")
        return registerScans(arguments);
    if (command == "skill")
        return skill(arguments);
    print(stdout, "Usage: omari [command] [options]\n\n" + cliSummary());
    return 0;
}
