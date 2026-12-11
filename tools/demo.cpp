// Drives the real window through every feature and saves what it shows, for
// docs/demo.md and the animation beside it. Not installed and not a test:
//   build/omari_demo <study folder> <time series> <output folder>
// The study folder holds DICOM series; the time series is a scan with
// several volumes.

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
    void saveImage(const QUrl &) override {}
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
    if (argc != 4) {
        fputs("Usage: omari_demo <study folder> <time series> <output folder>\n", stderr);
        return 1;
    }
    const QString study = argv[1], series = argv[2], out = argv[3];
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

    backend.openPath(study);
    if (!wait([&] { return backend.loaded(); }))
        return 1;
    auto *view = item(window->contentItem(), "view");
    auto at = [&](double column, double row) {
        QPointF point;
        QMetaObject::invokeMethod(view, "fromImage", Q_RETURN_ARG(QPointF, point), Q_ARG(double, column), Q_ARG(double, row));
        return view->mapToScene(point).toPoint();
    };
    still("02-axial");

    // Walking the slices.
    for (int i = 0; i < 24; ++i) {
        backend.step(4);
        film();
    }
    for (int i = 0; i < 24; ++i) {
        backend.step(-4);
        film();
    }

    key(Qt::Key_2);
    still("03-coronal");
    key(Qt::Key_3);
    still("04-sagittal");
    for (int i = 0; i < 16; ++i) {
        backend.step(3);
        film();
    }
    for (int i = 0; i < 16; ++i) {
        backend.step(-3);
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

    key(Qt::Key_Question);
    QTest::qWait(500);
    still("11-shortcuts");
    return 0;
}
