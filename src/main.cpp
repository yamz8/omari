// omari — a viewer for MRI scans: NIfTI volumes and DICOM series.

#include <QFileInfo>
#include <QGuiApplication>
#include <QIcon>
#include <QKeySequence>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTimer>
#include <QUrl>
#include <QtQml>

#include <cstdio>

#define OMARI_VERSION "0.5.1"

#include "backend.h"
#include "cli.h"
#include "portalfilepicker.h"
#include "sliceitem.h"
#include "theme.h"
#include "translator.h"

int main(int argc, char *argv[]) {
    // QGuiApplication aborts without a display, so what needs no window is
    // answered before it, by an application that needs none.
    const QString first = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QString();
    // An annotated picture has text on it, which needs fonts though still no
    // display.
    bool annotated = false;
    for (int i = 2; i < argc; ++i)
        annotated = annotated || qstrcmp(argv[i], "--annotate") == 0;
    if (first == "export" && annotated) {
        qputenv("QT_QPA_PLATFORM", "offscreen");
        QGuiApplication app(argc, argv);
        return runCli(app.arguments());
    }
    if (isCliCommand(first) || first == "--help" || first == "-h" || first == "--version" || first == "-v") {
        QCoreApplication app(argc, argv);
        if (first == "--version" || first == "-v") {
            puts("omari " OMARI_VERSION);
            return 0;
        }
        return runCli(app.arguments());
    }

    // A word that is no command and no file, with more after it, is a
    // command mistyped: said so here, where a window would only say that it
    // can't read a file of that name, and keep the shell waiting.
    if (argc > 2 && !first.isEmpty() && first != "open" && !first.startsWith('-') && !QFileInfo::exists(first)
        && !first.contains('/') && !first.contains('.')) {
        fprintf(stderr, "omari: No command %s, and no file of that name. See omari --help.\n", qPrintable(first));
        return 1;
    }
    if (first == "open" && argc > 2 && (qstrcmp(argv[2], "--help") == 0 || qstrcmp(argv[2], "-h") == 0)) {
        puts("Usage: omari open <scan> [second scan]\n\nOpens the scan in the window, as omari <scan> does, with a second one beside it to compare.");
        return 0;
    }

    QGuiApplication app(argc, argv);
    app.setApplicationName("omari");
    app.setApplicationVersion(OMARI_VERSION);

    // Matches the window to omari.desktop, so the compositor (Wayland app_id)
    // and the launcher pick up the installed icon. The compiled-in copy covers
    // a run from build/, and needs qt6-svg's icon engine.
    app.setDesktopFileName("omari");
    app.setWindowIcon(QIcon::fromTheme("omari", QIcon(":/omari.svg")));

    QQuickStyle::setStyle("Material");

    // Installed before anything is translated, and every qsTr() binding is
    // re-evaluated when the Omarchy language changes.
    Translator translator;
    app.installTranslator(&translator);

    Theme theme;
    PortalFilePicker picker;
    Backend backend(&picker);
    qmlRegisterType<SliceItem>("Omari", 1, 0, "SliceView");
    // A relative path is the shell's, so it is resolved before anything else.
    // `omari open scan` and `omari scan` both open it; a second scan after it
    // opens beside it, to compare, once the first is read.
    QStringList arguments = app.arguments().mid(1);
    if (arguments.value(0) == "open")
        arguments.removeFirst();
    if (!arguments.isEmpty())
        backend.openPath(QFileInfo(arguments.constFirst()).absoluteFilePath());
    if (arguments.size() > 1)
        backend.openSecondPath(QFileInfo(arguments.at(1)).absoluteFilePath());

    QQmlApplicationEngine engine;
    QObject::connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
    engine.rootContext()->setContextProperty("translator", &translator);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("backend", &backend);
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return 1;

    // Without a graphics context (no GPU driver, or none reachable, as when
    // `omarchy agent look app` tries the GPU renderer first offscreen), Qt
    // Quick aborts and dumps core unless someone handles the error. Say why
    // and quit with an error instead: nothing can be drawn, and a core dump
    // would be reported as a crash.
    if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst())) {
        QObject::connect(window, &QQuickWindow::sceneGraphError, &app,
                         [](QQuickWindow::SceneGraphError, const QString &message) {
                             fprintf(stderr, "omari: can't draw the window: %s\n", qPrintable(message));
                             QCoreApplication::exit(1);
                         },
                         Qt::QueuedConnection);
    }

    // `omarchy agent look app` runs the app offscreen with these set, to see
    // the window without a display: size it to OMARCHY_LOOK_SIZE when given,
    // press the keys in OMARCHY_LOOK_KEYS through the window's Shortcuts,
    // save it once it has settled, and quit.
    if (const QString shot = qEnvironmentVariable("OMARCHY_LOOK_SCREENSHOT"); !shot.isEmpty()) {
        const QStringList size = qEnvironmentVariable("OMARCHY_LOOK_SIZE").split('x');
        if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()); window && size.size() == 2)
            window->resize(size[0].toInt(), size[1].toInt());
        const QStringList keys = qEnvironmentVariable("OMARCHY_LOOK_KEYS").split(' ', Qt::SkipEmptyParts);
        for (int i = 0; i < keys.size(); ++i) {
            QTimer::singleShot(800 + i * 300, &app, [&engine, key = QKeySequence(keys[i])] {
                for (QObject *shortcut : engine.rootObjects().constFirst()->findChildren<QObject *>()) {
                    if (qstrcmp(shortcut->metaObject()->className(), "QQuickShortcut") == 0
                        && shortcut->property("enabled").toBool()
                        && QKeySequence(shortcut->property("sequence").toString()) == key) {
                        QMetaObject::invokeMethod(shortcut, "activated");
                        break;
                    }
                }
            });
        }
        const int delay = qEnvironmentVariableIsSet("OMARCHY_LOOK_DELAY_MS") ? qEnvironmentVariableIntValue("OMARCHY_LOOK_DELAY_MS") : 1500;
        QTimer::singleShot(800 + keys.size() * 300 + delay, &app, [&engine, shot] {
            if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()))
                window->grabWindow().save(shot);
            // exit rather than quit, which asks the window to close, and a
            // window with unsaved measurements would ask the user instead.
            QCoreApplication::exit(0);
        });
    }

    return app.exec();
}
