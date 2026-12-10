#include "backend.h"

#include <QDir>
#include <QFileInfo>
#include <QtConcurrent>

#include <algorithm>
#include <cmath>

#include "filepicker.h"

Backend::Backend(FilePicker *picker, QObject *parent) : QObject(parent), m_picker(picker) {
    if (!m_picker)
        return;
    connect(m_picker, &FilePicker::openSelected, this, &Backend::open);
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

void Backend::openPath(const QString &path) {
    if (m_watcher) {
        m_watcher->disconnect(this);
        connect(m_watcher, &QFutureWatcherBase::finished, m_watcher, &QObject::deleteLater);
    }
    m_watcher = new QFutureWatcher<LoadResult>(this);
    connect(m_watcher, &QFutureWatcherBase::finished, this, &Backend::finishLoading);
    // Cleaned first, so that a folder given with a trailing slash has a name.
    m_loadingName = QFileInfo(QDir::cleanPath(path)).fileName();
    m_loading = true;
    m_error.clear();
    m_errorDetail.clear();
    emit statusChanged();
    m_watcher->setFuture(QtConcurrent::run(loadScan, path, QString()));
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
        m_fileName = m_loadingName;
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
    if (!m_volume)
        return 0;
    return m_plane == 0 ? m_volume->nz : m_plane == 1 ? m_volume->ny : m_volume->nx;
}

double Backend::aspect() const {
    if (!m_volume)
        return 1;
    const Volume &v = *m_volume;
    switch (m_plane) {
    case 0: return (v.nx * v.sx) / (v.ny * v.sy);
    case 1: return (v.nx * v.sx) / (v.nz * v.sz);
    default: return (v.ny * v.sy) / (v.nz * v.sz);
    }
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
    const Volume &v = *m_volume;
    const int at = m_slice[m_plane];
    const int w = m_plane == 2 ? v.ny : v.nx;
    const int h = m_plane == 0 ? v.ny : v.nz;
    QImage image(w, h, QImage::Format_Grayscale8);
    const double low = m_level - m_width / 2;
    const double scale = 255.0 / m_width;
    for (int row = 0; row < h; ++row) {
        uchar *line = image.scanLine(row);
        for (int column = 0; column < w; ++column) {
            // The head is at the top of a coronal or sagittal slice, so those
            // read the volume from its last z down.
            const float value = m_plane == 0   ? v.at(column, row, at)
                                : m_plane == 1 ? v.at(column, at, v.nz - 1 - row)
                                               : v.at(at, column, v.nz - 1 - row);
            line[column] = uchar(std::clamp((value - low) * scale, 0.0, 255.0));
        }
    }
    m_image = image;
}
