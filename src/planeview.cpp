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
    refresh();
}

void PlaneView::refresh() {
    if (!m_stale || !m_backend->m_volume || !m_backend->shows(m_plane))
        return;
    const Backend &b = *m_backend;
    m_image = scan::renderSlice(*b.m_volume, m_plane, b.m_slice[m_plane], b.m_time, b.m_level, b.m_width);
    m_stale = false;
    emit imageChanged();
}
