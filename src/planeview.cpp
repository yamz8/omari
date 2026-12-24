#include "planeview.h"

#include <algorithm>
#include <cmath>

#include "backend.h"

PlaneView::PlaneView(int plane, Backend *backend) : QObject(backend), m_plane(plane), m_backend(backend) {}

QSize PlaneView::size() const {
    if (!m_backend->m_volume)
        return {};
    const Volume &v = *m_backend->m_volume;
    // Axial is x across and y down; coronal x across and z up; sagittal y
    // across and z up, as scan::renderSlice draws them.
    switch (m_plane) {
    case 0: return {v.nx, v.ny};
    case 1: return {v.nx, v.nz};
    default: return {v.ny, v.nz};
    }
}

QSizeF PlaneView::pixelSize() const {
    return m_backend->m_volume ? scan::pixelSize(*m_backend->m_volume, m_plane) : QSizeF(1, 1);
}

double PlaneView::aspect() const {
    const QSize pixels = size();
    if (pixels.isEmpty())
        return 1;
    const QSizeF mm = pixelSize();
    return (pixels.width() * mm.width()) / (pixels.height() * mm.height());
}

QRectF PlaneView::content() const {
    const QSize pixels = size();
    if (pixels.isEmpty())
        return QRectF(0, 0, 1, 1);
    const Volume &v = *m_backend->m_volume;
    // Across and down as size() has them; z runs up the picture.
    const int across = m_plane == 2 ? 1 : 0;
    const double left = v.content[across][0], right = v.content[across][1] + 1;
    double top = v.content[1][0], bottom = v.content[1][1] + 1;
    if (m_plane != 0) {
        top = v.nz - 1 - v.content[2][1];
        bottom = v.nz - v.content[2][0];
    }
    return QRectF(QPointF(left / pixels.width(), top / pixels.height()),
                  QPointF(right / pixels.width(), bottom / pixels.height()));
}

int PlaneView::sliceCount() const {
    return m_backend->m_volume ? scan::sliceCount(*m_backend->m_volume, m_plane) : 0;
}

int PlaneView::slice() const {
    return m_backend->m_slice[m_plane];
}

bool PlaneView::contains(double column, double row) const {
    const QSize pixels = size();
    return column >= 0 && row >= 0 && column < pixels.width() && row < pixels.height();
}

std::array<int, 3> PlaneView::voxelAt(double column, double row) const {
    const QSize pixels = size();
    if (pixels.isEmpty())
        return {0, 0, 0};
    const int u = std::clamp(int(std::floor(column)), 0, pixels.width() - 1);
    const int w = std::clamp(int(std::floor(row)), 0, pixels.height() - 1);
    const int *at = m_backend->m_slice;
    const int nz = m_backend->m_volume->nz;
    switch (m_plane) {
    case 0: return {u, w, at[0]};
    case 1: return {u, at[1], nz - 1 - w};
    default: return {at[2], u, nz - 1 - w};
    }
}

QPointF PlaneView::crosshair() const {
    if (!m_backend->m_volume)
        return {};
    // m_slice holds the point as the slice of each plane: z, y and x.
    const int *at = m_backend->m_slice;
    const int row = m_backend->m_volume->nz - 1 - at[0];
    switch (m_plane) {
    case 0: return {at[2] + 0.5, at[1] + 0.5};
    case 1: return {at[2] + 0.5, row + 0.5};
    default: return {at[1] + 0.5, row + 0.5};
    }
}

QString PlaneView::edge(int side) const {
    if (!m_backend->m_volume || !m_backend->m_volume->oriented)
        return {};
    // Radiological convention: the patient's right is on the left of the
    // screen, as if facing them or looking up from their feet.
    static const char *edges[3][4] = {{"R", "L", "A", "P"}, {"R", "L", "S", "I"}, {"A", "P", "S", "I"}};
    return QString::fromLatin1(edges[m_plane][side]);
}

void PlaneView::invalidate() {
    m_stale = true;
    m_secondStale = true;
    refresh();
}

void PlaneView::refresh() {
    const Backend &b = *m_backend;
    if (!b.m_volume)
        return;
    const int slice = b.m_slice[m_plane];
    if (m_stale && b.shows(m_plane)) {
        // The second is on the first's grid, so the same slice of it is the
        // same place in the patient; it has one volume.
        switch (b.showing()) {
        case Backend::Overlay:
            m_image = scan::overlay(scan::renderSlice(*b.m_volume, m_plane, slice, b.m_time, b.m_level, b.m_width),
                                    *b.m_second, m_plane, slice, b.m_secondLevel, b.m_secondWidth, b.m_opacity / 100.0,
                                    b.m_colored);
            break;
        case Backend::SecondAlone:
            m_image = scan::renderSlice(*b.m_second, m_plane, slice, 0, b.m_secondLevel, b.m_secondWidth);
            break;
        default:
            m_image = scan::renderSlice(*b.m_volume, m_plane, slice, b.m_time, b.m_level, b.m_width);
        }
        m_stale = false;
        emit imageChanged();
    }
    if (m_secondStale && b.showsSecond(m_plane)) {
        m_secondImage = scan::renderSlice(*b.m_second, m_plane, slice, 0, b.m_secondLevel, b.m_secondWidth);
        m_secondStale = false;
        emit secondImageChanged();
    }
}
