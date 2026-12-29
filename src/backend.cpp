#include "backend.h"

#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <QtQml>
#include <QtConcurrent>

#include <algorithm>
#include <cmath>
#include <utility>

#include "filepicker.h"
#include "picture.h"
#include "soliditem.h"

Backend::Backend(FilePicker *picker, QObject *parent) : QObject(parent), m_picker(picker) {
    for (int plane = 0; plane < 3; ++plane)
        m_views[plane] = new PlaneView(plane, this);
    m_measurements = new Measurements(this);
    // The window draws the scan in 3D with an item of its own, which is
    // made known here, once, so that whatever opens the window on a backend
    // has it: the app, the tests, and the tools that picture and film it.
    static const int known = qmlRegisterType<SolidItem>("Omari", 1, 0, "SolidView");
    Q_UNUSED(known);
    // Room for a scan opened while one given up on is still being read.
    m_work.setMaxThreadCount(std::max(3, m_work.maxThreadCount()));
    // Finish exports in order, even when the same name is chosen twice.
    m_exports.setMaxThreadCount(1);
    if (!m_picker)
        return;
    connect(m_picker, &FilePicker::openSelected, this, [this](const QUrl &url) {
        startLoading(url.isLocalFile() ? url.toLocalFile() : url.toString(), {}, m_pickerChanges);
        m_pickerChanges.reset();
    });
    connect(m_picker, &FilePicker::secondSelected, this, &Backend::openSecond);
    connect(m_picker, &FilePicker::saveSelected, this, [this](const QUrl &url) {
        const QString path = url.toLocalFile();
        auto *watcher = new QFutureWatcher<bool>(this);
        ++m_pendingExports;
        connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, path] {
            watcher->deleteLater();
            const bool written = watcher->result();
            if (!written)
                m_exportFailed = true;
            reportExport(path, written);
            if (--m_pendingExports == 0)
                emit exportsFinished(!std::exchange(m_exportFailed, false));
        });
        watcher->setFuture(QtConcurrent::run(&m_exports, scan::savePng, std::exchange(m_picture, {}), path));
    });
    connect(m_picker, &FilePicker::saveCancelled, this, [this] { m_picture = {}; });
    connect(m_picker, &FilePicker::failed, this, [this](const QString &message) {
        m_picture = {};
        m_error = "picker";
        m_errorDetail = message;
        emit statusChanged();
    });
}

Backend::~Backend() {
    // The worker only reads, so there is nothing to keep the app alive for:
    // wait for it so that it never outlives the process's statics.
    if (m_watcher)
        m_watcher->waitForFinished();
    if (m_secondWatcher)
        m_secondWatcher->waitForFinished();
    // A fit has nothing to keep either, and stops within milliseconds when
    // told, so quitting never waits on one for long.
    if (m_fitWatcher) {
        m_fitCancel->store(true);
        m_fitWatcher->waitForFinished();
    }
}

void Backend::chooseScan() {
    if (m_picker) {
        m_picture = {};
        m_pickerChanges = m_measurements->changes();
        m_picker->openScan();
    }
}

void Backend::open(const QUrl &url) {
    openPath(url.isLocalFile() ? url.toLocalFile() : url.toString());
}

QVariantList Backend::series() const {
    QVariantList list;
    for (const SeriesInfo &info : m_series) {
        list << QVariantMap{{"id", info.id}, {"number", info.number}, {"description", info.description},
                            {"modality", info.modality}, {"images", info.images}, {"columns", info.columns},
                            {"rows", info.rows}, {"plane", info.plane}, {"part", info.part}};
    }
    return list;
}

int Backend::seriesIndex() const {
    for (int i = 0; i < m_series.size(); ++i)
        if (m_series[i].id == m_seriesId)
            return i;
    return -1;
}

void Backend::chooseSeries(int index) {
    if (index >= 0 && index < m_series.size() && m_series[index].id != m_seriesId)
        openPath(m_path, m_series[index].id);
}

void Backend::openPath(const QString &path, const QString &seriesId) {
    startLoading(path, seriesId, m_measurements->changes());
}

void Backend::startLoading(const QString &path, const QString &seriesId, const Measurements::Changes &approved) {
    if (m_watcher) {
        m_watcher->disconnect(this);
        connect(m_watcher, &QFutureWatcherBase::finished, m_watcher, &QObject::deleteLater);
    }
    m_watcher = new QFutureWatcher<LoadResult>(this);
    connect(m_watcher, &QFutureWatcherBase::finished, this, [this, approved] { finishLoading(approved); });
    // Cleaned, so that a folder given with a trailing slash has a name.
    m_loadingPath = QDir::cleanPath(path);
    m_loading = true;
    m_error.clear();
    m_errorDetail.clear();
    emit statusChanged();
    m_watcher->setFuture(QtConcurrent::run(&m_work, loadScan, path, seriesId));
}

void Backend::finishLoading(const Measurements::Changes &approved) {
    const LoadResult result = m_watcher->result();
    m_watcher->deleteLater();
    m_watcher = nullptr;
    m_loading = false;
    m_error = result.error;
    m_errorDetail = result.detail;
    if (result.volume) {
        const QString queued = m_queuedSecond, queuedSeries = m_queuedSecondSeries;
        // The picker and the read can both outlast another edit. Permission
        // to discard the earlier measurements doesn't cover the new ones.
        // Release the incoming scan while the user decides whether to retry.
        if (const auto changes = m_measurements->changes(); changes && changes != approved) {
            m_queuedSecond = QString();
            m_queuedSecondSeries.clear();
            emit statusChanged();
            emit confirmOpen(m_loadingPath, result.seriesId, queued, queuedSeries);
            return;
        }
        // The second was lined up with the scan that is going.
        const bool compared = bool(m_second);
        dropSecond();
        m_volume = result.volume;
        m_path = m_loadingPath;
        m_fileName = QFileInfo(m_path).fileName();
        m_series = result.series;
        m_seriesId = result.seriesId;
        m_seriesFolder = result.seriesFolder;
        m_time = 0;
        m_plane = scan::firstPlane(*m_volume);
        m_slice[0] = m_volume->nz / 2;
        m_slice[1] = m_volume->ny / 2;
        m_slice[2] = m_volume->nx / 2;
        m_width = m_volume->high - m_volume->low;
        m_level = (m_volume->high + m_volume->low) / 2.0;
        invalidateAll();
        for (PlaneView *view : m_views) {
            emit view->scanChanged();
            emit view->pointChanged();
        }
        emit scanChanged();
        emit pointChanged();
        emit viewChanged();
        if (compared) {
            emit secondChanged();
            emit compareChanged();
        }
        if (!queued.isNull())
            startSecond(queued, queuedSeries);
    } else if (!m_queuedSecond.isNull()) {
        // The new scan couldn't be read, so the second waiting for it is
        // compared with the one that stays.
        const QString queued = m_queuedSecond, queuedSeries = m_queuedSecondSeries;
        m_queuedSecond = QString();
        m_queuedSecondSeries.clear();
        if (m_volume)
            startSecond(queued, queuedSeries);
    }
    emit statusChanged();
}

int Backend::secondSeriesIndex() const {
    if (!m_second || m_secondSeriesId.isEmpty())
        return -1;
    for (int i = 0; i < m_series.size(); ++i)
        if (m_series[i].id == m_secondSeriesId)
            return i;
    return -1;
}

void Backend::chooseSecondScan() {
    if (m_picker && (m_volume || m_loading)) {
        m_picture = {};
        m_picker->openSecondScan();
    }
}

void Backend::openSecond(const QUrl &url) {
    openSecondPath(url.isLocalFile() ? url.toLocalFile() : url.toString());
}

void Backend::chooseSecondSeries(int index) {
    if (index >= 0 && index < m_series.size() && m_volume)
        openSecondPath(m_path, m_series[index].id);
}

void Backend::openSecondPath(const QString &path, const QString &seriesId) {
    if (m_loading) {
        // Compared with the scan on its way, once it is there. A null path
        // means none is waiting, so an empty one is kept as empty.
        m_queuedSecond = path.isNull() ? QString("") : path;
        m_queuedSecondSeries = seriesId;
        emit statusChanged();
        return;
    }
    if (m_volume)
        startSecond(path, seriesId);
}

void Backend::startSecond(const QString &path, const QString &seriesId) {
    if (m_secondWatcher) {
        m_secondWatcher->disconnect(this);
        connect(m_secondWatcher, &QFutureWatcherBase::finished, m_secondWatcher, &QObject::deleteLater);
    }
    m_queuedSecond = QString();
    m_queuedSecondSeries.clear();
    m_secondWatcher = new QFutureWatcher<SecondLoad>(this);
    connect(m_secondWatcher, &QFutureWatcherBase::finished, this, &Backend::finishSecond);
    m_secondLoadingPath = QDir::cleanPath(path);
    m_error.clear();
    m_errorDetail.clear();
    emit statusChanged();
    // The worker holds the first as it was asked against, so that it stays
    // whole even if another replaces it meanwhile.
    m_secondWatcher->setFuture(QtConcurrent::run(&m_work, [path, seriesId, fixed = m_volume] {
        SecondLoad load;
        load.read = loadScan(path, seriesId);
        if (!load.read.volume)
            return load;
        const Volume &moving = *load.read.volume;
        qsizetype covered = 0;
        load.resampled = scan::resample(moving, *fixed, 0, &covered);
        // Only the first volume of a time series is compared, so only it is
        // kept for a fit to move, not the whole series.
        if (moving.nt == 1) {
            load.first = load.read.volume;
        } else {
            auto first = std::make_shared<Volume>(moving);
            first->voxels.resize(qsizetype(moving.nx) * moving.ny * moving.nz);
            first->voxels.squeeze();
            first->nt = 1;
            load.first = first;
        }
        load.centred = !moving.located || !fixed->located;
        // Two scans of different parts of the body would show the second as
        // nothing at all, which says less than saying so.
        if (covered == 0) {
            load.read = scan::failure("apart");
            load.resampled.reset();
        }
        return load;
    }));
}

void Backend::finishSecond() {
    const SecondLoad load = m_secondWatcher->result();
    m_secondWatcher->deleteLater();
    m_secondWatcher = nullptr;
    m_error = load.read.error;
    m_errorDetail = load.read.detail;
    if (load.resampled) {
        const bool fresh = !m_second;
        const Volume &read = *load.read.volume;
        // A fit of the second that is going is no fit of this one.
        dropFit();
        m_second = m_secondPlaced = load.resampled;
        m_secondRead = load.first;
        m_secondName = read.description.isEmpty() ? QFileInfo(m_secondLoadingPath).fileName() : read.description;
        // Only a series of the first's own study is one of `series`.
        m_secondSeriesId = m_secondLoadingPath == m_path ? load.read.seriesId : QString();
        m_secondPath = m_secondLoadingPath;
        m_secondReadSeries = load.read.seriesId;
        m_secondCentred = load.centred;
        // Its own window to start, from the scan as it was read: the part
        // resampling filled in where it doesn't reach would skew it.
        m_secondFirstWidth = m_secondWidth = read.high - read.low;
        m_secondFirstLevel = m_secondLevel = (read.high + read.low) / 2.0;
        if (fresh) {
            m_compare = m_layout == 0 ? SideBySide : Overlay;
            m_hovered = 0;
        }
        invalidateAll();
        emit secondChanged();
        emit compareChanged();
        emit viewChanged();
    }
    emit statusChanged();
}

void Backend::closeSecond() {
    const bool had = bool(m_second);
    const bool waiting = secondLoading();
    dropSecond();
    if (had) {
        invalidateAll();
        emit secondChanged();
        emit compareChanged();
        emit viewChanged();
    }
    if (had || waiting)
        emit statusChanged();
}

void Backend::dropSecond() {
    if (m_secondWatcher) {
        m_secondWatcher->disconnect(this);
        connect(m_secondWatcher, &QFutureWatcherBase::finished, m_secondWatcher, &QObject::deleteLater);
        m_secondWatcher = nullptr;
    }
    m_queuedSecond = QString();
    m_queuedSecondSeries.clear();
    dropFit();
    // Why a fit of it couldn't be found no longer matters.
    if (m_error.startsWith("fit-")) {
        m_error.clear();
        m_errorDetail.clear();
    }
    m_second.reset();
    m_secondPlaced.reset();
    m_secondRead.reset();
    m_secondName.clear();
    m_secondSeriesId.clear();
    m_secondCentred = false;
}

void Backend::toggleFit() {
    if (!m_second || !m_volume || !m_secondRead)
        return;
    if (m_fitWatcher) {
        dropFit();
        emit statusChanged();
        return;
    }
    if (m_secondFitted) {
        showFit(!m_fitShown);
        return;
    }
    // A fit that couldn't be found is said until it is asked for again.
    if (m_error.startsWith("fit-")) {
        m_error.clear();
        m_errorDetail.clear();
    }
    m_fitCancel = std::make_shared<std::atomic_bool>(false);
    m_fitWatcher = new QFutureWatcher<FitJob>(this);
    connect(m_fitWatcher, &QFutureWatcherBase::finished, this, &Backend::finishFit);
    // The worker holds both scans as they were asked about, so that they
    // stay whole if either is replaced meanwhile; what it finds then is
    // dropped unused.
    m_fitWatcher->setFuture(QtConcurrent::run(&m_work, [moving = m_secondRead, fixed = m_volume, cancel = m_fitCancel] {
        FitJob job;
        job.fit = scan::fitRigid(*moving, *fixed, cancel.get());
        if (job.fit.fitted() && !cancel->load())
            job.resampled = scan::resample(*moving, *fixed, 0, nullptr, &job.fit.moved);
        return job;
    }));
    emit statusChanged();
}

void Backend::finishFit() {
    const FitJob job = m_fitWatcher->result();
    m_fitWatcher->deleteLater();
    m_fitWatcher = nullptr;
    m_fitCancel.reset();
    if (job.fit.failure == "cancelled") {
        emit statusChanged();
        return;
    }
    if (!job.fit.fitted() || !job.resampled) {
        // The second stays where the files place it, and the window says
        // why it wasn't moved.
        m_error = "fit-" + job.fit.failure;
        m_errorDetail.clear();
        emit statusChanged();
        return;
    }
    m_fit = job.fit;
    m_secondFitted = job.resampled;
    emit statusChanged();
    showFit(true);
}

bool Backend::dropFit() {
    const bool running = m_fitWatcher != nullptr;
    if (running) {
        m_fitCancel->store(true);
        m_fitWatcher->disconnect(this);
        connect(m_fitWatcher, &QFutureWatcherBase::finished, m_fitWatcher, &QObject::deleteLater);
        m_fitWatcher = nullptr;
        m_fitCancel.reset();
    }
    m_secondFitted.reset();
    m_fit = scan::Fit();
    if (m_fitShown && m_secondPlaced)
        m_second = m_secondPlaced;
    m_fitShown = false;
    return running;
}

void Backend::showFit(bool shown) {
    shown = shown && m_secondFitted;
    if (shown == m_fitShown)
        return;
    m_fitShown = shown;
    m_second = shown ? m_secondFitted : m_secondPlaced;
    // Every region's numbers in the second follow it, through secondChanged.
    invalidateAll();
    emit secondChanged();
    emit viewChanged();
}

void Backend::setCompareMode(int mode) {
    mode = std::clamp(mode, 0, 3);
    // The grid has no room for a second pane beside each plane.
    if (m_layout != 0 && mode == SideBySide)
        mode = Overlay;
    if (mode == m_compare)
        return;
    m_compare = mode;
    invalidateAll();
    emit compareChanged();
    emit viewChanged();
}

void Backend::cycleCompare() {
    if (!m_second)
        return;
    int next = (m_compare + 1) % 4;
    if (m_layout != 0 && next == SideBySide)
        next = Overlay;
    setCompareMode(next);
}

void Backend::setOverlayOpacity(int percent) {
    percent = std::clamp(percent, 0, 100);
    if (percent == m_opacity)
        return;
    m_opacity = percent;
    // Only the overlay mixes the two; the other ways of showing don't change.
    if (m_second && m_compare == Overlay)
        invalidateAll();
    emit compareChanged();
}

void Backend::setOverlayColored(bool colored) {
    if (colored == m_colored)
        return;
    m_colored = colored;
    if (m_second && m_compare == Overlay)
        invalidateAll();
    emit compareChanged();
}

void Backend::setHoveredScan(int scan) {
    scan = std::clamp(scan, 0, 1);
    if (scan == m_hovered)
        return;
    m_hovered = scan;
    emit compareChanged();
}

int Backend::windowScan() const {
    if (!m_second)
        return 0;
    if (m_compare == SecondAlone)
        return 1;
    if (m_compare == SideBySide && m_layout == 0)
        return m_hovered;
    return 0;
}

void Backend::setVolume(int volume) {
    if (!m_volume)
        return;
    volume = std::clamp(volume, 0, m_volume->nt - 1);
    if (volume == m_time)
        return;
    m_time = volume;
    invalidateAll();
    emit viewChanged();
}

QVariantMap Backend::probe(int plane, double column, double row) const {
    const PlaneView *view = planeView(plane);
    if (!m_volume || !view->contains(column, row))
        return {};
    const auto [x, y, z] = view->voxelAt(column, row);
    QVariantMap voxel{{"x", x}, {"y", y}, {"z", z}, {"value", m_volume->at(x, y, z, m_time)},
                      {"column", column}, {"row", row}};
    // The second has no value where it doesn't reach, which is said rather
    // than shown as a number.
    if (m_second) {
        const float second = m_second->at(x, y, z);
        if (std::isnan(second))
            voxel.insert("outsideSecond", true);
        else
            voxel.insert("second", second);
    }
    return voxel;
}

QVariantList Backend::valuesAt(int x, int y, int z) const {
    QVariantList values;
    if (!m_volume || x < 0 || y < 0 || z < 0 || x >= m_volume->nx || y >= m_volume->ny || z >= m_volume->nz)
        return values;
    values.reserve(m_volume->nt);
    for (int t = 0; t < m_volume->nt; ++t)
        values << double(m_volume->at(x, y, z, t));
    return values;
}

void Backend::pointAt(int plane, double column, double row) {
    if (!m_volume)
        return;
    const auto [x, y, z] = planeView(plane)->voxelAt(column, row);
    const int to[3] = {z, y, x};
    moveTo(to);
}

void Backend::moveTo(const int to[3]) {
    const int before = slice();
    bool moved = false;
    for (int plane = 0; plane < 3; ++plane) {
        if (to[plane] == m_slice[plane])
            continue;
        m_slice[plane] = to[plane];
        moved = true;
        // Only a plane whose own slice moved is drawn again; the others
        // only move their crosshair, which costs nothing.
        m_views[plane]->invalidate();
    }
    if (!moved)
        return;
    for (PlaneView *view : m_views)
        emit view->pointChanged();
    emit pointChanged();
    if (slice() != before)
        emit viewChanged();
}

QString Backend::suggestedName(bool annotated) const {
    // Without the extensions a scan's name carries: scan.nii.gz, IM0001.dcm.
    QString base = m_fileName;
    for (const char *ending : {".gz", ".nii", ".dcm", ".ima"})
        if (base.endsWith(ending, Qt::CaseInsensitive))
            base.chop(qstrlen(ending));
    static const char *planes[] = {"axial", "coronal", "sagittal"};
    return QString("%1-%2-%3%4.png").arg(base, planes[m_plane]).arg(slice() + 1, 3, 10, QChar('0'))
        .arg(annotated ? "-measured" : "");
}

void Backend::exportSlice() {
    if (!m_volume || !m_picker)
        return;
    // Playback can advance and the pointer can leave the second pane while
    // the dialog is open. Keep the pixels that go with the suggested name.
    m_picture = scan::squarePixels(*m_volume, m_plane, shownSlice());
    askWhereToSave(false);
}

void Backend::exportPicture(const QImage &picture, const QString &named) {
    if (!m_volume || !m_picker || picture.isNull())
        return;
    m_picture = picture;
    const QString pictures = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    QString name = suggestedName(false);
    // The scan's name, and what the picture is of in place of the slice.
    static const char *planes[] = {"axial", "coronal", "sagittal"};
    name.truncate(name.lastIndexOf(QString("-%1-").arg(planes[m_plane])));
    m_picker->saveImage(QUrl::fromLocalFile((QDir(pictures).exists() ? pictures : QDir::homePath()) + "/" + name + "-" + named + ".png"));
}

void Backend::exportAnnotated(const QVariantList &annotations, const QColor &color, double labelRadius) {
    if (!m_volume || !m_picker)
        return;
    m_picture = drawPicture({shownSlice(), aspect(), annotations, color, labelRadius,
                             {leftEdge(), rightEdge(), topEdge(), bottomEdge()}});
    askWhereToSave(true);
}

void Backend::askWhereToSave(bool annotated) {
    const QString pictures = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    const QString folder = QDir(pictures).exists() ? pictures : QDir::homePath();
    m_picker->saveImage(QUrl::fromLocalFile(folder + "/" + suggestedName(annotated)));
}

QImage Backend::shownSlice() const {
    // Side by side, the pane the keys act on is the one under the pointer.
    return showsSecond(m_plane) && m_hovered == 1 ? active()->secondImage() : active()->image();
}

bool Backend::saveSlice(const QString &path) {
    if (!m_volume)
        return false;
    const bool written = scan::savePng(scan::squarePixels(*m_volume, m_plane, shownSlice()), path);
    reportExport(path, written);
    return written;
}

void Backend::reportExport(const QString &path, bool written) {
    const QString name = QFileInfo(path).fileName();
    if (written) {
        // A successful retry clears a previous save error. Keep errors
        // from other work, including a failed write in this same queue.
        if (m_error == "save" && !m_exportFailed)
            dismissError();
        emit saved(name);
        return;
    }
    m_error = "save";
    m_errorDetail = name;
    emit statusChanged();
}

void Backend::setLayout(int layout) {
    layout = std::clamp(layout, 0, 2);
    if (layout == m_layout)
        return;
    m_layout = layout;
    // The grid has no room for a second pane beside each plane, so the pair
    // shows one over the other there.
    if (m_layout != 0 && m_compare == SideBySide) {
        m_compare = Overlay;
        if (m_second)
            invalidateAll();
    }
    for (PlaneView *view : m_views)
        view->refresh();
    emit layoutChanged();
    emit compareChanged();
}

void Backend::setPlane(int plane) {
    plane = std::clamp(plane, 0, 2);
    if (!m_volume || plane == m_plane)
        return;
    m_plane = plane;
    active()->refresh();
    emit viewChanged();
}

void Backend::setSlice(int slice) {
    if (!m_volume)
        return;
    int to[3] = {m_slice[0], m_slice[1], m_slice[2]};
    to[m_plane] = std::clamp(slice, 0, sliceCount() - 1);
    moveTo(to);
}

void Backend::step(int slices) {
    setSlice(slice() + slices);
}

void Backend::stepPlane(int plane, int slices) {
    if (!m_volume || plane < 0 || plane > 2)
        return;
    int to[3] = {m_slice[0], m_slice[1], m_slice[2]};
    to[plane] = std::clamp(to[plane] + slices, 0, scan::sliceCount(*m_volume, plane) - 1);
    moveTo(to);
}

void Backend::advance() {
    if (m_volume)
        setSlice((slice() + 1) % sliceCount());
}

bool Backend::actsOnSecond(int scan) const {
    return m_second && (scan < 0 ? windowScan() : scan) == 1;
}

void Backend::brighten(double fraction, int scan) {
    if (!m_volume)
        return;
    const bool second = actsOnSecond(scan);
    double &level = second ? m_secondLevel : m_level;
    // Where the lowest value shows white, brighter is the other way.
    const bool inverted = (second ? m_second : m_volume)->inverted;
    level -= (inverted ? -fraction : fraction) * (second ? m_secondWidth : m_width);
    invalidateAll();
    emit viewChanged();
}

void Backend::sharpen(double factor, int scan) {
    if (!m_volume || factor <= 0)
        return;
    const bool second = actsOnSecond(scan);
    // A single spike can dwarf the useful window. Allow a thousandfold
    // increase in contrast from the window each scan opened with.
    const Volume &v = second ? *m_secondRead : *m_volume;
    const double initial = double(v.high) - v.low;
    const double range = double(v.max) - v.min;
    double &width = second ? m_secondWidth : m_width;
    width = std::clamp(width / factor, initial / 1000, range * 4);
    invalidateAll();
    emit viewChanged();
}

void Backend::resetWindow(int scan) {
    if (!m_volume)
        return;
    if (actsOnSecond(scan)) {
        m_secondWidth = m_secondFirstWidth;
        m_secondLevel = m_secondFirstLevel;
    } else {
        m_width = m_volume->high - m_volume->low;
        m_level = (m_volume->high + m_volume->low) / 2.0;
    }
    invalidateAll();
    emit viewChanged();
}

QVariantMap Backend::nextWindow(int scan) {
    if (!m_volume)
        return {};
    const bool second = actsOnSecond(scan);
    const QList<ValueWindow> &windows = (second ? m_second : m_volume)->windows;
    if (windows.isEmpty())
        return {};
    double &width = second ? m_secondWidth : m_width;
    double &level = second ? m_secondLevel : m_level;
    // Which one shows is told by its numbers, so that one changed by hand
    // since counts as none of them.
    int next = 0;
    for (int i = 0; i < windows.size(); ++i)
        if (windows[i].width == width && windows[i].level == level)
            next = i + 1;
    if (next == windows.size()) {
        resetWindow(second ? 1 : 0);
        return {{"file", false}, {"name", QString()}};
    }
    width = windows[next].width;
    level = windows[next].level;
    invalidateAll();
    emit viewChanged();
    return {{"file", true}, {"name", windows[next].name}};
}

QVariantList Backend::sized() const {
    if (!m_volume)
        return {true, true, true};
    return {m_volume->sized[0], m_volume->sized[1], m_volume->sized[2]};
}

void Backend::invalidateAll() {
    for (PlaneView *view : m_views)
        view->invalidate();
}

QVariantList Backend::details() const {
    QVariantList list;
    if (m_volume)
        for (const Detail &detail : m_volume->details)
            list << QVariantMap{{"key", detail.key}, {"value", detail.value}};
    return list;
}

QVariantList Backend::origin() const {
    if (!m_volume)
        return {0.0, 0.0, 0.0};
    return {m_volume->origin[0], m_volume->origin[1], m_volume->origin[2]};
}

void Backend::dismissError() {
    if (m_error.isEmpty())
        return;
    m_error.clear();
    m_errorDetail.clear();
    emit statusChanged();
}
