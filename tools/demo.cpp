// Drives the real window through every feature and saves what it shows, for
// docs/demo.md, docs/screenshot.png and the animation beside them. Not
// installed and not a test:
//   cmake --build build --target omari_demo
//   build/omari_demo <study folder> <time series> <tumor scan> <output folder>
// The study folder holds DICOM series, the largest a T1 head scan; the time
// series is a functional run of the same head, which is also compared with
// the T1; the tumor scan is a T1 NIfTI with a tumor where its step below
// says, in voxels, and is the scan shown in 3D.
// The demo used the datalad example DICOMs (the T1 with two pydicom test
// files beside it, and the functional run) and sub-PAT03_T1w.nii.gz of
// OpenNeuro ds001226. It runs offscreen and quits by itself.
//
// The frames in <output folder>/frames make the animation:
//   ffmpeg -framerate 12 -i frames/%04d.png -vf "fps=6,scale=480:-1:flags=area,split[a][b];
//     [a]palettegen=max_colors=96[p];[b][p]paletteuse=dither=none:diff_mode=rectangle" demo.gif
// <output folder>/screenshot.png is docs/screenshot.png, annotated.png is the
// slice saved with Shift+E, and measurements.tsv is what Ctrl+C copies, for
// the table in docs/demo.md; measurements-volume.tsv is the same once the
// tumor's volume is measured too.

#include <QDir>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <QtQml>
#include <QtTest>

#include "backend.h"
#include "filepicker.h"
#include "sliceitem.h"
#include "theme.h"
#include "translator.h"

namespace {

// The dialogs never open here: the demo opens and saves by path.
class NoPicker : public FilePicker {
public:
    void openScan() override {}
    void openSecondScan() override {}
    // Saves where `saveTo` says, when it says.
    void saveImage(const QUrl &) override {
        if (!saveTo.isEmpty())
            emit saveSelected(QUrl::fromLocalFile(saveTo));
    }
    QString saveTo;
};

QQuickItem *item(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = item(child, name))
            return found;
    }
    return nullptr;
}

}

int main(int argc, char *argv[]) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    qputenv("QT_QUICK_BACKEND", "software");
    QGuiApplication app(argc, argv);
    if (argc != 5) {
        fputs("Usage: omari_demo <study folder> <time series> <tumor scan> <output folder>\n", stderr);
        return 1;
    }
    const QString study = argv[1], series = argv[2], tumor = argv[3], out = argv[4];
    QDir().mkpath(out + "/frames");

    // The fallback palette and English, whatever the desktop is set to.
    QTemporaryDir home;
    QQuickStyle::setStyle("Material");
    Translator translator(home.path() + "/language");
    app.installTranslator(&translator);
    Theme theme(home.path());
    NoPicker picker;
    Backend backend(&picker);
    qmlRegisterType<SliceItem>("Omari", 1, 0, "SliceView");

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty("translator", &translator);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("backend", &backend);
    engine.load(QUrl("qrc:/Main.qml"));
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
    if (!window)
        return 1;
    window->resize(960, 720);
    if (!QTest::qWaitForWindowExposed(window))
        return 1;
    window->requestActivate();
    QTest::qWait(300);

    int frame = 0;
    // One frame of the animation, held for `hold` frames of it.
    auto film = [&](int hold = 1) {
        QTest::qWait(60);
        const QImage image = window->grabWindow();
        for (int i = 0; i < hold; ++i)
            image.save(QString("%1/frames/%2.png").arg(out).arg(++frame, 4, 10, QChar('0')));
    };
    // A still for the walkthrough, and a pause on it in the animation.
    auto still = [&](const QString &name) {
        QTest::qWait(450);
        window->grabWindow().save(out + "/" + name + ".png");
        film(10);
    };
    auto key = [&](Qt::Key k, Qt::KeyboardModifiers modifiers = {}) { QTest::keyClick(window, k, modifiers); };
    auto wait = [&](auto condition) { return QTest::qWaitFor(condition, 60000); };

    still("01-empty");
    // The list of shortcuts opens from here, while no scan is open.
    auto *help = window->findChild<QObject *>("help");
    QMetaObject::invokeMethod(help, "open");
    QTest::qWait(500);
    still("21-shortcuts");
    key(Qt::Key_Escape);
    if (!wait([&] { return !help->property("visible").toBool(); }))
        return 1;

    backend.openPath(study);
    if (!wait([&] { return backend.loaded(); }))
        return 1;
    auto *view = item(window->contentItem(), "view");
    // Where a pixel of the slice a view shows is in the window.
    auto in = [&](QQuickItem *on, double column, double row) {
        QPointF point;
        QMetaObject::invokeMethod(on, "fromImage", Q_RETURN_ARG(QPointF, point), Q_ARG(double, column), Q_ARG(double, row));
        return on->mapToScene(point).toPoint();
    };
    auto at = [&](double column, double row) { return in(view, column, row); };
    // A drag with the left button, filmed as it goes.
    auto drag = [&](QPoint from, QPoint to, int steps = 8) {
        QTest::mousePress(window, Qt::LeftButton, {}, from);
        for (int i = 1; i <= steps; ++i) {
            QTest::mouseMove(window, from + (to - from) * i / steps);
            film();
        }
        QTest::mouseRelease(window, Qt::LeftButton, {}, to);
    };
    still("02-axial");

    // Walking the slices.
    for (int i = 0; i < 12; ++i) {
        backend.step(8);
        film();
    }
    for (int i = 0; i < 12; ++i) {
        backend.step(-8);
        film();
    }

    key(Qt::Key_2);
    still("03-coronal");
    key(Qt::Key_3);
    still("04-sagittal");
    for (int i = 0; i < 8; ++i) {
        backend.step(6);
        film();
    }
    for (int i = 0; i < 8; ++i) {
        backend.step(-6);
        film();
    }

    // Brightness and contrast.
    for (int i = 0; i < 5; ++i) {
        key(Qt::Key_B);
        key(Qt::Key_C);
        film(2);
    }
    still("05-window");
    key(Qt::Key_R);
    film(4);

    // Zooming in, and moving about.
    for (int i = 0; i < 5; ++i) {
        key(Qt::Key_Plus);
        film(2);
    }
    for (int i = 0; i < 3; ++i) {
        key(Qt::Key_Up, Qt::ShiftModifier);
        key(Qt::Key_Left, Qt::ShiftModifier);
        film(2);
    }
    // The pointer reads the voxel under it.
    QTest::mouseMove(window, QPoint(430, 330));
    QTest::mouseMove(window, QPoint(440, 340));
    still("06-zoom");
    key(Qt::Key_0);
    film(4);

    // Measuring.
    key(Qt::Key_M);
    const QImage slice = backend.image();
    const QPoint from = at(slice.width() * 0.22, slice.height() * 0.42);
    const QPoint to = at(slice.width() * 0.80, slice.height() * 0.42);
    QTest::mousePress(window, Qt::LeftButton, {}, from);
    for (int i = 1; i <= 10; ++i) {
        QTest::mouseMove(window, from + (to - from) * i / 10);
        film();
    }
    QTest::mouseRelease(window, Qt::LeftButton, {}, to);
    still("07-measure");
    // A measurement stays until it is removed, so the pictures after this
    // one show the slice alone, as before.
    key(Qt::Key_Escape);
    key(Qt::Key_Delete);

    // Saving the slice.
    backend.saveSlice(home.path() + "/" + backend.suggestedName());
    still("08-saved");
    QFile::copy(home.path() + "/" + backend.suggestedName(), out + "/exported-slice.png");

    // Another series of the study, once the note about the save has gone.
    QTest::qWait(4200);
    key(Qt::Key_1);
    key(Qt::Key_S);
    QTest::qWait(400);
    still("09-series");
    auto *list = window->findChild<QObject *>("seriesList");
    const int other = backend.seriesIndex() == 0 ? 1 : 0;
    QMetaObject::invokeMethod(list, "close");
    backend.chooseSeries(other);
    wait([&] { return !backend.loading() && backend.seriesIndex() == other; });
    QTest::qWait(500);
    film(6);

    // A time series: stepping through its volumes.
    backend.openPath(series);
    wait([&] { return !backend.loading() && backend.volumeCount() > 1; });
    QTest::qWait(300);
    still("10-volumes");
    for (int i = 0; i < 30 && i < backend.volumeCount() - 1; ++i) {
        key(Qt::Key_BracketRight);
        film();
    }

    // One voxel's value across the volumes: the curve follows the pointer,
    // here to the gray matter at the back of the head, and a click on it
    // goes to the volume it is across from.
    key(Qt::Key_T);
    const QImage run = backend.image();
    QTest::mouseMove(window, at(run.width() * 0.50, run.height() * 0.80));
    film(2);
    QTest::mouseMove(window, at(run.width() * 0.44, run.height() * 0.84));
    still("11-curve");
    if (auto *plot = window->findChild<QQuickItem *>("curvePlot")) {
        const QPoint across = plot->mapToScene(QPointF(plot->width() * 0.7, plot->height() / 2)).toPoint();
        QTest::mouseMove(window, across);
        film(2);
        QTest::mouseClick(window, Qt::LeftButton, {}, across);
        film(6);
    }
    key(Qt::Key_T);

    // A scan with a tumor, in the three planes at once. Where it is in
    // sub-PAT03_T1w, in voxels: its middle at x 61, y 168, z 196, so on the
    // axial slice it fills the box from 42,145 to 80,191; normal white
    // matter lies across the midline from it, at 98,156.
    backend.openPath(tumor);
    if (!wait([&] { return !backend.loading() && backend.loaded() && backend.volumeCount() == 1; }))
        return 1;
    QTest::qWait(300);
    film(4);
    key(Qt::Key_V);
    QTest::qWait(400);
    film(4);
    auto *axial = item(window->contentItem(), "pane0.view");
    auto *coronal = item(window->contentItem(), "pane1.view");
    auto *sagittal = item(window->contentItem(), "pane2.view");
    const int nz = backend.depth();
    // A drag in the axial plane points the other two through the tumor, and
    // one in the coronal plane brings the axial up to its middle.
    drag(in(axial, 80, 128), in(axial, 61, 168), 10);
    drag(in(coronal, 61, nz - 1 - 127), in(coronal, 61, nz - 1 - 196), 10);
    QTest::mouseMove(window, in(axial, 62, 166));
    QTest::mouseMove(window, in(axial, 61, 168));
    still("12-planes");

    // Two regions in the one plane: the tumor, and white matter across the
    // midline from it.
    key(Qt::Key_V);
    key(Qt::Key_1);
    QTest::qWait(400);
    film(4);
    // A little closer, about the two.
    const QPointF middle = view->mapFromScene(at(70, 165));
    QMetaObject::invokeMethod(view, "zoomBy", Q_ARG(double, 1.25), Q_ARG(double, middle.x()), Q_ARG(double, middle.y()));
    film(4);
    key(Qt::Key_G);
    drag(at(42, 145), at(80, 191));
    film(4);
    drag(at(93, 147), at(103, 165));
    QTest::mouseMove(window, at(112, 120));
    still("13-regions");
    key(Qt::Key_Escape);
    // The slice saved to show someone, with the two regions on it.
    picker.saveTo = out + "/annotated.png";
    key(Qt::Key_E, Qt::ShiftModifier);
    picker.saveTo.clear();
    QTest::qWait(4200);

    // A ruler in the coronal plane and an angle in the sagittal, kept with
    // the regions, all three planes through the tumor.
    key(Qt::Key_V);
    QTest::qWait(400);
    film(4);
    // Each plane is fitted to the head already, which shows the tumor whole.
    key(Qt::Key_M);
    drag(in(coronal, 33, 52), in(coronal, 85, 52), 10);
    film(4);
    key(Qt::Key_A);
    drag(in(sagittal, 140, 36), in(sagittal, 166, 86), 8);
    for (int i = 1; i <= 6; ++i) {
        QTest::mouseMove(window, in(sagittal, 166 + (193 - 166) * i / 6.0, 86 - 50 * i / 6.0));
        film();
    }
    QTest::mouseClick(window, Qt::LeftButton, {}, in(sagittal, 193, 36));
    key(Qt::Key_Escape);
    // The tumor's region selected, so that the panel gives its numbers.
    backend.measurements()->select(0);
    QTest::mouseMove(window, in(axial, 62, 166));
    QTest::mouseMove(window, in(axial, 61, 168));
    // Without the crosshair, which would hide the ruler.
    key(Qt::Key_X);
    still("14-together");
    key(Qt::Key_X);
    // What Ctrl+C copies, for the walkthrough.
    QFile table(out + "/measurements.tsv");
    if (table.open(QIODevice::WriteOnly))
        table.write(backend.measurements()->table().toUtf8());

    // The volume of the tumor: one click inside it with the volume tool, on
    // the axial slice under the regions' and a little off the point, so that
    // the other two planes are clear of the ruler and the angle.
    backend.setSlice(196);
    film(4);
    key(Qt::Key_G, Qt::ShiftModifier);
    QTest::mouseMove(window, in(axial, 66, 163));
    film(4);
    QTest::mouseMove(window, in(axial, 63, 166));
    QTest::mouseClick(window, Qt::LeftButton, {}, in(axial, 63, 166));
    if (!wait([&] { return !backend.measurements()->growing() && backend.measurements()->count() == 5; }))
        return 1;
    key(Qt::Key_Escape);
    backend.measurements()->select(4);
    still("15-volume");
    // What Ctrl+C copies now, with the volume's row and its column.
    QFile grown(out + "/measurements-volume.tsv");
    if (grown.open(QIODevice::WriteOnly))
        grown.write(backend.measurements()->table().toUtf8());

    // The scan in 3D, cut open at the point the planes share. This scan has
    // its face taken off, so it is turned to show from behind, on the
    // tumor's side, and the cut is brought down into the tumor.
    key(Qt::Key_4);
    auto *solid = item(window->contentItem(), "solid.view");
    if (!solid)
        return 1;
    auto settle = [&] { return wait([&] { return solid->property("settled").toBool(); }); };
    auto look = [&](double azimuth, double elevation) {
        QMetaObject::invokeMethod(solid, "lookFrom", Q_ARG(double, azimuth), Q_ARG(double, elevation));
    };
    settle();
    film(6);
    for (int i = 1; i <= 16; ++i) {
        look(35 + (235 - 35) * i / 16.0, 15 + (32 - 15) * i / 16.0);
        film();
    }
    for (int i = 0; i < 4; ++i) {
        backend.step(-4);
        film();
    }
    backend.setSlice(179);
    QTest::mouseMove(window, QPoint(300, 600));
    settle();
    still("16-solid");
    // The README's picture, larger.
    window->resize(1280, 860);
    QTest::qWait(600);
    settle();
    QTest::qWait(300);
    window->grabWindow().save(out + "/screenshot.png");
    window->resize(960, 720);
    QTest::qWait(600);
    settle();
    // Whole and see-through, with the measured volume inside it.
    key(Qt::Key_X);
    film(3);
    key(Qt::Key_X, Qt::ShiftModifier);
    settle();
    still("17-see-through");
    key(Qt::Key_X, Qt::ShiftModifier);
    key(Qt::Key_X);
    // Back to the three planes, through the tumor as before.
    key(Qt::Key_4);
    backend.setSlice(196);
    QTest::qWait(400);

    // What the file says about the scan.
    key(Qt::Key_I);
    QTest::qWait(500);
    still("18-details");
    QMetaObject::invokeMethod(window->findChild<QObject *>("details"), "close");
    QTest::qWait(300);

    // Two scans of one head compared: the T1 of the study, and the
    // functional run on its own, coarser grid.
    key(Qt::Key_V);
    backend.openPath(study);
    if (!wait([&] { return !backend.loading() && backend.loaded(); }))
        return 1;
    // Through the ventricles, which both scans cover.
    backend.setSlice(269);
    backend.openSecondPath(series);
    if (!wait([&] { return !backend.secondLoading() && backend.secondLoaded(); }))
        return 1;
    QTest::qWait(500);
    film(4);
    const QImage pair = backend.image();
    QTest::mouseMove(window, at(pair.width() * 0.46, pair.height() * 0.40));
    QTest::mouseMove(window, at(pair.width() * 0.47, pair.height() * 0.42));
    still("19-side-by-side");

    // Overlaid, in the three planes.
    key(Qt::Key_V);
    QTest::qWait(500);
    film(4);
    // The crosshair through the same place as the slice beside, and the
    // second scan a little fainter and darker, so that its brightest shows.
    drag(in(coronal, pair.width() / 2.0, 383 - 191), in(coronal, pair.width() * 0.47, 383 - 269), 8);
    key(Qt::Key_Comma);
    film(3);
    for (int i = 0; i < 4; ++i) {
        key(Qt::Key_B, Qt::AltModifier | Qt::ShiftModifier);
        film(2);
    }
    QTest::mouseMove(window, in(axial, pair.width() * 0.46, pair.height() * 0.40));
    QTest::mouseMove(window, in(axial, pair.width() * 0.47, pair.height() * 0.42));
    still("20-overlay");

    return 0;
}
