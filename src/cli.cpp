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
           : e == "empty-folder" ? "No DICOM images in " + path
           : e == "ffmpeg"       ? "Reading " + result.detail + " images needs ffmpeg"
                                 : path + " isn't a NIfTI or DICOM scan";
}

const QStringList planes{"axial", "coronal", "sagittal"};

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

    if (parser.isSet("json")) {
        QJsonObject details;
        for (const Detail &detail : v.details)
            details.insert(detail.key, detail.value);
        QJsonArray series;
        for (const SeriesInfo &s : result.series) {
            series << QJsonObject{{"id", s.id}, {"number", s.number}, {"description", s.description},
                                  {"modality", s.modality}, {"images", s.images}, {"columns", s.columns},
                                  {"rows", s.rows}, {"open", s.id == result.seriesId}};
        }
        print(QJsonObject{{"description", v.description},
                          {"modality", v.modality},
                          {"size", QJsonArray{v.nx, v.ny, v.nz}},
                          {"volumes", v.nt},
                          {"voxel_mm", QJsonArray{v.sx, v.sy, v.sz}},
                          {"oriented", v.oriented},
                          {"slices", QJsonObject{{"axial", v.nz}, {"coronal", v.ny}, {"sagittal", v.nx}}},
                          {"min", v.min},
                          {"max", v.max},
                          {"window", QJsonObject{{"width", v.high - v.low}, {"level", (v.high + v.low) / 2.0}}},
                          {"origin_mm", v.located ? QJsonValue(QJsonArray{v.origin[0], v.origin[1], v.origin[2]})
                                                  : QJsonValue(QJsonValue::Null)},
                          {"details", details},
                          {"series", series}});
        return 0;
    }
    if (!v.description.isEmpty())
        print(stdout, v.description);
    print(stdout, QString("%1 x %2 x %3 voxels of %4 x %5 x %6 mm").arg(v.nx).arg(v.ny).arg(v.nz).arg(v.sx).arg(v.sy).arg(v.sz));
    if (v.nt > 1)
        print(stdout, QString("%1 volumes").arg(v.nt));
    print(stdout, QString("Values %1 to %2").arg(v.min).arg(v.max));
    print(stdout, v.oriented ? "Turned to the patient: x to the left, y to the back, z to the head"
                             : "No orientation in the file: the axes are the file's own");
    if (v.located)
        print(stdout, QString("Voxel 0,0,0 at %1, %2, %3 mm").arg(v.origin[0]).arg(v.origin[1]).arg(v.origin[2]));
    for (const SeriesInfo &s : result.series) {
        print(stdout, QString("%1 series %2  %3  %4 images  %5 x %6  %7")
                          .arg(s.id == result.seriesId ? "*" : " ")
                          .arg(s.number)
                          .arg(s.description.isEmpty() ? "-" : s.description)
                          .arg(s.images)
                          .arg(s.columns)
                          .arg(s.rows)
                          .arg(s.id));
    }
    for (const Detail &detail : v.details)
        print(stdout, detail.key + ": " + detail.value);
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
    if (parser.isSet("json")) {
        print(QJsonObject{{"plane", planes[plane]}, {"slice", slice}, {"volume", volume},
                          {"center", QJsonArray{column, row}}, {"radius", QJsonArray{across, down}},
                          {"count", double(s.count)}, {"mean", s.mean}, {"sd", s.sd}, {"min", s.min}, {"max", s.max},
                          {"area_mm2", s.areaMm2}});
    } else if (s.count == 0) {
        print(stdout, QString("No voxels inside, on %1 slice %2; the ellipse covers %3 mm2").arg(planes[plane]).arg(slice).arg(s.areaMm2));
    } else {
        print(stdout, QString("%1 voxels on %2 slice %3, %4 mm2").arg(s.count).arg(planes[plane]).arg(slice).arg(s.areaMm2));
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

    const QImage image = scan::squarePixels(v, plane, scan::renderSlice(v, plane, slice - 1, volume - 1, level, width));
    if (!scan::savePng(image, output))
        return fail("Couldn't write " + output);
    if (parser.isSet("json")) {
        print(QJsonObject{{"output", QFileInfo(output).absoluteFilePath()}, {"plane", planes[plane]}, {"slice", slice},
                          {"slices", count}, {"volume", volume}, {"width", image.width()}, {"height", image.height()},
                          {"window", QJsonObject{{"width", width}, {"level", level}}}});
    } else {
        print(stdout, QString("Wrote %1: %2 slice %3 of %4, %5 x %6").arg(output, planes[plane]).arg(slice).arg(count).arg(image.width()).arg(image.height()));
    }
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
           "  [open] [scan]                 Open the viewer, on a scan if one is given\n\n"
           "Commands that need no display (omari <command> --help for options):\n"
           "  info <scan>                   Describe a scan and the series beside it\n"
           "  export <scan> <output.png>    Save one slice as a PNG\n"
           "  stats <scan>                  Measure the voxels in an ellipse on a slice\n"
           "  skill [install]               Print the skill for coding agents, or install it\n\n"
           "A scan is a NIfTI file (.nii, .nii.gz), a DICOM file with the rest of its\n"
           "series, or a folder holding DICOM series.";
}

bool isCliCommand(const QString &word) {
    return QStringList{"info", "export", "stats", "skill", "help"}.contains(word);
}

int runCli(const QStringList &arguments) {
    const QString command = arguments.value(1);
    if (command == "info")
        return info(arguments);
    if (command == "export")
        return exportSlice(arguments);
    if (command == "stats")
        return stats(arguments);
    if (command == "skill")
        return skill(arguments);
    print(stdout, "Usage: omari [command] [options]\n\n" + cliSummary());
    return 0;
}
