// Films the real window on the real Omarchy desktop as it is driven with
// keys and the mouse, with a caption and the keys pressed beneath it, as a
// 1080p video. Not installed and not a test:
//   cmake --build build --target omari_film
//   tools/film-desktop [--long] [--scenes a,b,...] <T1 with a tumor> <second scan> <video.mp4>
// which gives the desktop a monitor nobody sees, with its bar and wallpaper,
// runs this on it, and takes the monitor away again:
//   build/omari_film [--long] [--scenes a,b,...] <T1 with a tumor> <second scan> <monitor> <video.mp4>
// The film is a list of scenes, kShort, kPlain or kLong below: the short cut
// of about half a minute for a feed, with --plain the same without captions
// or a card at the end, or with --long the whole tour. To move,
// drop or add a scene, change those lists; --scenes films only the ones
// named, in the order given, and --list says which there are.
// Each frame is a picture of that whole monitor, taken with grim, with the
// caption, the keys and a pointer drawn over it. The window is the app's
// own, laid out by Hyprland, in the desktop's theme; only what it is told to
// do comes from here, and it never takes the keyboard from whoever sits at
// the desktop. The film used sub-PAT03's T1 and the first volume of its
// acq-PA diffusion scan from OpenNeuro ds001226 (CC0), the notes cleared
// from their headers. It encodes with ffmpeg and quits by itself.

#include <QCommandLineParser>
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
#include <QRegularExpression>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QThread>
#include <QtQml>
#include <QtTest>
#include <functional>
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

// The film, scene by scene: this is where one is moved, dropped or added.
// The scenes themselves are in main, each with its caption and its length.
// A scene whose way of playing isn't written yet is left out as the film
// runs, so the three of the short cut that wait for their features cost
// nothing today.
// The short cut starts with the window already there, tiled on the desktop
// with a scan in it, and goes straight to the 3D view: what stops a thumb
// in a feed comes first. A film whose first scene is "open" starts with
// the empty desktop instead, and the window opening on it.
const QStringList kShort = {"title", "solid", "volume", "solid-volume", "planes", "ruler", "compare", "search", "end"};
// With --plain: the app alone, no caption under it and no card after it,
// and no scene held longer than it plays, since there is nothing to read.
// Its first frame is the 3D view, which is what a feed shows of it before
// it plays, and it ends on the measured volume turning inside the
// see-through head, which is also where a film that loops looks best.
// Nothing in it shows for less than about a second: with no caption to
// say what a view is, one that comes and goes at once reads as a fault.
const QStringList kPlain = {"glass-open", "solid-cut", "planes-held", "ruler", "compare-once", "find-volume", "glass"};
const QStringList kLong = {"tour-open",    "tour-walk", "tour-planes",    "tour-measure",   "tour-picture", "tour-compare",
                           "tour-overlay", "tour-fit",  "tour-shortcuts", "tour-languages", "tour-end"};
// With --agent: a coding agent in a terminal beside the window, asked to
// measure, and what it leaves in the window as it works. The agent is a real
// one, running as the film is taken, so no two takes are the same, and what
// it finds is its own. Its working is shown faster than it was.
const QStringList kAgent = {"agent-ask", "agent-work", "agent-walk", "agent-glass", "agent-end"};
// How many times faster than it was the agent's working is shown.
constexpr double kHaste = 8;
// The one other language the short cut changes to, and its own name.
constexpr const char *kTongue = "ja";

// What a scene starts from. Whatever of it isn't so when the scene comes is
// made so between two frames, unseen: after the scene the tour has before it
// that is nothing at all, and alone or after another it is a cut. What a
// scene doesn't name it takes as it finds it.
struct From {
    enum Second { None, Beside, Overlaid };
    int layout = -1, slice = -1, second = -1, marks = -1, pointer = -1;
    From onePlane() const { return with(&From::layout, 0); }
    From threePlanes() const { return with(&From::layout, 1); }
    From at(int slice) const { return with(&From::slice, slice); }
    From alone() const { return with(&From::second, None); }
    From beside() const { return with(&From::second, Beside); }
    From overlaid() const { return with(&From::second, Overlaid); }
    From unmarked() const { return with(&From::marks, 0); }
    From marked() const { return with(&From::marks, 1); }
    From unpointed() const { return with(&From::pointer, 0); }
    From pointed() const { return with(&From::pointer, 1); }

private:
    From with(int From::*what, int value) const {
        From from = *this;
        from.*what = value;
        return from;
    }
};

struct Scene {
    // Where in a film it can be: the one that opens the window only first,
    // the one that closes it only last.
    enum Where { Anywhere, First, Last };
    QString name;
    // Three or four words under the window, and for the tour a quieter line
    // after them saying more.
    QString caption, line;
    // How long it lasts: what its playing leaves of this, the film rests.
    // None for a scene that is as long as its playing.
    double seconds = 0;
    Where where = Anywhere;
    From from;
    // Nothing yet for a scene whose feature isn't in the app.
    std::function<bool()> play;
};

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
        // No film is made when it is only asked which scenes there are.
        if (path.isEmpty())
            return;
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

    // Unseen: what is done is done, and waited for, but no frame is taken of
    // it, as when a scene is set up from where another left the window.
    // Without the caption and the keys under the window.
    void plain(bool plain) { m_plain = plain; }
    bool isPlain() const { return m_plain; }
    void quiet(bool quiet) {
        m_quiet = quiet;
        // The keys pressed unseen are nothing to show afterwards.
        m_caps.clear();
    }
    bool pointerShown() const { return m_pointerIn.to > 0.5; }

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
        if (m_quiet) {
            QTest::qWait(int(seconds * 1000));
            return;
        }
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

    // What goes on in its own time and takes longer than anyone would
    // watch, such as an agent working: pictures as fast as they can be
    // taken until it is done, shown this many times faster than it was.
    template <typename Done> bool lapse(Done done, double haste, double atMost) {
        QElapsedTimer clock;
        clock.start();
        qint64 written = 0;
        bool over = false;
        while (!over) {
            QCoreApplication::processEvents();
            const QImage shot = capture();
            over = done() || clock.elapsed() > atMost * 1000;
            const qint64 due = std::max<qint64>(1, std::llround(clock.elapsed() / 1000.0 / haste * kRate));
            for (; written < due; ++written)
                write(shot);
        }
        return done();
    }
    // The caption under more than the window: under all that is filmed.
    void under(const QRect &all) { m_under = all; }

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
        if (m_quiet) {
            QTest::qWait(30);
            tick();
            return;
        }
        QTest::qWait(45);
        // The scan in 3D takes longer to draw sharp than a frame lasts by
        // the clock; a frame is only taken once it has.
        if (m_ready && !m_ready()) {
            (void)QTest::qWaitFor(m_ready, 3000);
            // And the desktop has shown it.
            QTest::qWait(70);
        }
        write(capture());
    }
    // What has to be so before a frame is taken, if anything.
    void readyWhen(std::function<bool()> ready) { m_ready = std::move(ready); }
    double seconds() const { return double(m_count) / kRate; }

private:
    // The keys and the last card, in the desktop's own letters.
    QFont font(int size, bool bold) const {
        QFont font("JetBrainsMono Nerd Font");
        font.setStyleHint(QFont::Monospace);
        font.setPixelSize(size);
        font.setBold(bold);
        return font;
    }
    // The caption, in the font the window's own words are in: the system's,
    // which has every script a caption may be written in. The one the film
    // began with, since the app takes another for some languages.
    QFont words(int size, bool bold) const {
        QFont font = m_words;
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
        tick();
        ++m_count;
    }
    void tick() {
        for (Glide *glide : {&m_caption, &m_cardIn, &m_pictureIn, &m_pictureCloser, &m_pointerIn})
            glide->tick();
        ++m_capAge;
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
        if (m_plain || in <= 0.001)
            return;
        const QRect over = m_under.isEmpty() ? m_place : m_under;
        const int below = kFrame.height() - over.bottom();
        const QRect strip(over.left() - 3, over.bottom() + 1 + (below - 58) / 2, over.width() + 6, 58);
        p.fillRect(strip, faded(m_theme->background(), 0.94 * in));
        const QColor ink = m_theme->foreground();
        int left = strip.left() + 22;
        if (m_captionIcon) {
            p.setOpacity(in);
            QIcon(":/omari.svg").paint(&p, QRect(left - 6, strip.top() + 7, 44, 44));
            p.setOpacity(1);
            left += 56;
        }
        // Large enough to read where the film plays small, in a feed, and
        // larger still when it stands alone.
        p.setPen(faded(ink, in));
        p.setFont(words(m_line.isEmpty() ? 36 : 30, true));
        p.drawText(QRect(left, strip.top(), strip.width(), strip.height()), Qt::AlignLeft | Qt::AlignVCenter, m_title);
        left += p.fontMetrics().horizontalAdvance(m_title) + 26;
        p.setPen(faded(ink, in * 0.75));
        p.setFont(words(22, false));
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
    bool m_capsLeave = false, m_captionIcon = false, m_quiet = false;
    Card m_card;
    bool m_plain = false;
    const QFont m_words = QGuiApplication::font();
    QImage m_picture;
    QPointF m_pointer;
    bool m_cross = false;
    std::function<bool()> m_ready;
    QRect m_under;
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
    QCommandLineParser asked;
    asked.addOptions({{"long", "The whole tour, not the short cut."},
                      {"plain", "The app alone: no captions, no keys shown, no card at the end."},
                      {"agent", "A coding agent measuring in a terminal beside the window: tools/film-desktop starts it."},
                      {"scenes", "Only these scenes, in this order.", "a,b,..."},
                      {"list", "Say which scenes there are, and film nothing."}});
    asked.addHelpOption();
    asked.addPositionalArgument("scans", "<T1 with a tumor> <second scan> <monitor> <video.mp4>");
    asked.process(app);
    const QStringList given = asked.positionalArguments();
    if (given.size() != 4 && !asked.isSet("list")) {
        fputs("Usage: omari_film [--long] [--scenes a,b,...] <T1 with a tumor> <second scan> <monitor> <video.mp4>\n", stderr);
        return 1;
    }
    const QString monitor = given.value(2);

    // The monitor, in the desktop's own pixels, and how many of the frame's
    // each of those is.
    QJsonObject screen;
    if (!asked.isSet("list"))
        for (const QJsonValue &value : hyprland("monitors").array())
            if (value.toObject().value("name").toString() == monitor)
                screen = value.toObject();
    if (screen.isEmpty() && !asked.isSet("list")) {
        fprintf(stderr, "No monitor %s\n", qPrintable(monitor));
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
    picker.first = QUrl::fromLocalFile(QFileInfo(given.value(0)).absoluteFilePath());
    picker.second = QUrl::fromLocalFile(QFileInfo(given.value(1)).absoluteFilePath());
    picker.picture = QUrl::fromLocalFile(home.path() + "/picture.png");
    Backend backend(&picker);
    qmlRegisterType<SliceItem>("Omari", 1, 0, "SliceView");
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty("translator", &translator);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("backend", &backend);
    QObject::connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);

    // The desktop alone at first. The caption is where it will be under the
    // window: tools/film-desktop's rule puts the window there.
    Film film(asked.isSet("list") ? QString() : monitor, &theme, given.value(3));
    film.plain(asked.isSet("plain"));
    film.place(QRect(QPoint(std::lround(160 * scale), std::lround(62 * scale)), QSize(960, 600) * scale), scale);
    QQuickWindow *window = nullptr;

    auto wait = [&](auto condition) { return film.until(condition); };
    auto pane = [&](const char *name) { return item(window->contentItem(), name); };
    // The large picture, whichever layout it is in.
    auto large = [&] { return pane(backend.layout() == 1 ? "pane0.view" : "view"); };
    // Where a pixel of the slice a view shows is in the window.
    auto in = [&](QQuickItem *view, double column, double row) {
        QPointF point;
        QMetaObject::invokeMethod(view, "fromImage", Q_RETURN_ARG(QPointF, point), Q_ARG(double, column), Q_ARG(double, row));
        return view->mapToScene(point);
    };
    auto speak = [&](const QByteArray &code) {
        put(home.path() + "/language", code + "\n");
        (void)QTest::qWaitFor([&] { return translator.language() == code; }, 5000);
    };

    // Where the tumor is in sub-PAT03's T1, in voxels: its middle at x 61,
    // y 168, z 196. On the axial slice it fills the box from 42,145 to
    // 80,191, and white matter lies across the midline from it, at 98,156.
    constexpr int kTumor = 197;
    // Where the scan in 3D is cut open: a little lower, through more brain.
    constexpr int kCut = 180;
    film.readyWhen([&] {
        if (!window || backend.layout() != 2)
            return true;
        QQuickItem *solid = pane("solid.view");
        return !solid || solid->property("settled").toBool();
    });
    // Sets where the scan in 3D is seen from, and how, before it shows.
    auto solidFrom = [&](double azimuth, double elevation) {
        if (QQuickItem *solid = pane("solid.view")) {
            QMetaObject::invokeMethod(solid, "resetView");
            QMetaObject::invokeMethod(solid, "lookFrom", Q_ARG(double, azimuth), Q_ARG(double, elevation));
        }
        window->setProperty("cut", true);
        window->setProperty("glass", false);
        window->setProperty("spinning", false);
    };

    // The window comes up, in the desktop's own time, and is found where
    // Hyprland put it.
    auto open = [&](double given) {
        engine.load(QUrl("qrc:/Main.qml"));
        window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
        if (!window)
            return false;
        // Hyprland opens it in its own time.
        film.live(given);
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
            return false;
        }
        film.place(place, scale);
        film.follow(window);
        return true;
    };
    // O opens a scan, and the film goes on when it is read, at this slice.
    auto read = [&](int slice) {
        film.key({"O"}, Qt::Key_O);
        if (!wait([&] { return backend.loaded(); }))
            return false;
        backend.setProperty("slice", slice);
        // Off the slice, so that no voxel is read under a pointer nobody sees.
        film.put(in(pane("view"), -12, 128));
        return true;
    };

    auto unmark = [&] {
        QTest::keyClick(window, Qt::Key_Delete, Qt::ShiftModifier);
        window->setProperty("notice", QString());
        QTest::keyClick(window, Qt::Key_Escape);
    };
    // The tour's three measurements: the tumor, white matter to set against
    // it, and the width of the head.
    auto mark = [&] {
        QQuickItem *view = pane("view");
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
    };

    // Saves what is measured beside the scan, unseen, as Ctrl+S would: a
    // film with no caption has nothing to say of the line that asks for it.
    auto keep = [&] {
        // And while one is being drawn, which no save comes before, the
        // line is not shown for the moment it would be there.
        if (film.isPlain())
            for (QQuickItem *line : window->findChildren<QQuickItem *>(QRegularExpression("unsaved$")))
                line->setOpacity(0);
        film.quiet(true);
        backend.measurements()->save(true);
        QCoreApplication::processEvents();
        film.quiet(false);
    };

    // Makes the window what a scene starts from, unseen, and touches
    // nothing that already is so.
    auto stage = [&](const From &from, bool last) {
        film.quiet(true);
        bool changed = false;
        auto change = [&](bool needed, auto how) {
            if (!needed)
                return;
            how();
            changed = true;
        };
        // The last scene closes the window in whatever language it speaks.
        change(!last && translator.language() != "en", [&] { speak("en"); });
        change(from.marks == 0 && backend.measurements()->count() > 0, unmark);
        change(from.layout >= 0 && backend.layout() != from.layout, [&] { backend.setLayout(from.layout); });
        change(from.layout == 1 && backend.plane() != 0, [&] { backend.setProperty("plane", 0); });
        change(from.second == From::None && (backend.secondLoaded() || backend.secondLoading()), [&] {
            backend.closeSecond();
            window->setProperty("notice", QString());
        });
        if (from.second > From::None) {
            change(!backend.secondLoaded(), [&] {
                backend.openSecond(picker.second);
                wait([&] { return !backend.secondLoading() && backend.secondLoaded(); });
                window->setProperty("notice", QString());
            });
            // As the second scan comes: placed by position, not yet fitted.
            change(backend.fitted(), [&] { backend.toggleFit(); });
            const int mode = from.second == From::Overlaid ? 1 : 0;
            change(backend.compareMode() != mode, [&] { backend.setProperty("compareMode", mode); });
        }
        change(from.slice >= 0 && backend.slice() != from.slice, [&] { backend.setProperty("slice", from.slice); });
        change(from.marks == 1 && backend.measurements()->count() == 0, mark);
        change(from.pointer == 0 && film.pointerShown(), [&] {
            film.vanish();
            // Off the slice, so that no voxel is read under it.
            film.put(in(large(), -12, 128));
        });
        change(from.pointer == 1 && !film.pointerShown(), [&] {
            film.cross(false);
            film.appear(in(large(), 61, 168));
        });
        // What changed is drawn before the next frame is taken.
        if (changed)
            film.hold(0.4);
        if (film.isPlain())
            keep();
        film.quiet(false);
    };

    // What the film says to the agent's terminal, and reads from it.
    const QString socket = qEnvironmentVariable("OMARI_FILM_TMUX");
    auto tmux = [&](const QStringList &what) {
        QProcess asked;
        asked.start("tmux", QStringList{"-L", socket} + what);
        asked.waitForFinished(5000);
        return QString::fromUtf8(asked.readAllStandardOutput());
    };

    // Every scene there is. Which of them a film has, and in what order, is
    // kShort and kLong at the top; this is how each one plays.
    const QList<Scene> scenes = {
        // ---- The short cut ----

        // The desktop for a moment, the window, and a scan in it: no longer
        // than it takes to see where this is, since the 3D view is the hook.
        {"open", "Omari", "An MRI viewer for Omarchy", 1.9, Scene::First, {},
         [&] {
             film.hold(0.3);
             if (!open(0.8))
                 return false;
             film.hold(0.2);
             return read(kTumor);
         }},

        // The app as it is on a desktop, already open with a scan in it, for
        // as long as its name takes to read.
        {"title", "Omari", "An MRI viewer for Omarchy", 1.3, Scene::Anywhere, From().onePlane().at(kCut).alone().unmarked().unpointed(),
         [&] {
             film.hold(1.0);
             return true;
         }},

        // The scan in 3D, seen from behind where the scalp is whole, cut
        // open through the tumor; turned by a drag, then the cut moved by
        // walking the slices.
        {"solid", "Your scan, in 3D.", "", 3.6, Scene::Anywhere, From().onePlane().at(kCut).alone().unmarked().unpointed(),
         [&] {
             solidFrom(250, 32);
             film.key({"4"}, Qt::Key_4, {}, 0.5);
             QQuickItem *solid = pane("solid.view");
             const QPointF middle = solid->mapToScene(QPointF(solid->width() / 2, solid->height() / 2));
             film.cross(false);
             film.appear(middle + QPointF(-70, 30));
             film.hold(0.15);
             film.drag(middle + QPointF(60, 10), 1.3);
             film.vanish();
             // Down through the head: the cut follows the slice.
             for (int i = 0; i < 14; ++i) {
                 backend.step(-3);
                 film.hold(1.0 / kRate);
             }
             for (int i = 0; i < 14; ++i) {
                 backend.step(3);
                 film.hold(1.0 / kRate);
             }
             return true;
         }},

        // The same, for a film whose first frame is the scan in 3D.
        {"solid-open", "Your scan, in 3D.", "", 0, Scene::Anywhere, From().onePlane().at(kCut).alone().unmarked().unpointed(),
         [&] {
             film.quiet(true);
             solidFrom(250, 32);
             // What a drag does there is about to be shown.
             window->setProperty("solidExplained", true);
             // And no line of help that would come and go in the planes after.
             window->setProperty("pointingExplained", true);
             backend.setLayout(2);
             film.hold(0.6);
             film.quiet(false);
             QQuickItem *solid = pane("solid.view");
             const QPointF middle = solid->mapToScene(QPointF(solid->width() / 2, solid->height() / 2));
             film.hold(0.5);
             film.cross(false);
             film.appear(middle + QPointF(-70, 30));
             film.hold(0.15);
             film.drag(middle + QPointF(60, 10), 1.3);
             film.vanish();
             for (int i = 0; i < 14; ++i) {
                 backend.step(-3);
                 film.hold(1.0 / kRate);
             }
             for (int i = 0; i < 14; ++i) {
                 backend.step(3);
                 film.hold(1.0 / kRate);
             }
             return true;
         }},

        // One click inside the tumor, and its volume on all three planes.
        {"volume", "One click. Its volume.", "", 3.6, Scene::Anywhere, From().onePlane().at(kTumor - 1).alone().unmarked(),
         [&] {
             QQuickItem *view = pane("view");
             film.key({"Shift", "G"}, Qt::Key_G, Qt::ShiftModifier, 0.2);
             film.cross(true);
             if (!film.pointerShown())
                 film.appear(in(view, 110, 110));
             film.moveTo(in(view, 61, 168), 0.6);
             film.hold(0.15);
             film.press();
             film.release();
             if (!wait([&] { return backend.measurements()->count() == 1 && !backend.measurements()->property("growing").toBool(); }))
                 return false;
             film.hold(0.9);
             film.vanish();
             // The three planes say how to point in them the first time they
             // show; here that would lie over the head in the scene after.
             window->setProperty("pointingExplained", true);
             film.key({"V"}, Qt::Key_V, {}, 0.3);
             return true;
         }},

        // The same volume inside the head, which is drawn as glass for it.
        // It starts from what "volume" leaves, so it names no marks to clear.
        {"solid-volume", "What you measured, in 3D.", "", 3.4, Scene::Anywhere, From().alone(),
         [&] {
             solidFrom(250, 28);
             film.key({"4"}, Qt::Key_4, {}, 0.4);
             film.key({"X"}, Qt::Key_X, {}, 0.3);
             film.key({"Shift", "X"}, Qt::Key_X, Qt::ShiftModifier, 0.2);
             QQuickItem *solid = pane("solid.view");
             // Round the back of the head, as Space turns it but in the film's
             // own time, and away from the face this scan had removed.
             for (int i = 0; i < 54; ++i) {
                 QMetaObject::invokeMethod(solid, "lookFrom", Q_ARG(double, 250 - (i + 1) * 1.5), Q_ARG(double, 28.0));
                 film.hold(1.0 / kRate);
             }
             return true;
         }},

        {"planes", "Three planes, one point.", "", 4.3, Scene::Anywhere, From().onePlane().at(kTumor).alone().unmarked().unpointed(),
         [&] {
             film.key({"V"}, Qt::Key_V, {}, 0.4);
             auto *axial = pane("pane0.view");
             auto *coronal = pane("pane1.view");
             const int nz = backend.depth();
             film.cross(true);
             film.appear(in(axial, 104, 96));
             film.hold(0.2);
             film.press();
             film.moveTo(in(axial, 98, 170), 0.6);
             film.moveTo(in(axial, 61, 168), 0.6);
             film.release();
             // In a small pane too, which stays where it is.
             film.moveTo(in(coronal, 61, nz - 1 - kTumor), 0.5);
             film.press();
             film.moveTo(in(coronal, 80, nz - 1 - 130), 0.6);
             film.moveTo(in(coronal, 61, nz - 1 - kTumor), 0.6);
             film.release();
             return true;
         }},

        // The same from the three planes already there, and slower in the
        // small pane, where every step is another slice in the large one.
        {"planes-held", "Three planes, one point.", "", 0, Scene::Anywhere, From().threePlanes().at(kTumor).alone().unmarked().unpointed(),
         [&] {
             auto *axial = pane("pane0.view");
             auto *coronal = pane("pane1.view");
             const int nz = backend.depth();
             film.hold(0.2);
             film.cross(true);
             film.appear(in(axial, 104, 96));
             film.hold(0.1);
             film.press();
             film.moveTo(in(axial, 98, 170), 0.6);
             film.moveTo(in(axial, 61, 168), 0.6);
             film.release();
             film.moveTo(in(coronal, 61, nz - 1 - kTumor), 0.4);
             film.press();
             film.moveTo(in(coronal, 72, nz - 1 - 150), 0.7);
             film.moveTo(in(coronal, 61, nz - 1 - kTumor), 0.7);
             film.release();
             film.hold(0.1);
             return true;
         }},

        // Across the tumor, back in the one plane where it is largest.
        {"ruler", "Measure in millimeters.", "", 3.0, Scene::Anywhere, From().threePlanes().at(kTumor).alone(),
         [&] {
             film.key({"V"}, Qt::Key_V, {}, 0.3);
             QQuickItem *view = pane("view");
             if (!film.pointerShown()) {
                 film.cross(false);
                 film.appear(in(view, 100, 120));
             }
             // Closer, about the tumor, where what is measured can be read
             // on a small screen.
             if (film.isPlain()) {
                 const QPointF about = view->mapFromScene(in(view, 70, 160));
                 for (int i = 0; i < 12; ++i) {
                     QMetaObject::invokeMethod(view, "zoomBy", Q_ARG(double, std::pow(1.45, 1.0 / 12)), Q_ARG(double, about.x()), Q_ARG(double, about.y()));
                     film.hold(1.0 / kRate);
                 }
             }
             film.key({"M"}, Qt::Key_M);
             keep();
             film.cross(true);
             // Straight across the tumor where it is widest, from its one
             // edge to the other.
             film.moveTo(in(view, 36.5, 167), 0.5);
             film.drag(in(view, 86, 167), 0.8);
             keep();
             film.moveTo(in(view, 108, 196), 0.4);
             return true;
         }},

        // Side by side, one over the other, and fitted, each for a moment.
        {"compare", "Compare. Overlay. Fit.", "", 5.6, Scene::Anywhere, From().onePlane().at(kTumor).alone().unmarked().unpointed(),
         [&] {
             film.key({"Shift", "O"}, Qt::Key_O, Qt::ShiftModifier);
             if (!wait([&] { return !backend.secondLoading() && backend.secondLoaded(); }))
                 return false;
             film.hold(0.7);
             film.key({"D"}, Qt::Key_D, {}, 0.5);
             for (int i = 0; i < 3; ++i)
                 film.key({",  fainter"}, Qt::Key_Comma, {}, 0.05);
             for (int i = 0; i < 3; ++i)
                 film.key({".  stronger"}, Qt::Key_Period, {}, 0.05);
             film.hold(0.2);
             film.key({"F"}, Qt::Key_F);
             if (!wait([&] { return backend.fitted(); }))
                 return false;
             // Back and forth, since what a fit of a millimeter changes is
             // only seen when the two pictures follow each other.
             film.hold(0.7);
             film.key({"F"}, Qt::Key_F, {}, 0.5);
             film.key({"F"}, Qt::Key_F);
             return wait([&] { return backend.fitted(); });
         }},

        // The same with the fit made once, beside the first, for a film with
        // no caption to say what a second look is for.
        {"compare-once", "Compare. Overlay. Fit.", "", 0, Scene::Anywhere, From().onePlane().at(kTumor).alone().unpointed(),
         [&] {
             // The ruler stays, saved, and its tool is put down.
             film.quiet(true);
             QTest::keyClick(window, Qt::Key_Escape);
             film.quiet(false);
             keep();
             film.hold(0.2);
             film.key({"Shift", "O"}, Qt::Key_O, Qt::ShiftModifier);
             // Unseen while it is read: that takes a few frames here, and
             // the sign of it would be gone before it is made out.
             film.quiet(true);
             const bool read = wait([&] { return !backend.secondLoading() && backend.secondLoaded(); });
             film.hold(0.2);
             film.quiet(false);
             if (!read)
                 return false;
             // Fitted while the two are side by side: the ruler across the
             // tumor in the first is then across it in the second too.
             film.hold(0.9);
             film.key({"F"}, Qt::Key_F);
             if (!wait([&] { return backend.fitted(); }))
                 return false;
             film.hold(1.2);
             film.key({"D"}, Qt::Key_D, {}, 1.4);
             return true;
         }},

        // What is typed is found; nothing is done with it here.
        {"search", "Search every command.", "", 2.7, Scene::Anywhere, From().unpointed(),
         [&] {
             film.key({"F1"}, Qt::Key_F1, {}, 0.6);
             film.type("ruler", 0.1);
             film.hold(0.9);
             film.key({"Esc"}, Qt::Key_Escape, {}, 0.3);
             return true;
         }},

        // A command found by a word of it and run from the sheet, and the
        // one click it is for: the tumor's volume.
        {"find-volume", "Search every command.", "", 0, Scene::Anywhere, From().onePlane().at(kTumor - 1).alone().unmarked().unpointed(),
         [&] {
             keep();
             film.hold(0.3);
             film.key({"F1"}, Qt::Key_F1, {}, 0.5);
             film.type("volume", 0.08);
             film.hold(0.6);
             film.key({"Enter"}, Qt::Key_Return, {}, 0.3);
             if (window->property("tool").toString() != "volume")
                 return false;
             QQuickItem *view = pane("view");
             film.cross(true);
             film.appear(in(view, 110, 110));
             film.moveTo(in(view, 61, 168), 0.5);
             film.hold(0.15);
             film.press();
             film.release();
             if (!wait([&] { return backend.measurements()->count() == 1 && !backend.measurements()->property("growing").toBool(); }))
                 return false;
             keep();
             film.hold(1.0);
             film.vanish();
             return true;
         }},

        // The best of it first, for who watches no further: the tumor's
        // volume, measured unseen, inside the head of glass, turning from
        // the first frame.
        {"glass-open", "What you measured, in 3D.", "", 0, Scene::Anywhere, From().onePlane().at(kCut).alone().unmarked().unpointed(),
         [&] {
             film.quiet(true);
             window->setProperty("solidExplained", true);
             window->setProperty("pointingExplained", true);
             backend.measurements()->grow(0, kTumor - 1, QPointF(61, 168));
             backend.measurements()->growEnd();
             const bool grown = wait([&] { return backend.measurements()->count() == 1 && !backend.measurements()->property("growing").toBool(); });
             window->setProperty("notice", QString());
             solidFrom(250, 28);
             window->setProperty("cut", false);
             window->setProperty("glass", true);
             backend.setLayout(2);
             film.hold(0.8);
             keep();
             if (!grown)
                 return false;
             QQuickItem *solid = pane("solid.view");
             for (int i = 0; i < 66; ++i) {
                 QMetaObject::invokeMethod(solid, "lookFrom", Q_ARG(double, 250 - (i + 1) * 1.5), Q_ARG(double, 28.0));
                 film.hold(1.0 / kRate);
             }
             return true;
         }},

        // The same head solid and cut open, still turning, and the cut
        // taken down through it in one sweep.
        {"solid-cut", "Your scan, in 3D.", "", 0, Scene::Anywhere, From().alone().unpointed(),
         [&] {
             if (backend.layout() != 2)
                 return false;
             QQuickItem *solid = pane("solid.view");
             const double around = solid->property("azimuth").toDouble(), above = solid->property("elevation").toDouble();
             film.quiet(true);
             if (backend.measurements()->count() > 0)
                 unmark();
             backend.setProperty("slice", kCut);
             window->setProperty("glass", false);
             window->setProperty("cut", true);
             film.hold(0.8);
             keep();
             for (int i = 0; i < 56; ++i) {
                 QMetaObject::invokeMethod(solid, "lookFrom", Q_ARG(double, around - (i + 1) * 1.5), Q_ARG(double, above));
                 if (i >= 8 && i < 48)
                     backend.step(-1);
                 film.hold(1.0 / kRate);
             }
             return true;
         }},

        // The volume inside the head, which is glass from the first picture
        // of it: how the scan shows in 3D is set before it is asked for.
        {"glass", "What you measured, in 3D.", "", 0, Scene::Anywhere, From().alone(),
         [&] {
             // The other way round than it was first shown.
             film.quiet(true);
             solidFrom(150, 28);
             // Closer than it was first shown.
             if (QQuickItem *near = pane("solid.view"))
                 QMetaObject::invokeMethod(near, "zoomBy", Q_ARG(double, 1.35));
             window->setProperty("cut", false);
             window->setProperty("glass", true);
             film.quiet(false);
             film.key({"4"}, Qt::Key_4, {}, 0.5);
             QQuickItem *solid = pane("solid.view");
             for (int i = 0; i < 60; ++i) {
                 QMetaObject::invokeMethod(solid, "lookFrom", Q_ARG(double, 150 + (i + 1) * 1.5), Q_ARG(double, 28.0));
                 film.hold(1.0 / kRate);
             }
             return true;
         }},

        // Search and the languages on the one sheet, where every line of it
        // changes: a word typed and found, taken out again, and the whole
        // sheet in a language read from the left and one read from the right.
        {"tongues", "Search every command, in 50 languages.", "", 0, Scene::Anywhere, From().onePlane().alone().unpointed(),
         [&] {
             film.key({"F1"}, Qt::Key_F1, {}, 0.5);
             film.type("ruler", 0.08);
             film.hold(0.7);
             for (int i = 0; i < 5; ++i) {
                 QTest::keyClick(window, Qt::Key_Backspace);
                 film.hold(0.04);
             }
             film.hold(0.2);
             speak("de");
             film.hold(0.8);
             speak("ar");
             film.hold(1.0);
             speak("en");
             film.hold(0.3);
             film.key({"Esc"}, Qt::Key_Escape, {}, 0.2);
             return true;
         }},

        // The three planes, which say the most, in English and then not.
        {"language", "Speaks 50 languages.", "", 2.0, Scene::Anywhere, From().threePlanes().alone().unmarked().unpointed(),
         [&] {
             // Off the slice, so that the words are the app's own and no voxel's.
             film.put(in(pane("pane0.view"), -40, 128));
             film.hold(0.6);
             speak(kTongue);
             return true;
         }},

        {"end", "", "", 3.0, Scene::Last, {},
         [&] {
             // Over the window as it stands: closing it would leave the
             // empty desktop, and its dock, behind the card.
             film.follow(nullptr);
             film.card({"Omari", "github.com/yamz8/omari",
                        "For looking at scans, not for diagnosis.\nScans: BTC_preop, Aerts and Marinazzo, OpenNeuro ds001226 (CC0)", true},
                       12);
             return true;
         }},

        // ---- An agent measuring ----
        // The terminal beside the window is tmux with a coding agent in it,
        // which tools/film-desktop started: what is typed to it goes through
        // tmux, so the keyboard stays with whoever sits at the desktop.

        // The line that asks, a letter at a time, as it was typed.
        {"agent-ask", "Ask your coding agent.", "", 0, Scene::Anywhere, {},
         [&] {
             film.hold(1.0);
             const QString ask = qEnvironmentVariable("OMARI_FILM_ASK", "Measure both kidneys in abdomen.nii.gz and leave them in the viewer for me.");
             QElapsedTimer clock;
             clock.start();
             qsizetype sent = 0;
             film.lapse(
                 [&] {
                     const qsizetype due = std::min<qsizetype>(ask.size(), clock.elapsed() / 38);
                     if (due > sent)
                         tmux({"send-keys", "-t", "film", "-l", ask.mid(sent, due - sent)});
                     sent = due;
                     return sent == ask.size() && clock.elapsed() > ask.size() * 38 + 700;
                 },
                 1, 60);
             tmux({"send-keys", "-t", "film", "Enter"});
             film.live(0.6);
             return true;
         }},

        // The agent at work, faster than it was, and each measurement in
        // the window as it is saved.
        {"agent-work", "It measures. The window follows.", QString("%1× speed").arg(kHaste), 0, Scene::Anywhere, {},
         [&] {
             bool worked = false;
             QElapsedTimer idle;
             const bool done = film.lapse(
                 [&] {
                     const QString pane = tmux({"capture-pane", "-p", "-t", "film"});
                     if (pane.contains("esc to interrupt")) {
                         worked = true;
                         idle.invalidate();
                     } else if (worked && !idle.isValid()) {
                         idle.start();
                     }
                     return worked && idle.isValid() && idle.elapsed() > 2500;
                 },
                 kHaste, 600);
             if (!done || backend.measurements()->count() == 0) {
                 fputs("The agent left no measurement\n", stderr);
                 return false;
             }
             // What it said at the end, for as long as it takes to see it.
             film.hold(1.2);
             return true;
         }},

        // Each of them in turn, on its own slice.
        {"agent-walk", "Step through what it found.", "", 0, Scene::Anywhere, {},
         [&] {
             const int count = std::min(4, backend.measurements()->count());
             for (int i = 0; i < count; ++i)
                 film.key({"N"}, Qt::Key_N, {}, 0.8);
             return true;
         }},

        // And all of them inside the body, seen through, from the front.
        {"agent-glass", "And see it in 3D.", "", 0, Scene::Anywhere, {},
         [&] {
             const double front = qEnvironmentVariable("OMARI_FILM_FRONT", "0").toDouble();
             film.quiet(true);
             solidFrom(front - 35, 14);
             if (QQuickItem *near = pane("solid.view"))
                 QMetaObject::invokeMethod(near, "zoomBy", Q_ARG(double, 1.3));
             window->setProperty("cut", false);
             window->setProperty("glass", true);
             window->setProperty("solidExplained", true);
             film.quiet(false);
             film.key({"4"}, Qt::Key_4, {}, 0.6);
             QQuickItem *solid = pane("solid.view");
             for (int i = 0; i < 100; ++i) {
                 QMetaObject::invokeMethod(solid, "lookFrom", Q_ARG(double, front - 35 + (i + 1) * 0.7), Q_ARG(double, 14.0));
                 film.hold(1.0 / kRate);
             }
             film.hold(0.5);
             return true;
         }},

        {"agent-end", "", "", 3.0, Scene::Last, {},
         [&] {
             film.follow(nullptr);
             film.card({"Omari", "github.com/yamz8/omari",
                        "Measurements, not a diagnosis. The agent is Claude Code, shown faster than it worked.\n"
                        "Scan: T2-weighted Kidney MRI Segmentation, Daniel et al., Zenodo 5153568 (CC BY 4.0)",
                        true},
                       12);
             return true;
         }},

        // ---- The whole tour ----
        // Each of these starts from what the one before it in kLong leaves,
        // and plays as it always has.

        // The desktop alone, saying what is about to open on it, and then
        // nothing open yet, as the app starts.
        {"tour-open", "Omari", "An MRI viewer for Omarchy", 0, Scene::First, {},
         [&] {
             film.hold(0.8);
             if (!open(1.0))
                 return false;
             film.hold(0.6);
             if (!read(138))
                 return false;
             film.hold(0.9);
             return true;
         }},

        {"tour-walk", "Walk through a scan", "NIfTI or DICOM, with the wheel, the arrows, or Space", 0, Scene::Anywhere,
         From().onePlane().at(138).alone().unmarked().unpointed(),
         [&] {
             QQuickItem *view = pane("view");
             film.appear(in(view, 118, 60));
             film.moveTo(in(view, 92, 118), 0.5);
             film.wheel(kTumor - backend.slice(), 2.4);
             film.moveTo(in(view, 61, 168), 0.6);
             film.hold(0.6);
             return true;
         }},

        {"tour-planes", "Three planes, one point", "Point in any of them, and the others follow", 0, Scene::Anywhere,
         From().onePlane().at(kTumor).alone().pointed(),
         [&] {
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
             return true;
         }},

        {"tour-measure", "Measure what you see", "Regions, rulers and angles", 0, Scene::Anywhere,
         From().threePlanes().alone().unmarked().unpointed(),
         [&] {
             backend.setProperty("slice", kTumor);
             film.key({"V"}, Qt::Key_V, {}, 0.3);
             mark();
             film.hold(0.7);
             return true;
         }},

        {"tour-picture", "Save a picture to show someone", "With its measurements and the patient's sides on it", 0, Scene::Anywhere,
         From().onePlane().at(kTumor).alone().marked(),
         [&] {
             film.key({"Shift", "E"}, Qt::Key_E, Qt::ShiftModifier);
             QImage saved;
             if (!wait([&] { return saved.load(picker.picture.toLocalFile()); }))
                 return false;
             // What was said of the save would sit under the picture.
             window->setProperty("notice", QString());
             film.picture(saved);
             film.hold(1.0);
             film.closer({0.45, 0.6}, 24);
             film.hold(1.7);
             film.dropPicture();
             film.hold(0.4);
             return true;
         }},

        // The comparison is shown without the measurements, which this
        // takes away itself as it starts, so it names none to clear.
        {"tour-compare", "Compare two scans", "The same head and slice in another kind of scan", 0, Scene::Anywhere,
         From().onePlane().at(kTumor).alone(),
         [&] {
             unmark();
             // Out of sight until there are two pictures, and then on the first.
             film.vanish();
             film.cross(false);
             film.key({"Shift", "O"}, Qt::Key_O, Qt::ShiftModifier);
             if (!wait([&] { return !backend.secondLoading() && backend.secondLoaded(); }))
                 return false;
             QQuickItem *view = pane("view");
             film.appear(in(view, 100, 104));
             film.hold(0.5);
             film.moveTo(in(view, 61, 168), 0.8);
             film.hold(0.4);
             film.wheel(-14, 0.7);
             film.wheel(14, 0.7);
             film.hold(0.3);
             return true;
         }},

        {"tour-overlay", "Or lay one over the other", "As faint or as strong as you like", 0, Scene::Anywhere,
         From().onePlane().at(kTumor).beside().unmarked().pointed(),
         [&] {
             film.key({"D"}, Qt::Key_D, {}, 0.4);
             film.moveTo(in(pane("view"), 61, 168), 0.5);
             for (int i = 0; i < 4; ++i)
                 film.key({",  fainter"}, Qt::Key_Comma, {}, 0.05);
             film.hold(0.2);
             for (int i = 0; i < 4; ++i)
                 film.key({".  stronger"}, Qt::Key_Period, {}, 0.05);
             film.hold(0.3);
             film.vanish();
             return true;
         }},

        {"tour-fit", "Fit them when the patient moved", "By the pictures, with one key", 0, Scene::Anywhere,
         From().onePlane().at(kTumor).overlaid().unpointed(),
         [&] {
             film.key({"F"}, Qt::Key_F);
             if (!wait([&] { return backend.fitted(); }))
                 return false;
             // Back and forth, since what a fit of a millimeter changes is
             // only seen when the two pictures follow each other.
             film.hold(1.0);
             film.key({"F"}, Qt::Key_F, {}, 0.7);
             film.key({"F"}, Qt::Key_F);
             if (!wait([&] { return backend.fitted(); }))
                 return false;
             film.hold(1.0);
             return true;
         }},

        // The sheet is the menu: what is typed is found, and Enter does it.
        {"tour-shortcuts", "Every command, one key away", "F1 lists them all, and typing finds one", 0, Scene::Anywhere, From().unpointed(),
         [&] {
             film.key({"F1"}, Qt::Key_F1, {}, 1.5);
             film.type("details", 0.12);
             film.hold(0.6);
             film.key({"Enter"}, Qt::Key_Return, {}, 1.8);
             film.key({"Esc"}, Qt::Key_Escape, {}, 0.5);
             return true;
         }},

        {"tour-languages", "Speaks 50 languages", "English", 0, Scene::Anywhere, From().onePlane().unpointed(),
         [&] {
             // The three planes, which say the most, and one scan on them.
             if (backend.secondLoaded())
                 QTest::keyClick(window, Qt::Key_D, Qt::ShiftModifier);
             window->setProperty("notice", QString());
             QTest::keyClick(window, Qt::Key_V);
             // Off the slice, so that the words are the app's own and no voxel's.
             film.put(in(pane("pane0.view"), -40, 128));
             film.hold(0.6);
             const std::pair<const char *, const char *> tongues[] = {{"ja", "日本語"}, {"de", "Deutsch"}, {"hi", "हिन्दी"}, {"ar", "العربية"}};
             for (const auto &[code, name] : tongues) {
                 speak(code);
                 film.line(name);
                 film.hold(0.9);
             }
             speak("en");
             return true;
         }},

        // It closes as it opened, in the desktop's own time, and the last
        // word is over the desktop it lives on.
        {"tour-end", "", "", 0, Scene::Last, {},
         [&] {
             film.follow(nullptr);
             window->close();
             film.live(0.6);
             film.card({"Omari", "github.com/yamz8/omari",
                        "For looking at scans, not for diagnosis.\nScans: BTC_preop, Aerts and Marinazzo, OpenNeuro ds001226 (CC0)", true});
             film.hold(3.2);
             return true;
         }},
    };

    if (asked.isSet("list")) {
        for (const Scene &scene : scenes)
            printf("%-15s %s %s%s\n", qPrintable(scene.name), kShort.contains(scene.name) ? "short" : kLong.contains(scene.name) ? "long " : "     ",
                   qPrintable(scene.caption), scene.play ? "" : "  (not filmed yet)");
        return 0;
    }

    // The scenes asked for, each where it can be.
    const QStringList names = asked.isSet("scenes") ? asked.value("scenes").split(',', Qt::SkipEmptyParts) : asked.isSet("long") ? kLong : asked.isSet("agent") ? kAgent : asked.isSet("plain") ? kPlain : kShort;
    if (asked.isSet("agent") && socket.isEmpty()) {
        fputs("--agent needs the agent's terminal: tools/film-desktop --agent starts it\n", stderr);
        return 1;
    }
    QList<const Scene *> playing;
    for (const QString &name : names) {
        const auto found = std::find_if(scenes.begin(), scenes.end(), [&](const Scene &scene) { return scene.name == name; });
        if (found == scenes.end()) {
            fprintf(stderr, "No scene %s: --list says which there are\n", qPrintable(name));
            return 1;
        }
        if (!found->play)
            fprintf(stderr, "%s isn't filmed yet, and is left out\n", qPrintable(name));
        else
            playing.append(&*found);
    }
    for (qsizetype i = 0; i < playing.size(); ++i) {
        if ((playing[i]->where == Scene::First && i > 0) || (playing[i]->where == Scene::Last && i + 1 < playing.size())) {
            fprintf(stderr, "%s can only be the %s scene of a film\n", qPrintable(playing[i]->name),
                    playing[i]->where == Scene::First ? "first" : "last");
            return 1;
        }
    }
    if (playing.isEmpty()) {
        fputs("No scene to film\n", stderr);
        return 1;
    }

    QStringList took;
    for (const Scene *scene : playing) {
        const double began = film.seconds();
        // A film that doesn't begin with the window opening begins with it
        // open, and the scan read.
        if (!window && scene->where != Scene::First) {
            film.quiet(true);
            bool there = open(1.0) && read(asked.isSet("agent") ? 0 : kTumor);
            // An abdomen is looked at from the front, through its middle, and
            // the caption is under the terminal too.
            if (there && asked.isSet("agent")) {
                backend.setProperty("plane", 1);
                backend.setProperty("slice", backend.property("sliceCount").toInt() / 2);
                window->setProperty("pointingExplained", true);
                QRect all;
                for (const QJsonValue &value : hyprland("clients").array()) {
                    const QJsonObject client = value.toObject();
                    if (!client.value("class").toString().startsWith("omari-film"))
                        continue;
                    const QJsonArray at = client.value("at").toArray(), size = client.value("size").toArray();
                    all |= QRect(std::lround((at[0].toInt() - origin.x()) * scale), std::lround((at[1].toInt() - origin.y()) * scale),
                                 std::lround(size[0].toInt() * scale), std::lround(size[1].toInt() * scale));
                }
                film.under(all);
                film.hold(0.5);
            }
            film.quiet(false);
            if (!there)
                return 1;
        }
        // The first caption is there from the first frame, which is what a
        // feed shows of a film before it plays, with the app's icon before
        // it; the others take the place of the one before them.
        if (film.seconds() == 0)
            film.opening(scene->caption, scene->line);
        else
            film.caption(scene->caption, scene->line);
        if (window)
            stage(scene->from, scene->where == Scene::Last);
        if (!scene->play()) {
            fprintf(stderr, "%s didn't play to its end\n", qPrintable(scene->name));
            return 1;
        }
        const double played = film.seconds() - began;
        // A plain film goes on as soon as a scene has played, but for a
        // breath, and rests a little longer on its last picture.
        film.hold(asked.isSet("plain") ? (scene == playing.last() ? 0.8 : 0.25) : scene->seconds - played);
        took.append(QString("  %1 %2 s from %3 s, %4 s of it played%5")
                        .arg(scene->name, -15)
                        .arg(film.seconds() - began, 5, 'f', 1)
                        .arg(began, 5, 'f', 1)
                        .arg(played, 0, 'f', 1)
                        .arg(scene->seconds > 0 && played > scene->seconds + 0.05
                                 ? QString(", %1 s longer than it was given").arg(played - scene->seconds, 0, 'f', 1)
                                 : QString()));
    }

    fprintf(stderr, "%s\n%.1f s of film\n", qPrintable(took.join('\n')), film.seconds());
    return film.finish() ? 0 : 1;
}
