// Saves a picture of every view of the real window, for looking a change
// over before it ships. Not installed and not a test:
//   cmake --build build --target omari_look
//   build/omari_look <scan> <second scan> <themes folder> <output folder>
// The scans are two of one head, as tools/film.cpp takes them. It runs
// offscreen and quits by itself.

#include <QDir>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QtQml>
#include <QtTest>

#include "backend.h"
#include "filepicker.h"
#include "measurements.h"
#include "sliceitem.h"
#include "theme.h"
#include "translator.h"

namespace {

class ScriptedPicker : public FilePicker {
public:
    QUrl first, second, picture;
    void openScan() override { emit openSelected(first); }
    void openSecondScan() override { emit secondSelected(second); }
    void saveImage(const QUrl &) override { emit saveSelected(picture); }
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

} // namespace

int main(int argc, char *argv[]) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    qputenv("QT_QUICK_BACKEND", "software");
    QGuiApplication app(argc, argv);
    if (argc != 5) {
        fputs("Usage: omari_look <scan> <second scan> <themes folder> <output folder>\n", stderr);
        return 1;
    }
    const QDir themes(argv[3]);
    const QDir out(argv[4]);
    out.mkpath(".");

    // A desktop of its own, whose theme, language and text size can change.
    QTemporaryDir home;
    QQuickStyle::setStyle("Material");
    auto put = [](const QString &path, const QByteArray &bytes) {
        QSaveFile file(path);
        return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
    };
    put(home.path() + "/language", "en\n");
    QDir(home.path()).mkdir("theme");
    Translator translator(home.path() + "/language");
    app.installTranslator(&translator);
    Theme theme(home.path(), nullptr, {}, {}, home.path() + "/shell.toml");
    ScriptedPicker picker;
    picker.first = QUrl::fromLocalFile(QFileInfo(argv[1]).absoluteFilePath());
    picker.second = QUrl::fromLocalFile(QFileInfo(argv[2]).absoluteFilePath());
    picker.picture = QUrl::fromLocalFile(home.path() + "/picture.png");
    Backend backend(&picker);
    qmlRegisterType<SliceItem>("Omari", 1, 0, "SliceView");
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty("translator", &translator);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("backend", &backend);
    QObject::connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
    engine.load(QUrl("qrc:/Main.qml"));
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
    if (!window)
        return 1;
    window->resize(960, 720);
    if (!QTest::qWaitForWindowExposed(window))
        return 1;
    window->requestActivate();
    QTest::qWait(300);

    int count = 0;
    auto shot = [&](const char *name) {
        QTest::qWait(250);
        const QString path = out.filePath(QString("%1-%2.png").arg(++count, 2, 10, QChar('0')).arg(name));
        if (!window->grabWindow().save(path))
            qWarning("Couldn't save %s", qPrintable(path));
    };
    auto wait = [&](auto condition) { return QTest::qWaitFor(condition, 120000); };
    auto pane = [&](const char *name) { return item(window->contentItem(), name); };
    auto in = [&](QQuickItem *view, double column, double row) {
        QPointF point;
        QMetaObject::invokeMethod(view, "fromImage", Q_RETURN_ARG(QPointF, point), Q_ARG(double, column), Q_ARG(double, row));
        return view->mapToScene(point).toPoint();
    };
    // A popup takes a moment to go, and opens no other until it has.
    auto key = [&](Qt::Key k, Qt::KeyboardModifiers m = {}) {
        QTest::keyClick(window, k, m);
        QTest::qWait(k == Qt::Key_Escape ? 400 : 60);
    };
    auto drag = [&](QQuickItem *view, QPointF from, QPointF to) {
        const QPoint a = in(view, from.x(), from.y()), b = in(view, to.x(), to.y());
        QTest::mouseMove(window, a);
        QTest::mousePress(window, Qt::LeftButton, {}, a);
        for (int i = 1; i <= 8; ++i)
            QTest::mouseMove(window, a + (b - a) * i / 8);
        QTest::mouseRelease(window, Qt::LeftButton, {}, b);
        QTest::qWait(60);
    };
    auto away = [&] { QTest::mouseMove(window, QPoint(window->width() / 2, window->height() - 4)); QTest::qWait(60); };
    auto themed = [&](const char *folder) {
        QFile colors(themes.filePath(QString(folder) + "/colors.toml"));
        if (colors.open(QIODevice::ReadOnly))
            put(home.path() + "/theme/colors.toml", colors.readAll());
        QTest::qWait(400);
    };
    auto language = [&](const char *code) {
        put(home.path() + "/language", QByteArray(code) + "\n");
        QTest::qWait(500);
    };
    // Lets a hint run out, so that a picture shows what stays.
    auto settle = [&] { QTest::qWait(6300); };

    shot("empty");
    key(Qt::Key_O);
    if (!wait([&] { return backend.loaded(); }))
        return 1;
    backend.setProperty("slice", backend.property("sliceCount").toInt() * 55 / 100);
    auto *view = pane("view");
    const QSize slice = backend.property("image").value<QImage>().size();
    const QPointF middle(slice.width() / 2.0, slice.height() / 2.0);
    shot("single");
    QTest::mouseMove(window, in(view, middle.x() + 12, middle.y() - 8));
    shot("single-pointer");
    key(Qt::Key_Plus);
    key(Qt::Key_Plus);
    shot("single-zoomed");
    key(Qt::Key_0);
    key(Qt::Key_M);
    shot("ruler-chosen");
    drag(view, middle + QPointF(-40, 10), middle + QPointF(30, 14));
    key(Qt::Key_G);
    drag(view, middle + QPointF(-30, -50), middle + QPointF(10, -20));
    key(Qt::Key_A);
    drag(view, middle + QPointF(40, 40), middle + QPointF(20, 60));
    shot("angle-half-drawn");
    QTest::mouseClick(window, Qt::LeftButton, {}, in(view, middle.x() + 50, middle.y() + 70));
    away();
    settle();
    shot("measured");
    key(Qt::Key_Escape);
    key(Qt::Key_Up);
    shot("measured-elsewhere");
    key(Qt::Key_Down);

    key(Qt::Key_V);
    shot("three-axial-hint");
    settle();
    shot("three-axial");
    key(Qt::Key_2);
    shot("three-coronal");
    key(Qt::Key_3);
    shot("three-sagittal");
    key(Qt::Key_1);
    QTest::mouseMove(window, pane("pane2.view")->mapToScene(QPointF(80, 120)).toPoint());
    shot("three-pointer-in-small");
    away();
    window->resize(760, 1000);
    shot("three-tall");
    window->resize(720, 600);
    shot("three-smallest");
    key(Qt::Key_V);
    shot("single-smallest");
    window->resize(1600, 900);
    shot("single-wide");
    key(Qt::Key_V);
    shot("three-wide");
    key(Qt::Key_V);
    window->resize(960, 720);

    key(Qt::Key_O, Qt::ShiftModifier);
    if (!wait([&] { return backend.property("secondLoaded").toBool(); }))
        return 1;
    shot("compare-side-by-side-hint");
    settle();
    shot("compare-side-by-side");
    QTest::mouseMove(window, in(view, middle.x(), middle.y()));
    shot("compare-side-by-side-pointer");
    away();
    window->resize(720, 600);
    shot("compare-side-by-side-smallest");
    window->resize(960, 720);
    key(Qt::Key_D);
    shot("compare-overlay");
    key(Qt::Key_F);
    wait([&] { return !backend.property("fitting").toBool(); });
    shot("compare-fitted");
    key(Qt::Key_V);
    shot("compare-three");
    key(Qt::Key_V);
    key(Qt::Key_D);
    shot("compare-second-alone");
    key(Qt::Key_D);
    key(Qt::Key_D);

    QMetaObject::invokeMethod(window->findChild<QObject *>("help"), "open");
    QTest::qWait(60);
    shot("shortcuts");
    for (const char c : {'f', 'i', 't'})
        QTest::keyClick(window, c);
    shot("shortcuts-search");
    key(Qt::Key_Escape);
    window->resize(720, 600);
    QMetaObject::invokeMethod(window->findChild<QObject *>("help"), "open");
    QTest::qWait(60);
    shot("shortcuts-smallest");
    key(Qt::Key_Escape);
    window->resize(960, 720);
    key(Qt::Key_I);
    shot("details");
    key(Qt::Key_Escape);

    themed("catppuccin-latte");
    shot("light-compare");
    key(Qt::Key_D, Qt::ShiftModifier);
    shot("light-single");
    key(Qt::Key_V);
    shot("light-three");
    QMetaObject::invokeMethod(window->findChild<QObject *>("help"), "open");
    QTest::qWait(60);
    shot("light-shortcuts");
    key(Qt::Key_Escape);
    themed("tokyo-night");
    shot("tokyo-three");
    QFile::remove(home.path() + "/theme/colors.toml");
    QTest::qWait(400);

    language("de");
    key(Qt::Key_G);
    shot("german-three");
    key(Qt::Key_Escape);
    QMetaObject::invokeMethod(window->findChild<QObject *>("help"), "open");
    QTest::qWait(60);
    shot("german-shortcuts");
    key(Qt::Key_Escape);
    language("ar");
    shot("arabic-three");
    key(Qt::Key_V);
    key(Qt::Key_O, Qt::ShiftModifier);
    wait([&] { return backend.property("secondLoaded").toBool(); });
    key(Qt::Key_D);
    shot("arabic-overlay");
    QMetaObject::invokeMethod(window->findChild<QObject *>("help"), "open");
    QTest::qWait(60);
    shot("arabic-shortcuts");
    key(Qt::Key_Escape);
    language("ja");
    shot("japanese-overlay");
    language("en");

    put(home.path() + "/shell.toml", "[font]\nbase-size = 16\n");
    QTest::qWait(500);
    shot("large-text-overlay");
    key(Qt::Key_D, Qt::ShiftModifier);
    key(Qt::Key_V);
    shot("large-text-three");
    QMetaObject::invokeMethod(window->findChild<QObject *>("help"), "open");
    QTest::qWait(60);
    shot("large-text-shortcuts");
    key(Qt::Key_Escape);

    // A volume grown from a click in the tumor, and the scan in 3D with it.
    QFile::remove(home.path() + "/shell.toml");
    QTest::qWait(500);
    key(Qt::Key_V);
    backend.measurements()->clear();
    backend.setProperty("slice", 196);
    key(Qt::Key_G, Qt::ShiftModifier);
    shot("volume-chosen");
    QTest::mouseClick(window, Qt::LeftButton, {}, in(view, 61, 168));
    wait([&] { return backend.measurements()->count() == 1 && !backend.measurements()->property("growing").toBool(); });
    away();
    shot("volume");
    key(Qt::Key_Escape);
    key(Qt::Key_V);
    settle();
    shot("volume-three");
    auto *solid = pane("solid.view");
    auto rested = [&] { QTest::qWait(200); wait([&] { return solid && solid->property("settled").toBool(); }); QTest::qWait(100); };
    key(Qt::Key_4);
    rested();
    shot("solid-hint");
    settle();
    shot("solid-cut-volume");
    key(Qt::Key_X, Qt::ShiftModifier);
    rested();
    shot("solid-see-through-cut-volume");
    key(Qt::Key_X);
    rested();
    shot("solid-see-through-volume");
    key(Qt::Key_X, Qt::ShiftModifier);
    rested();
    shot("solid-whole");
    key(Qt::Key_X);
    backend.measurements()->clear();
    rested();
    shot("solid-cut");
    key(Qt::Key_2);
    for (int i = 0; i < 4; ++i)
        key(Qt::Key_PageUp);
    rested();
    shot("solid-cut-moved");
    key(Qt::Key_1);
    QMetaObject::invokeMethod(window->findChild<QObject *>("help"), "open");
    QTest::qWait(60);
    shot("solid-shortcuts");
    key(Qt::Key_Escape);
    window->resize(720, 600);
    rested();
    shot("solid-smallest");
    window->resize(760, 1000);
    rested();
    shot("solid-tall");
    window->resize(1600, 900);
    rested();
    shot("solid-wide");
    window->resize(960, 720);
    themed("catppuccin-latte");
    rested();
    shot("light-solid");
    key(Qt::Key_X, Qt::ShiftModifier);
    rested();
    shot("light-solid-see-through");
    key(Qt::Key_X, Qt::ShiftModifier);
    QFile::remove(home.path() + "/theme/colors.toml");
    QTest::qWait(400);
    language("ar");
    rested();
    shot("arabic-solid");
    language("en");
    key(Qt::Key_4);
    return 0;
}
