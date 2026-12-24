// Films the real window on the real Omarchy desktop as it is driven with
// keys and the mouse, with a caption and the keys pressed beneath it, as a
// 1080p video. Not installed and not a test:
//   cmake --build build --target omari_film
//   tools/film-desktop <T1 with a tumor> <second scan> <video.mp4>
// which gives the desktop a monitor nobody sees, with its bar and wallpaper,
// runs this on it, and takes the monitor away again:
//   build/omari_film <T1 with a tumor> <second scan> <monitor> <video.mp4>
// Each frame is a picture of that whole monitor, taken with grim, with the
// caption, the keys and a pointer drawn over it. The window is the app's
// own, laid out by Hyprland, in the desktop's theme; only what it is told to
// do comes from here, and it never takes the keyboard from whoever sits at
// the desktop. The film used sub-PAT03's T1 and the first volume of its
// acq-PA diffusion scan from OpenNeuro ds001226 (CC0), the notes cleared
// from their headers. It encodes with ffmpeg and quits by itself.

#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QGuiApplication>
#include <QIcon>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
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
#include <QThread>
#include <QtQml>
#include <QtTest>
#include <qpa/qwindowsysteminterface.h>

#include "backend.h"
#include "filepicker.h"
#include "measurements.h"
#include "sliceitem.h"
#include "theme.h"
#include "translator.h"

namespace {

constexpr int kRate = 30;
constexpr QSize kFrame(1920, 1080);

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
    Film(const QString &monitor, Theme *theme, const QString &path) : m_monitor(monitor), m_theme(theme) {
        m_encoder.setProcessChannelMode(QProcess::ForwardedChannels);
        m_encoder.start("ffmpeg", {"-v", "error", "-y", "-f", "rawvideo", "-pix_fmt", "bgra", "-s",
                                   QString("%1x%2").arg(kFrame.width()).arg(kFrame.height()), "-r", QString::number(kRate),
                                   "-i", "-", "-c:v", "libx264", "-preset", "medium", "-crf", "17", "-pix_fmt", "yuv420p",
                                   "-color_primaries", "bt709", "-color_trc", "bt709", "-colorspace", "bt709", "-vf",
                                   "scale=out_color_matrix=bt709", "-movflags", "+faststart", path});
    }

    bool finish() {
        m_encoder.closeWriteChannel();
        return m_encoder.waitForFinished(120000) && m_encoder.exitCode() == 0;
    }

    // Where the window is on the monitor, in the frame's pixels: the
    // caption goes under it, and the pointer and the saved picture over it.
    void place(const QRect &place, double scale) {
        m_place = place;
        m_scale = scale;
    }
    void follow(QQuickWindow *window) { m_window = window; }

    void hold(double seconds) {
        for (int i = 0; i < std::lround(seconds * kRate); ++i)
            frame();
    }
    // Frames until something is so, as when a scan is read.
    template <typename Condition> bool until(Condition condition, double atMost = 60) {
        for (int i = 0; i < atMost * kRate && !condition(); ++i)
            frame();
        return condition();
    }

    // What the desktop does by itself in its own time, such as opening a
    // window: pictures as fast as they can be taken, each kept for as long
    // as it showed.
    void live(double seconds) {
        QList<std::pair<qint64, QImage>> taken;
        QElapsedTimer clock;
        clock.start();
        do {
            QCoreApplication::processEvents();
            const qint64 at = clock.elapsed();
            taken.append({at, capture()});
        } while (clock.elapsed() < seconds * 1000);
        qsizetype shown = 0;
        for (int i = 0; i < std::lround(seconds * kRate); ++i) {
            while (shown + 1 < taken.size() && taken[shown + 1].first <= i * 1000 / kRate)
                ++shown;
            write(taken[shown].second);
        }
    }

    // With the app's icon before it, and there at once, for the first frame.
    void opening(const QString &title, const QString &line) {
        m_title = title;
        m_line = line;
        m_captionIcon = true;
        m_caption.set(1, 0);
    }
    void caption(const QString &title, const QString &line) {
        m_captionIcon = false;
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
        if (!title.isEmpty())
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
    // Types a word, a letter at a time, as into the shortcuts' search.
    void type(const QString &word, double each) {
        m_caps = {word};
        m_capAge = 0;
        for (const QChar c : word) {
            QTest::keyClick(m_window, c.toLatin1());
            hold(each);
        }
    }
    void card(const Card &card, int over = 14) {
        m_card = card;
        m_cardIn.set(1, over);
    }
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
    // Where the wheel turns while the pointer is out of sight.
    void put(QPointF at) {
        m_pointer = at;
        QTest::mouseMove(m_window, at.toPoint());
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

    // One frame: what was just done is drawn by the app and shown by the
    // desktop, which is given the time for both, and then pictured.
    void frame() {
        QTest::qWait(45);
        write(capture());
    }
    double seconds() const { return double(m_count) / kRate; }

private:
    QFont font(int size, bool bold) const {
        QFont font("JetBrainsMono Nerd Font");
        font.setStyleHint(QFont::Monospace);
        font.setPixelSize(size);
        font.setBold(bold);
        return font;
    }

    // The whole monitor as it shows now, without the desktop's own pointer.
    QImage capture() {
        QProcess grim;
        grim.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        grim.start("grim", {"-o", m_monitor, "-t", "ppm", "-"});
        QImage image;
        bool ran = grim.waitForFinished(10000);
        QByteArray bytes = grim.readAllStandardOutput();
        // A monitor that has only just come up may not give its first one.
        for (int again = 0; again < 5 && (!ran || bytes.isEmpty()); ++again) {
            QThread::msleep(300);
            grim.start("grim", {"-o", m_monitor, "-t", "ppm", "-"});
            ran = grim.waitForFinished(10000);
            bytes = grim.readAllStandardOutput();
        }
        if (!ran || !image.loadFromData(bytes, "PPM")) {
            fprintf(stderr, "grim took no picture of the monitor (%lld bytes)\n", static_cast<long long>(bytes.size()));
            exit(1);
        }
        image = image.convertToFormat(QImage::Format_RGB32);
        return image.size() == kFrame ? image : image.scaled(kFrame, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }

    void write(QImage out) {
        QPainter p(&out);
        p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);
        overWindow(p);
        captionStrip(p);
        cards(p);
        p.end();
        m_encoder.write(reinterpret_cast<const char *>(out.constBits()), out.sizeInBytes());
        while (m_encoder.bytesToWrite() > 60'000'000 && m_encoder.waitForBytesWritten(20000)) {
        }
        for (Glide *glide : {&m_caption, &m_cardIn, &m_pictureIn, &m_pictureCloser, &m_pointerIn})
            glide->tick();
        ++m_capAge;
        ++m_count;
    }

    // The saved picture and the pointer, over the window.
    void overWindow(QPainter &p) {
        if (!m_window)
            return;
        p.save();
        const double picture = m_pictureIn.value();
        if (picture > 0.001 && !m_picture.isNull()) {
            p.fillRect(m_place, QColor(0, 0, 0, int(170 * picture)));
            const QSizeF size = QSizeF(m_picture.size()).scaled(QSizeF(m_place.size()) * 0.86, Qt::KeepAspectRatio);
            QRectF at(QPointF(), size * (0.94 + 0.06 * picture));
            at.moveCenter(QRectF(m_place).center() + QPointF(0, 24 * (1 - picture)));
            p.setOpacity(picture);
            p.fillRect(at.adjusted(-3, -3, 3, 3), QColor("#f2f2f2"));
            const double closer = m_pictureCloser.value();
            const QSizeF part = QSizeF(m_picture.size()) / (1 + 0.9 * closer);
            QRectF from(QPointF(), part);
            const QPointF whole = QRectF(m_picture.rect()).center();
            from.moveCenter(whole + (QPointF(m_picture.width() * m_closerAt.x(), m_picture.height() * m_closerAt.y()) - whole) * closer);
            p.drawImage(at, m_picture, from);
        }
        const double pointer = m_pointerIn.value();
        if (pointer > 0.001) {
            p.setOpacity(pointer * (1 - picture));
            p.translate(QPointF(m_place.topLeft()) + m_pointer * m_scale);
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

    // The caption on one line, on a plate of the theme's own under the
    // window and as wide as it, so that it reads on any wallpaper: what the
    // scene is, what to know of it, and from the right the keys pressed.
    void captionStrip(QPainter &p) {
        const double in = m_caption.value() * (1 - m_cardIn.value());
        if (in <= 0.001)
            return;
        const int below = kFrame.height() - m_place.bottom();
        const QRect strip(m_place.left() - 3, m_place.bottom() + 1 + (below - 58) / 2, m_place.width() + 6, 58);
        p.fillRect(strip, faded(m_theme->background(), 0.94 * in));
        const QColor ink = m_theme->foreground();
        int left = strip.left() + 22;
        if (m_captionIcon) {
            p.setOpacity(in);
            QIcon(":/omari.svg").paint(&p, QRect(left - 6, strip.top() + 7, 44, 44));
            p.setOpacity(1);
            left += 56;
        }
        // Large enough to read where the film plays small, in a feed.
        p.setPen(faded(ink, in));
        p.setFont(font(30, true));
        p.drawText(QRect(left, strip.top(), strip.width(), strip.height()), Qt::AlignLeft | Qt::AlignVCenter, m_title);
        left += p.fontMetrics().horizontalAdvance(m_title) + 26;
        p.setPen(faded(ink, in * 0.75));
        p.setFont(font(22, false));
        p.drawText(QRect(left, strip.top() + 2, strip.right() - left, strip.height()), Qt::AlignLeft | Qt::AlignVCenter, m_line);

        // The keys, from the right, lit while they go down.
        const double age = double(m_capAge) / kRate;
        const double seen = in * (1 - ease((age - 1.6) / 0.4)) * (m_capsLeave ? m_caption.value() : 1);
        if (m_caps.isEmpty() || seen <= 0.001)
            return;
        const double lit = 1 - ease((age - 0.12) / 0.35);
        p.setFont(font(22, true));
        double right = strip.right() - 12;
        for (int i = int(m_caps.size()) - 1; i >= 0; --i) {
            const double width = std::max(46.0, p.fontMetrics().horizontalAdvance(m_caps[i]) + 28.0);
            const QRectF cap(right - width, strip.top() + 8, width, 42);
            p.setPen(QPen(faded(m_theme->accent(), seen), 2));
            p.setBrush(faded(mixed(m_theme->background(), m_theme->accent(), lit), seen));
            p.drawRect(cap);
            p.setPen(faded(lit > 0.45 ? m_theme->accentForeground() : m_theme->accent(), seen));
            p.drawText(cap, Qt::AlignCenter, m_caps[i]);
            right -= width + 10;
        }
    }

    // The last word, over the desktop gone dark.
    void cards(QPainter &p) const {
        const double in = m_cardIn.value();
        if (in <= 0.001)
            return;
        p.save();
        const QRect all({}, kFrame);
        p.fillRect(all, faded(m_theme->background(), 0.88 * in));
        p.setOpacity(in);
        p.translate(0, 18 * (1 - in));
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

    QString m_monitor;
    QQuickWindow *m_window = nullptr;
    QRect m_place;
    double m_scale = 1;
    Theme *m_theme;
    QProcess m_encoder;
    int m_count = 0;
    QString m_title, m_line;
    QStringList m_caps;
    int m_capAge = 0;
    bool m_capsLeave = false, m_captionIcon = false;
    Card m_card;
    QImage m_picture;
    QPointF m_pointer;
    bool m_cross = false;
    Glide m_caption, m_cardIn, m_pictureIn, m_pictureCloser, m_pointerIn;
    QPointF m_closerAt;
};

// What hyprctl says, as JSON.
QJsonDocument hyprland(const QString &what) {
    QProcess hyprctl;
    hyprctl.start("hyprctl", {"-j", what});
    hyprctl.waitForFinished(5000);
    return QJsonDocument::fromJson(hyprctl.readAllStandardOutput());
}

} // namespace

int main(int argc, char *argv[]) {
    // A name of its own to Hyprland, so that the rule that places the film's
    // window leaves the person's own Omari windows alone.
    QGuiApplication::setDesktopFileName("omari-film");
    QGuiApplication app(argc, argv);
    if (argc != 5) {
        fputs("Usage: omari_film <T1 with a tumor> <second scan> <monitor> <video.mp4>\n", stderr);
        return 1;
    }
    const QString monitor = argv[3];

    // The monitor, in the desktop's own pixels, and how many of the frame's
    // each of those is.
    QJsonObject screen;
    for (const QJsonValue &value : hyprland("monitors").array())
        if (value.toObject().value("name").toString() == monitor)
            screen = value.toObject();
    if (screen.isEmpty()) {
        fprintf(stderr, "No monitor %s\n", argv[3]);
        return 1;
    }
    const double scale = screen.value("scale").toDouble(1);
    const QPoint origin(screen.value("x").toInt(), screen.value("y").toInt());

    // The desktop's own theme, which its bar and wallpaper are in too; a
    // language of the film's own, which it can change.
    QTemporaryDir home;
    QQuickStyle::setStyle("Material");
    auto put = [](const QString &path, const QByteArray &bytes) {
        QSaveFile file(path);
        return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
    };
    put(home.path() + "/language", "en\n");
    Translator translator(home.path() + "/language");
    app.installTranslator(&translator);
    Theme theme;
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

    // The desktop alone, saying what is about to open on it. The caption is
    // where it will be under the window: tools/film-desktop's rule puts the
    // window there.
    Film film(monitor, &theme, argv[4]);
    film.place(QRect(QPoint(std::lround(160 * scale), std::lround(62 * scale)), QSize(960, 600) * scale), scale);
    film.opening("Omari", "An MRI viewer for Omarchy");
    film.hold(0.8);

    engine.load(QUrl("qrc:/Main.qml"));
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
    if (!window)
        return 1;
    // Hyprland opens it in its own time.
    film.live(1.0);
    // The keys go to it whichever window the person's own keyboard is in:
    // the film never takes that from them.
    QWindowSystemInterface::handleFocusWindowChanged(window, Qt::ActiveWindowFocusReason);
    QCoreApplication::processEvents();

    // Where Hyprland put it, in the frame's pixels.
    QRect place;
    for (const QJsonValue &value : hyprland("clients").array()) {
        const QJsonObject client = value.toObject();
        if (client.value("pid").toInteger() != QCoreApplication::applicationPid())
            continue;
        const QJsonArray at = client.value("at").toArray(), size = client.value("size").toArray();
        place = QRect(std::lround((at[0].toInt() - origin.x()) * scale), std::lround((at[1].toInt() - origin.y()) * scale),
                      std::lround(size[0].toInt() * scale), std::lround(size[1].toInt() * scale));
    }
    if (place.isEmpty() || !QRect({}, kFrame).contains(place)) {
        fprintf(stderr, "The window isn't where the film expects it on the monitor: %d,%d %dx%d of the frame\n", place.x(), place.y(),
                place.width(), place.height());
        for (const QJsonValue &value : hyprland("clients").array())
            if (value.toObject().value("pid").toInteger() == QCoreApplication::applicationPid())
                fputs(QJsonDocument(value.toObject()).toJson().constData(), stderr);
        return 1;
    }
    film.place(place, scale);
    film.follow(window);

    auto wait = [&](auto condition) { return film.until(condition); };
    auto pane = [&](const char *name) { return item(window->contentItem(), name); };
    // Where a pixel of the slice a view shows is in the window.
    auto in = [&](QQuickItem *view, double column, double row) {
        QPointF point;
        QMetaObject::invokeMethod(view, "fromImage", Q_RETURN_ARG(QPointF, point), Q_ARG(double, column), Q_ARG(double, row));
        return view->mapToScene(point);
    };

    // Where the tumor is in sub-PAT03's T1, in voxels: its middle at x 61,
    // y 168, z 196. On the axial slice it fills the box from 42,145 to
    // 80,191, and white matter lies across the midline from it, at 98,156.
    constexpr int kTumor = 197;

    // Nothing open yet, as the app starts; O opens a scan.
    film.hold(0.6);
    film.key({"O"}, Qt::Key_O);
    if (!wait([&] { return backend.loaded(); }))
        return 1;
    auto *view = pane("view");
    backend.setProperty("slice", 138);
    // Off the slice, so that no voxel is read under a pointer nobody sees.
    film.put(in(view, -12, 128));
    film.hold(0.9);

    film.caption("Walk through a scan", "NIfTI or DICOM, with the wheel, the arrows, or Space");
    film.appear(in(view, 118, 60));
    film.moveTo(in(view, 92, 118), 0.5);
    film.wheel(kTumor - backend.slice(), 2.4);
    film.moveTo(in(view, 61, 168), 0.6);
    film.hold(0.6);

    film.caption("Three planes, one point", "Point in any of them, and the others follow");
    film.key({"V"}, Qt::Key_V, {}, 0.5);
    auto *axial = pane("pane0.view");
    auto *coronal = pane("pane1.view");
    const int nz = backend.depth();
    film.cross(true);
    film.moveTo(in(axial, 104, 96), 0.5);
    film.press();
    film.moveTo(in(axial, 98, 170), 0.7);
    film.moveTo(in(axial, 61, 168), 0.7);
    film.release();
    film.hold(0.2);
    // In a small pane too, which stays where it is.
    film.moveTo(in(coronal, 61, nz - 1 - kTumor), 0.6);
    film.press();
    film.moveTo(in(coronal, 80, nz - 1 - 130), 0.7);
    film.moveTo(in(coronal, 61, nz - 1 - kTumor), 0.8);
    film.release();
    film.hold(0.3);
    // Any of the three can be the large one.
    film.line("1, 2 and 3 choose the large one");
    film.vanish();
    film.key({"2"}, Qt::Key_2, {}, 0.8);
    film.key({"3"}, Qt::Key_3, {}, 0.8);
    film.key({"1"}, Qt::Key_1, {}, 0.5);

    film.caption("Measure what you see", "Regions, rulers and angles");
    backend.setProperty("slice", kTumor);
    film.key({"V"}, Qt::Key_V, {}, 0.3);
    view = pane("view");
    film.cross(false);
    film.appear(in(view, 100, 120));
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

    film.caption("Save a picture to show someone", "With its measurements and the patient's sides on it");
    film.key({"Shift", "E"}, Qt::Key_E, Qt::ShiftModifier);
    QImage saved;
    if (!wait([&] { return saved.load(picker.picture.toLocalFile()); }))
        return 1;
    // What was said of the save would sit under the picture.
    window->setProperty("notice", QString());
    film.picture(saved);
    film.hold(1.0);
    film.closer({0.45, 0.6}, 24);
    film.hold(1.7);
    film.dropPicture();
    film.hold(0.4);

    // The comparison is shown without the measurements.
    film.caption("Compare two scans", "The same head and slice in another kind of scan");
    QTest::keyClick(window, Qt::Key_Delete, Qt::ShiftModifier);
    window->setProperty("notice", QString());
    QTest::keyClick(window, Qt::Key_Escape);
    // Out of sight until there are two pictures, and then on the first.
    film.vanish();
    film.cross(false);
    film.key({"Shift", "O"}, Qt::Key_O, Qt::ShiftModifier);
    if (!wait([&] { return !backend.secondLoading() && backend.secondLoaded(); }))
        return 1;
    view = pane("view");
    film.appear(in(view, 100, 104));
    film.hold(0.5);
    film.moveTo(in(view, 61, 168), 0.8);
    film.hold(0.4);
    film.wheel(-14, 0.7);
    film.wheel(14, 0.7);
    film.hold(0.3);

    film.caption("Or lay one over the other", "As faint or as strong as you like");
    film.key({"D"}, Qt::Key_D, {}, 0.4);
    view = pane("view");
    film.moveTo(in(view, 61, 168), 0.5);
    for (int i = 0; i < 4; ++i)
        film.key({",  fainter"}, Qt::Key_Comma, {}, 0.05);
    film.hold(0.2);
    for (int i = 0; i < 4; ++i)
        film.key({".  stronger"}, Qt::Key_Period, {}, 0.05);
    film.hold(0.3);
    film.vanish();
    film.caption("Fit them when the patient moved", "By the pictures, with one key");
    film.key({"F"}, Qt::Key_F);
    if (!wait([&] { return backend.fitted(); }))
        return 1;
    // Back and forth, since what a fit of a millimeter changes is only seen
    // when the two pictures follow each other.
    film.hold(1.0);
    film.key({"F"}, Qt::Key_F, {}, 0.7);
    film.key({"F"}, Qt::Key_F);
    if (!wait([&] { return backend.fitted(); }))
        return 1;
    film.hold(1.0);

    // The sheet is the menu: what is typed is found, and Enter does it.
    film.caption("Every command, one key away", "? lists them all, and typing finds one");
    film.key({"?"}, Qt::Key_Question, {}, 1.5);
    film.type("details", 0.12);
    film.hold(0.6);
    film.key({"Enter"}, Qt::Key_Return, {}, 1.8);
    film.key({"Esc"}, Qt::Key_Escape, {}, 0.5);

    film.caption("Speaks 50 languages", "English");
    // The three planes, which say the most, and one scan on them.
    QTest::keyClick(window, Qt::Key_D, Qt::ShiftModifier);
    window->setProperty("notice", QString());
    QTest::keyClick(window, Qt::Key_V);
    // Off the slice, so that the words are the app's own and no voxel's.
    film.put(in(pane("pane0.view"), -40, 128));
    film.hold(0.6);
    const std::pair<const char *, const char *> tongues[] = {{"ja", "日本語"}, {"de", "Deutsch"}, {"hi", "हिन्दी"}, {"ar", "العربية"}};
    for (const auto &[code, name] : tongues) {
        put(home.path() + "/language", QByteArray(code) + "\n");
        QTest::qWaitFor([&, code = code] { return translator.language() == code; }, 5000);
        film.line(name);
        film.hold(0.9);
    }
    put(home.path() + "/language", "en\n");
    QTest::qWaitFor([&] { return translator.language() == "en"; }, 5000);

    // It closes as it opened, in the desktop's own time, and the last word
    // is over the desktop it lives on.
    film.caption("", "");
    film.follow(nullptr);
    window->close();
    film.live(0.6);
    film.card({"Omari", "github.com/yamz8/omari",
               "For looking at scans, not for diagnosis.\nScans: BTC_preop, Aerts and Marinazzo, OpenNeuro ds001226 (CC0)", true});
    film.hold(3.2);

    fprintf(stderr, "%.1f s of film\n", film.seconds());
    return film.finish() ? 0 : 1;
}
