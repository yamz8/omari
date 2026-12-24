// Films the real window as it is driven with keys and the mouse, with a
// caption and the keys pressed beneath it, as a 1080p video. Not installed
// and not a test:
//   cmake --build build --target omari_film
//   build/omari_film <T1 with a tumor> <second scan> <themes folder> <video.mp4>
// The film used sub-PAT03's T1 and the first volume of its acq-PA diffusion
// scan from OpenNeuro ds001226 (CC0), the notes cleared from their headers,
// and the themes folder of Omarchy. It runs offscreen, encodes with ffmpeg,
// and quits by itself.

#include <QCommandLineParser>
#include <QDir>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QIcon>
#include <QPainter>
#include <QPainterPath>
#include <QProcess>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QtQml>
#include <QtTest>
#include <random>

#include "backend.h"
#include "filepicker.h"
#include "measurements.h"
#include "sliceitem.h"
#include "theme.h"
#include "translator.h"

namespace {

constexpr int kRate = 30;
constexpr QSize kFrame(1920, 1080);
// The window in the frame: 1152 x 720, drawn at 1.25 its size.
constexpr double kScale = 1.25;
constexpr QSize kWindow(1152, 720);
constexpr QRect kPlace(240, 44, 1440, 900);

// Picks what the film says, at once.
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

double ease(double t) {
    t = std::clamp(t, 0.0, 1.0);
    return t * t * (3 - 2 * t);
}

QColor mixed(const QColor &a, const QColor &b, double t) {
    return QColor::fromRgbF(a.redF() + (b.redF() - a.redF()) * t, a.greenF() + (b.greenF() - a.greenF()) * t,
                            a.blueF() + (b.blueF() - a.blueF()) * t);
}

QColor faded(QColor color, double opacity) {
    color.setAlphaF(color.alphaF() * std::clamp(opacity, 0.0, 1.0));
    return color;
}

// A value that goes to where it is told over a number of frames.
struct Glide {
    double from = 0, to = 0;
    int frames = 1, at = 1;
    double value() const { return from + (to - from) * ease(double(at) / frames); }
    void set(double target, int over) {
        from = value();
        to = target;
        frames = std::max(1, over);
        at = 0;
    }
    void tick() { at = std::min(at + 1, frames); }
};

struct Card {
    QString title, line, note;
    bool icon = false;
};

class Film {
public:
    Film(QQuickWindow *window, Theme *theme, const QString &path) : m_window(window), m_theme(theme) {
        m_encoder.setProcessChannelMode(QProcess::ForwardedChannels);
        m_encoder.start("ffmpeg", {"-v", "error", "-y", "-f", "rawvideo", "-pix_fmt", "bgra", "-s",
                                   QString("%1x%2").arg(kFrame.width()).arg(kFrame.height()), "-r", QString::number(kRate),
                                   "-i", "-", "-c:v", "libx264", "-preset", "medium", "-crf", "17", "-pix_fmt", "yuv420p",
                                   "-color_primaries", "bt709", "-color_trc", "bt709", "-colorspace", "bt709", "-vf",
                                   "scale=out_color_matrix=bt709", "-movflags", "+faststart", path});
        m_clock.start();
    }

    bool finish() {
        m_encoder.closeWriteChannel();
        return m_encoder.waitForFinished(120000) && m_encoder.exitCode() == 0;
    }

    void hold(double seconds) {
        for (int i = 0; i < std::lround(seconds * kRate); ++i)
            frame();
    }

    void caption(const QString &title, const QString &line) {
        if (m_caption.value() > 0.01) {
            m_caption.set(0, 5);
            m_capsLeave = true;
            hold(5.0 / kRate);
            m_capsLeave = false;
        }
        // The keys of one scene mean nothing beside the next one's caption.
        m_caps.clear();
        m_title = title;
        m_line = line;
        m_caption.set(1, 8);
    }
    // The second line alone, at once.
    void line(const QString &text) { m_line = text; }

    // Shows a key going down, and presses it.
    void key(const QStringList &caps, Qt::Key k, Qt::KeyboardModifiers modifiers = {}, double after = 0) {
        m_caps = caps;
        m_capAge = 0;
        hold(3.0 / kRate);
        QTest::keyClick(m_window, k, modifiers);
        hold(after);
    }
    void showWindow(bool shown, int over = 18) { m_shown.set(shown ? 1 : 0, over); }
    void card(const Card &card, int over = 14) {
        m_card = card;
        m_cardIn.set(1, over);
        // At once, for a first frame that says what this is.
        if (over == 0)
            m_cardIn.at = m_cardIn.frames;
    }
    void dropCard() { m_cardIn.set(0, 10); }
    void picture(const QImage &image) {
        m_picture = image;
        m_pictureCloser = {};
        m_pictureIn.set(1, 14);
    }
    // Closer to a point of the picture, given as parts of its size.
    void closer(QPointF at, int over) {
        m_closerAt = at;
        m_pictureCloser.set(1, over);
    }
    void dropPicture() { m_pictureIn.set(0, 10); }

    // The pointer, in the window's own coordinates.
    void appear(QPointF at) {
        m_pointer = at;
        QTest::mouseMove(m_window, at.toPoint());
        m_pointerIn.set(1, 6);
    }
    void vanish() { m_pointerIn.set(0, 6); }
    void cross(bool cross) { m_cross = cross; }
    void moveTo(QPointF to, double seconds) {
        const QPointF from = m_pointer;
        const int frames = std::max<int>(1, std::lround(seconds * kRate));
        // A hand's path bows a little.
        const QPointF d = to - from;
        const QPointF bow(-d.y() * 0.08, d.x() * 0.08);
        for (int i = 1; i <= frames; ++i) {
            const double t = ease(double(i) / frames);
            m_pointer = from + d * t + bow * std::sin(M_PI * t);
            QTest::mouseMove(m_window, m_pointer.toPoint());
            frame();
        }
    }
    void press() { QTest::mousePress(m_window, Qt::LeftButton, {}, m_pointer.toPoint()); }
    void release() { QTest::mouseRelease(m_window, Qt::LeftButton, {}, m_pointer.toPoint()); }
    void drag(QPointF to, double seconds) {
        press();
        moveTo(to, seconds);
        release();
    }
    // Turns the wheel this many slices, slowly, faster, and slowly again.
    void wheel(int slices, double seconds) {
        const int frames = std::lround(seconds * kRate);
        int done = 0;
        for (int i = 1; i <= frames; ++i) {
            const int due = std::lround(slices * ease(double(i) / frames));
            for (; done != due; done += slices > 0 ? 1 : -1)
                QTest::wheelEvent(m_window, m_pointer, QPoint(0, slices > 0 ? 120 : -120));
            frame();
        }
    }

    void frame() {
        // As much time passes in the window as in the film, so that what the
        // app itself times keeps its pace.
        const qint64 due = qint64(m_count) * 1000 / kRate;
        QTest::qWait(std::max<qint64>(1, due - m_clock.elapsed() + m_late));
        m_late = std::max<qint64>(m_late, m_clock.elapsed() - due);
        QImage out(kFrame, QImage::Format_RGB32);
        QPainter p(&out);
        p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);
        backdrop(p);
        window(p);
        captionStrip(p);
        cards(p);
        p.end();
        m_encoder.write(reinterpret_cast<const char *>(out.constBits()), out.sizeInBytes());
        while (m_encoder.bytesToWrite() > 60'000'000 && m_encoder.waitForBytesWritten(20000)) {
        }
        for (Glide *glide : {&m_caption, &m_shown, &m_cardIn, &m_pictureIn, &m_pictureCloser, &m_pointerIn})
            glide->tick();
        ++m_capAge;
        ++m_count;
    }
    double seconds() const { return double(m_count) / kRate; }
    qint64 late() const { return m_late; }

private:
    QFont font(int size, bool bold) const {
        QFont font("JetBrainsMono Nerd Font");
        font.setStyleHint(QFont::Monospace);
        font.setPixelSize(size);
        font.setBold(bold);
        return font;
    }

    // The ground, plain and with the window's shadow on it, each with a little
    // noise: a dark gradient falls apart into bands once it is encoded.
    void backdrop(QPainter &p) {
        const QColor base = m_theme->background();
        if (base != m_groundOf) {
            m_groundOf = base;
            const bool light = m_theme->light();
            const QColor top = mixed(base, Qt::white, light ? 0.35 : 0.07), bottom = mixed(base, Qt::black, light ? 0.07 : 0.3);
            m_ground = m_shadowed = QImage(kFrame, QImage::Format_RGB32);
            std::minstd_rand random(7);
            const QRect place = kPlace.translated(0, 12);
            for (int y = 0; y < kFrame.height(); ++y) {
                const QColor row = mixed(top, bottom, double(y) / kFrame.height());
                auto *plain = reinterpret_cast<QRgb *>(m_ground.scanLine(y)), *dark = reinterpret_cast<QRgb *>(m_shadowed.scanLine(y));
                for (int x = 0; x < kFrame.width(); ++x) {
                    const double noise = random() / double(random.max()) * 2 - 0.5;
                    const double dx = std::max({place.left() - x, x - place.right(), 0});
                    const double dy = std::max({place.top() - y, y - place.bottom(), 0});
                    const double shade = 1 - (light ? 0.13 : 0.5) * std::exp(-(dx * dx + dy * dy) / (2.0 * 22 * 22));
                    auto pixel = [&](double by) {
                        auto part = [&](double value) { return std::clamp(int(value * 255 * by + noise), 0, 255); };
                        return qRgb(part(row.redF()), part(row.greenF()), part(row.blueF()));
                    };
                    plain[x] = pixel(1);
                    dark[x] = pixel(shade);
                }
            }
        }
        p.drawImage(0, 0, m_ground);
        p.setOpacity(m_shown.value());
        p.drawImage(0, 0, m_shadowed);
        p.setOpacity(1);
    }

    void window(QPainter &p) {
        const double in = m_shown.value();
        if (in <= 0.001)
            return;
        p.save();
        p.setOpacity(in);
        p.translate(0, 36 * (1 - in));
        // The border Hyprland draws around the window in front: only the
        // border, or its color shows through the window while that fades.
        const QRect outer = kPlace.adjusted(-3, -3, 3, 3);
        for (const QRect &edge : {QRect(outer.left(), outer.top(), outer.width(), 3), QRect(outer.left(), kPlace.bottom() + 1, outer.width(), 3),
                                  QRect(outer.left(), kPlace.top(), 3, kPlace.height()), QRect(kPlace.right() + 1, kPlace.top(), 3, kPlace.height())})
            p.fillRect(edge, m_theme->accent());
        p.drawImage(kPlace, m_window->grabWindow());
        const double picture = m_pictureIn.value();
        if (picture > 0.001 && !m_picture.isNull()) {
            p.fillRect(kPlace, QColor(0, 0, 0, int(170 * picture)));
            const QSizeF size = QSizeF(m_picture.size()).scaled(QSizeF(1200, 800), Qt::KeepAspectRatio);
            QRectF at(QPointF(), size * (0.94 + 0.06 * picture));
            at.moveCenter(QRectF(kPlace).center() + QPointF(0, 24 * (1 - picture)));
            p.setOpacity(in * picture);
            p.fillRect(at.adjusted(-3, -3, 3, 3), QColor("#f2f2f2"));
            const double closer = m_pictureCloser.value();
            const QSizeF part = QSizeF(m_picture.size()) / (1 + 0.9 * closer);
            QRectF from(QPointF(), part);
            const QPointF whole = QRectF(m_picture.rect()).center();
            from.moveCenter(whole + (QPointF(m_picture.width() * m_closerAt.x(), m_picture.height() * m_closerAt.y()) - whole) * closer);
            p.drawImage(at, m_picture, from);
            p.setOpacity(in);
        }
        const double pointer = m_pointerIn.value();
        if (pointer > 0.001) {
            p.setOpacity(in * pointer * (1 - picture));
            p.translate(QPointF(kPlace.topLeft()) + m_pointer * kScale);
            drawPointer(p);
        }
        p.restore();
    }

    void drawPointer(QPainter &p) const {
        QPainterPath path;
        if (m_cross) {
            for (const auto &[a, b] : {std::pair(QPointF(-15, 0), QPointF(15, 0)), std::pair(QPointF(0, -15), QPointF(0, 15))}) {
                path.moveTo(a);
                path.lineTo(b);
            }
            p.strokePath(path, QPen(QColor(0, 0, 0, 200), 5));
            p.strokePath(path, QPen(Qt::white, 2));
            return;
        }
        path.moveTo(0, 0);
        for (const QPointF &point : {QPointF(0, 27), QPointF(6.4, 21), QPointF(10.6, 30.6), QPointF(15, 28.7),
                                     QPointF(10.9, 19.3), QPointF(19.4, 19.3)})
            path.lineTo(point);
        path.closeSubpath();
        p.setPen(QPen(Qt::white, 2));
        p.setBrush(QColor("#101010"));
        p.drawPath(path);
    }

    void captionStrip(QPainter &p) {
        const double in = m_caption.value() * m_shown.value();
        const int top = kPlace.bottom() + 1;
        const QRect strip(kPlace.left(), top, kPlace.width(), kFrame.height() - top);
        const QColor ink = m_theme->foreground();
        if (in > 0.001) {
            p.setPen(faded(ink, in));
            p.setFont(font(32, true));
            p.drawText(strip.adjusted(0, 28, 0, 0), Qt::AlignLeft | Qt::AlignTop, m_title);
            p.setPen(faded(ink, in * 0.7));
            p.setFont(font(21, false));
            p.drawText(strip.adjusted(0, 75, 0, 0), Qt::AlignLeft | Qt::AlignTop, m_line);
        }
        // The keys, from the right, lit while they go down.
        const double age = double(m_capAge) / kRate;
        const double seen = m_shown.value() * (1 - ease((age - 1.6) / 0.4)) * (m_capsLeave ? m_caption.value() : 1);
        if (m_caps.isEmpty() || seen <= 0.001)
            return;
        const double lit = 1 - ease((age - 0.12) / 0.35);
        p.setFont(font(24, true));
        double right = strip.right();
        for (int i = int(m_caps.size()) - 1; i >= 0; --i) {
            const double width = std::max(56.0, p.fontMetrics().horizontalAdvance(m_caps[i]) + 36.0);
            const QRectF cap(right - width, strip.top() + 36, width, 56);
            p.setPen(QPen(faded(m_theme->accent(), seen), 2));
            p.setBrush(faded(mixed(m_theme->background(), m_theme->accent(), lit), seen));
            p.drawRect(cap);
            p.setPen(faded(lit > 0.45 ? m_theme->accentForeground() : m_theme->accent(), seen));
            p.drawText(cap, Qt::AlignCenter, m_caps[i]);
            right -= width + 12;
        }
    }

    void cards(QPainter &p) const {
        const double in = m_cardIn.value();
        if (in <= 0.001)
            return;
        p.save();
        p.setOpacity(in);
        p.translate(0, 18 * (1 - in));
        const QRect all({}, kFrame);
        int y = 330;
        if (m_card.icon) {
            QIcon(":/omari.svg").paint(&p, QRect(kFrame.width() / 2 - 90, y, 180, 180));
            y += 214;
        }
        p.setPen(m_theme->foreground());
        p.setFont(font(76, true));
        p.drawText(QRect(0, y, all.width(), 100), Qt::AlignHCenter | Qt::AlignTop, m_card.title);
        p.setPen(faded(m_theme->foreground(), 0.8));
        p.setFont(font(30, false));
        p.drawText(QRect(0, y + 116, all.width(), 50), Qt::AlignHCenter | Qt::AlignTop, m_card.line);
        p.setPen(faded(m_theme->foreground(), 0.75));
        p.setFont(font(24, false));
        p.drawText(QRect(0, 930, all.width(), 100), Qt::AlignHCenter | Qt::AlignTop, m_card.note);
        p.restore();
    }

    QQuickWindow *m_window;
    Theme *m_theme;
    QProcess m_encoder;
    QElapsedTimer m_clock;
    int m_count = 0;
    qint64 m_late = 0;
    QString m_title, m_line;
    QStringList m_caps;
    int m_capAge = 0;
    bool m_capsLeave = false;
    Card m_card;
    QImage m_picture, m_ground, m_shadowed;
    QColor m_groundOf;
    QPointF m_pointer;
    bool m_cross = false;
    Glide m_caption, m_shown, m_cardIn, m_pictureIn, m_pictureCloser, m_pointerIn;
    QPointF m_closerAt;
};

} // namespace

int main(int argc, char *argv[]) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    qputenv("QT_QUICK_BACKEND", "software");
    qputenv("QT_SCALE_FACTOR", QByteArray::number(kScale));
    QGuiApplication app(argc, argv);
    if (argc != 5) {
        fputs("Usage: omari_film <T1 with a tumor> <second scan> <themes folder> <video.mp4>\n", stderr);
        return 1;
    }
    const QDir themes(argv[3]);

    // A desktop of its own, whose theme and language the film can change.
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
    Theme theme(home.path());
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
    window->resize(kWindow);
    if (!QTest::qWaitForWindowExposed(window))
        return 1;
    window->requestActivate();
    QTest::qWait(300);

    auto wait = [&](auto condition) { return QTest::qWaitFor(condition, 60000); };
    auto pane = [&](const char *name) { return item(window->contentItem(), name); };
    // Where a pixel of the slice a view shows is in the window.
    auto in = [&](QQuickItem *view, double column, double row) {
        QPointF point;
        QMetaObject::invokeMethod(view, "fromImage", Q_RETURN_ARG(QPointF, point), Q_ARG(double, column), Q_ARG(double, row));
        return view->mapToScene(point);
    };

    Film film(window, &theme, argv[4]);
    auto zoom = [&](QQuickItem *view, double column, double row, double factor, double seconds) {
        const int frames = std::lround(seconds * kRate);
        double done = 1;
        for (int i = 1; i <= frames; ++i) {
            const double due = std::pow(factor, ease(double(i) / frames));
            const QPointF at = view->mapFromScene(in(view, column, row));
            QMetaObject::invokeMethod(view, "zoomBy", Q_ARG(double, due / done), Q_ARG(double, at.x()), Q_ARG(double, at.y()));
            done = due;
            film.frame();
        }
    };

    // Where the tumor is in sub-PAT03's T1, in voxels: its middle at x 61,
    // y 168, z 196. On the axial slice it fills the box from 42,145 to
    // 80,191, and white matter lies across the midline from it, at 98,156.
    constexpr int kTumor = 197;

    film.card({"Omari", "An MRI viewer for Omarchy", {}, true}, 0);
    film.hold(2.0);
    film.dropCard();
    film.hold(0.3);
    film.showWindow(true);
    film.caption("Open a scan", "NIfTI or DICOM, a file or a whole folder");
    film.hold(1.1);
    film.key({"O"}, Qt::Key_O);
    if (!wait([&] { return backend.loaded(); }))
        return 1;
    film.hold(1.3);

    film.caption("Walk through it", "With the wheel, the arrow keys, or Space to play");
    auto *view = pane("view");
    film.appear(in(view, 118, 60));
    film.moveTo(in(view, 92, 118), 0.5);
    film.wheel(-46, 1.3);
    film.wheel(kTumor - backend.slice(), 2.3);
    film.moveTo(in(view, 61, 168), 0.7);
    film.hold(0.7);

    film.caption("Three planes, one point", "Drag in any of them, and the other two follow");
    film.key({"V"}, Qt::Key_V, {}, 0.4);
    auto *axial = pane("pane0.view");
    auto *coronal = pane("pane1.view");
    const int nz = backend.depth();
    // Closer about the head, which leaves much of its slices empty.
    auto closer = [&](double factor) {
        for (const auto &[on, column, row] : {std::tuple(axial, 80.0, 112.0), std::tuple(coronal, 80.0, 84.0), std::tuple(pane("pane2.view"), 128.0, 84.0)}) {
            const QPointF at = on->mapFromScene(in(on, column, row));
            QMetaObject::invokeMethod(on, "zoomBy", Q_ARG(double, factor), Q_ARG(double, at.x()), Q_ARG(double, at.y()));
        }
    };
    for (int i = 1; i <= 15; ++i) {
        closer(std::pow(1.35, ease(i / 15.0) - ease((i - 1) / 15.0)));
        film.frame();
    }
    film.cross(true);
    film.moveTo(in(axial, 104, 96), 0.5);
    film.press();
    film.moveTo(in(axial, 98, 170), 0.8);
    film.moveTo(in(axial, 61, 168), 0.8);
    film.release();
    film.hold(0.2);
    film.moveTo(in(coronal, 61, nz - 1 - kTumor), 0.6);
    film.press();
    film.moveTo(in(coronal, 80, nz - 1 - 130), 0.8);
    film.moveTo(in(coronal, 61, nz - 1 - kTumor), 0.9);
    film.release();
    film.hold(0.8);

    film.caption("Measure what you see", "Regions, rulers and angles");
    QTest::keyClick(window, Qt::Key_1);
    film.key({"V"}, Qt::Key_V, {}, 0.1);
    film.cross(false);
    view = pane("view");
    film.hold(0.2);
    zoom(view, 72, 178, 1.75, 0.8);
    film.key({"G"}, Qt::Key_G);
    film.cross(true);
    film.moveTo(in(view, 42, 145), 0.5);
    film.drag(in(view, 80, 191), 0.9);
    film.hold(0.3);
    film.moveTo(in(view, 93, 147), 0.4);
    film.drag(in(view, 103, 165), 0.5);
    film.hold(0.2);
    film.key({"M"}, Qt::Key_M);
    film.moveTo(in(view, 32, 112), 0.5);
    film.drag(in(view, 128, 112), 0.8);
    film.moveTo(in(view, 112, 188), 0.4);
    film.hold(0.7);

    film.caption("Change your mind", "Undo and redo every measurement");
    film.key({"Ctrl", "Z"}, Qt::Key_Z, Qt::ControlModifier, 0.45);
    film.key({"Ctrl", "Z"}, Qt::Key_Z, Qt::ControlModifier, 0.6);
    film.key({"Ctrl", "Shift", "Z"}, Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier, 0.45);
    film.key({"Ctrl", "Shift", "Z"}, Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier, 0.6);

    film.caption("Save a picture to show someone", "With its measurements and the patient's sides on it");
    film.key({"Shift", "E"}, Qt::Key_E, Qt::ShiftModifier);
    QImage saved;
    if (!wait([&] { return saved.load(picker.picture.toLocalFile()); }))
        return 1;
    film.picture(saved);
    film.hold(1.2);
    film.closer({0.45, 0.6}, 24);
    film.hold(2.3);
    film.dropPicture();
    film.hold(0.4);

    // The comparison is shown without the measurements.
    film.caption("Compare two scans", "The same head and slice in another kind of scan");
    film.key({"Shift", "Del"}, Qt::Key_Delete, Qt::ShiftModifier, 0.5);
    QTest::keyClick(window, Qt::Key_Escape);
    // Out of sight until there are two pictures, and then on the first.
    film.vanish();
    zoom(view, 72, 178, 1 / 1.75, 0.5);
    film.cross(false);
    QTest::keyClick(window, Qt::Key_0);
    film.key({"Shift", "O"}, Qt::Key_O, Qt::ShiftModifier);
    if (!wait([&] { return !backend.secondLoading() && backend.secondLoaded(); }))
        return 1;
    view = pane("view");
    film.appear(in(view, 100, 104));
    film.hold(0.8);
    film.moveTo(in(view, 61, 168), 0.9);
    film.hold(0.5);
    film.wheel(-14, 0.8);
    film.wheel(14, 0.8);
    film.hold(0.3);

    film.caption("Or lay one over the other", "As faint or as strong as you like");
    film.key({"D"}, Qt::Key_D, {}, 0.3);
    view = pane("view");
    film.moveTo(in(view, 61, 168), 0.5);
    for (int i = 0; i < 4; ++i)
        film.key({",  fainter"}, Qt::Key_Comma, {}, 0.05);
    film.hold(0.2);
    for (int i = 0; i < 4; ++i)
        film.key({".  stronger"}, Qt::Key_Period, {}, 0.05);
    film.hold(0.3);
    film.vanish();
    zoom(view, 72, 178, 1.6, 0.6);
    film.caption("Fit them when the patient moved", "By the pictures, with one key");
    film.key({"F"}, Qt::Key_F);
    if (!wait([&] { return backend.fitted(); }))
        return 1;
    // Back and forth, since what a fit of a millimeter changes is only seen
    // when the two pictures follow each other.
    film.hold(1.1);
    film.key({"F"}, Qt::Key_F, {}, 0.7);
    film.key({"F"}, Qt::Key_F);
    if (!wait([&] { return backend.fitted(); }))
        return 1;
    film.hold(1.2);
    QTest::keyClick(window, Qt::Key_0);
    film.key({"V"}, Qt::Key_V, {}, 0.4);
    axial = pane("pane0.view");
    film.cross(true);
    film.appear(in(axial, 98, 120));
    film.hold(0.3);
    film.press();
    film.moveTo(in(axial, 61, 168), 1.2);
    film.release();
    film.hold(0.7);

    film.cross(false);
    film.vanish();
    film.caption("A key for every tool", "? shows them all");
    film.key({"?"}, Qt::Key_Question, {}, 2.0);
    film.key({"Esc"}, Qt::Key_Escape, {}, 0.5);
    film.key({"Shift", "D"}, Qt::Key_D, Qt::ShiftModifier, 0.7);
    film.caption("Follows your theme", "Tokyo Night");
    // The measurements in the three planes again, with the ruler and an
    // angle, closer about the tumor.
    axial = pane("pane0.view");
    coronal = pane("pane1.view");
    backend.measurements()->add("region", 0, kTumor, {QPointF(42, 145), QPointF(80, 191)});
    backend.measurements()->add("ruler", 1, 168, {QPointF(33, nz - 1 - 203), QPointF(85, nz - 1 - 203)});
    backend.measurements()->add("angle", 2, 61, {QPointF(140, 36), QPointF(166, 86), QPointF(193, 36)});
    backend.measurements()->select(0);

    const std::pair<const char *, const char *> looks[] = {
        {"tokyo-night", "Tokyo Night"}, {"gruvbox", "Gruvbox"},          {"hackerman", "Hackerman"},
        {"catppuccin-latte", "Catppuccin Latte"}, {"everforest", "Everforest"}, {"ristretto", "Ristretto"}};
    for (const auto &[folder, name] : looks) {
        QFile colors(themes.filePath(QString(folder) + "/colors.toml"));
        const QColor before = theme.accent();
        if (!colors.open(QIODevice::ReadOnly) || !put(home.path() + "/theme/colors.toml", colors.readAll())
            || !wait([&] { return theme.accent() != before; })) {
            fprintf(stderr, "No theme %s\n", folder);
            return 1;
        }
        film.line(name);
        film.hold(0.95);
    }
    QFile::remove(home.path() + "/theme/colors.toml");
    wait([&] { return theme.accent() == QColor("#FFD60A"); });

    film.caption("Speaks 50 languages", "English");
    const std::pair<const char *, const char *> tongues[] = {{"ja", "日本語"}, {"de", "Deutsch"}, {"hi", "हिन्दी"}, {"ar", "العربية"}};
    film.hold(0.8);
    for (const auto &[code, name] : tongues) {
        put(home.path() + "/language", QByteArray(code) + "\n");
        wait([&, code = code] { return translator.language() == code; });
        film.line(name);
        film.hold(1.0);
    }

    film.showWindow(false, 14);
    film.hold(0.5);
    film.card({"Omari", "github.com/yamz8/omari",
               "For looking at scans, not for diagnosis.\nScans: BTC_preop, Aerts and Marinazzo, OpenNeuro ds001226 (CC0)", true});
    film.hold(3.2);

    fprintf(stderr, "%.1f s of film, at most %lld ms behind\n", film.seconds(), static_cast<long long>(film.late()));
    return film.finish() ? 0 : 1;
}
