#include "backend.h"

#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <QtConcurrent>

#include <algorithm>
#include <cmath>

#include "filepicker.h"

Backend::Backend(FilePicker *picker, QObject *parent) : QObject(parent), m_picker(picker) {
    if (!m_picker)
        return;
    connect(m_picker, &FilePicker::openSelected, this, &Backend::open);
    connect(m_picker, &FilePicker::saveSelected, this, [this](const QUrl &url) { saveSlice(url.toLocalFile()); });
    connect(m_picker, &FilePicker::failed, this, [this](const QString &message) {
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
}

void Backend::chooseScan() {
    if (m_picker)
        m_picker->openScan();
}

void Backend::open(const QUrl &url) {
    openPath(url.isLocalFile() ? url.toLocalFile() : url.toString());
}

QVariantList Backend::series() const {
    QVariantList list;
    for (const SeriesInfo &info : m_series) {
        list << QVariantMap{{"id", info.id}, {"number", info.number}, {"description", info.description},
                            {"modality", info.modality}, {"images", info.images}, {"columns", info.columns},
                            {"rows", info.rows}};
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
    if (m_watcher) {
        m_watcher->disconnect(this);
        connect(m_watcher, &QFutureWatcherBase::finished, m_watcher, &QObject::deleteLater);
    }
    m_watcher = new QFutureWatcher<LoadResult>(this);
    connect(m_watcher, &QFutureWatcherBase::finished, this, &Backend::finishLoading);
    // Cleaned, so that a folder given with a trailing slash has a name.
    m_loadingPath = QDir::cleanPath(path);
    m_loading = true;
    m_error.clear();
    m_errorDetail.clear();
    emit statusChanged();
    m_watcher->setFuture(QtConcurrent::run(loadScan, path, seriesId));
}

void Backend::finishLoading() {
    const LoadResult result = m_watcher->result();
    m_watcher->deleteLater();
    m_watcher = nullptr;
    m_loading = false;
    m_error = result.error;
    m_errorDetail = result.detail;
    if (result.volume) {
        m_volume = result.volume;
        m_path = m_loadingPath;
        m_fileName = QFileInfo(m_path).fileName();
        m_series = result.series;
        m_seriesId = result.seriesId;
        m_time = 0;
        m_plane = 0;
        m_slice[0] = m_volume->nz / 2;
        m_slice[1] = m_volume->ny / 2;
        m_slice[2] = m_volume->nx / 2;
        m_width = m_volume->high - m_volume->low;
        m_level = (m_volume->high + m_volume->low) / 2.0;
        render();
        emit scanChanged();
        emit viewChanged();
    }
    emit statusChanged();
}

int Backend::sliceCount() const {
    return m_volume ? scan::sliceCount(*m_volume, m_plane) : 0;
}

double Backend::aspect() const {
    if (!m_volume)
        return 1;
    const QSizeF mm = scan::pixelSize(*m_volume, m_plane);
    return (m_image.width() * mm.width()) / (m_image.height() * mm.height());
}

void Backend::setVolume(int volume) {
    if (!m_volume)
        return;
    volume = std::clamp(volume, 0, m_volume->nt - 1);
    if (volume == m_time)
        return;
    m_time = volume;
    render();
    emit viewChanged();
}

QVariantMap Backend::probe(double column, double row) const {
    if (!m_volume || column < 0 || row < 0 || column >= m_image.width() || row >= m_image.height())
        return {};
    const Volume &v = *m_volume;
    const int u = int(column), w = int(row), at = m_slice[m_plane];
    const int x = m_plane == 2 ? at : u;
    const int y = m_plane == 0 ? w : m_plane == 1 ? at : u;
    const int z = m_plane == 0 ? at : v.nz - 1 - w;
    return {{"x", x}, {"y", y}, {"z", z}, {"value", v.at(x, y, z, m_time)}};
}

double Backend::distance(double column1, double row1, double column2, double row2) const {
    if (!m_volume)
        return 0;
    const QSizeF mm = scan::pixelSize(*m_volume, m_plane);
    return std::hypot((column2 - column1) * mm.width(), (row2 - row1) * mm.height());
}

QString Backend::suggestedName() const {
    // Without the extensions a scan's name carries: scan.nii.gz, IM0001.dcm.
    QString base = m_fileName;
    for (const char *ending : {".gz", ".nii", ".dcm", ".ima"})
        if (base.endsWith(ending, Qt::CaseInsensitive))
            base.chop(qstrlen(ending));
    static const char *planes[] = {"axial", "coronal", "sagittal"};
    return QString("%1-%2-%3.png").arg(base, planes[m_plane]).arg(slice() + 1, 3, 10, QChar('0'));
}

void Backend::exportSlice() {
    if (!m_volume || !m_picker)
        return;
    const QString pictures = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    const QString folder = QDir(pictures).exists() ? pictures : QDir::homePath();
    m_picker->saveImage(QUrl::fromLocalFile(folder + "/" + suggestedName()));
}

bool Backend::saveSlice(const QString &path) {
    if (!m_volume)
        return false;
    const bool written = scan::savePng(scan::squarePixels(*m_volume, m_plane, m_image), path);
    m_error = written ? QString() : "save";
    m_errorDetail = written ? QString() : QFileInfo(path).fileName();
    emit statusChanged();
    if (written)
        emit saved(QFileInfo(path).fileName());
    return written;
}

QString Backend::edge(int side) const {
    if (!m_volume || !m_volume->oriented)
        return {};
    // Radiological convention: the patient's right is on the left of the
    // screen, as if facing them or looking up from their feet.
    static const char *edges[3][4] = {{"R", "L", "A", "P"}, {"R", "L", "S", "I"}, {"A", "P", "S", "I"}};
    return QString::fromLatin1(edges[m_plane][side]);
}

void Backend::setPlane(int plane) {
    plane = std::clamp(plane, 0, 2);
    if (!m_volume || plane == m_plane)
        return;
    m_plane = plane;
    render();
    emit viewChanged();
}

void Backend::setSlice(int slice) {
    if (!m_volume)
        return;
    slice = std::clamp(slice, 0, sliceCount() - 1);
    if (slice == m_slice[m_plane])
        return;
    m_slice[m_plane] = slice;
    render();
    emit viewChanged();
}

void Backend::step(int slices) {
    setSlice(slice() + slices);
}

void Backend::advance() {
    if (m_volume)
        setSlice((slice() + 1) % sliceCount());
}

void Backend::brighten(double fraction) {
    if (!m_volume)
        return;
    m_level -= fraction * m_width;
    render();
    emit viewChanged();
}

void Backend::sharpen(double factor) {
    if (!m_volume || factor <= 0)
        return;
    // Kept within what the data can show: never narrower than a thousandth
    // of its range, never wider than four times it.
    const double range = double(m_volume->max) - m_volume->min;
    m_width = std::clamp(m_width / factor, range / 1000, range * 4);
    render();
    emit viewChanged();
}

void Backend::resetWindow() {
    if (!m_volume)
        return;
    m_width = m_volume->high - m_volume->low;
    m_level = (m_volume->high + m_volume->low) / 2.0;
    render();
    emit viewChanged();
}

void Backend::render() {
    m_image = scan::renderSlice(*m_volume, m_plane, m_slice[m_plane], m_time, m_level, m_width);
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
