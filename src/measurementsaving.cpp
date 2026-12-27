// Keeping the measurements of a scan beside it: read when it opens, written
// when the user saves, and compared with what was saved to say whether
// anything would be lost.

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

#include "backend.h"
#include "measurements.h"

QList<sidecar::Entry> Measurements::entries() const {
    QList<sidecar::Entry> out;
    for (int i = 0; i < m_list.size(); ++i) {
        // An angle still being drawn isn't a measurement yet.
        if (i == m_unfinished)
            continue;
        const Measurement &m = m_list[i];
        sidecar::Entry e{int(m.kind), m.plane, m.slice, m.points};
        if (m.kind == Kind::Volume) {
            std::copy_n(m.seed, 3, e.seed);
            e.time = m.grownIn;
            e.tolerance = m.tolerance;
            // One still awaited is as the file has it.
            e.voxels = m.awaited ? m.savedVoxels : qint64(m.grown->count);
            e.shape = m.awaited ? m.savedShape : m.grown->shape;
        }
        out << e;
    }
    return out;
}

Measurements::Changes Measurements::changes() const {
    const auto current = entries();
    if (!m_backend->m_volume || current == m_saved)
        return std::nullopt;
    return current;
}

void Measurements::reload() {
    dropGrowing();
    dropSaved();
    // The regions that were said are the last scan's.
    const bool masked = !m_masked.isEmpty();
    m_masked.clear();
    m_list.clear();
    m_undo.clear();
    m_redo.clear();
    m_changing = false;
    m_selected = m_unfinished = -1;
    m_time = m_backend->volume();
    m_saved.clear();
    m_problem.clear();
    m_skipped = 0;
    m_unfitted = false;
    m_file.clear();
    if (m_backend->m_volume) {
        m_file = sidecar::pathFor(m_backend->m_path, m_backend->m_seriesFolder, m_backend->m_seriesId);
        const sidecar::Read read = sidecar::read(m_file, sidecar::gridOf(*m_backend->m_volume));
        m_problem = read.error;
        m_skipped = read.skipped;
        for (const sidecar::Entry &e : read.entries) {
            Measurement m;
            m.kind = Kind(e.kind);
            m.plane = e.plane;
            m.slice = e.slice;
            m.points = e.points;
            std::copy_n(e.seed, 3, m.seed);
            m.grownIn = e.time;
            m.tolerance = e.tolerance;
            // Worked out from the scan, never taken from the file. A
            // volume's region takes too long to make the window wait for:
            // it is in the list at once, as the file has it, and is grown
            // behind the window.
            if (m.kind == Kind::Volume) {
                m.awaited = ++m_lastAwaited;
                m.grown = nothingGrown();
                m.savedVoxels = e.voxels;
                m.savedShape = e.shape;
            }
            compute(m);
            m_list << m;
        }
        // What was read is what is saved, so it starts saved. A file read in
        // part keeps what it couldn't read until it is replaced on purpose.
        m_saved = read.entries;
    }
    emit changed();
    // The last scan's volumes are gone, whatever this one has.
    if (masked)
        emit grownChanged();
    growSaved();
    if (m_backend->m_volume)
        emit opened(int(m_list.size()), m_problem, m_skipped);
}

QString Measurements::save(bool replace) {
    if (!m_backend->m_volume || m_file.isEmpty())
        return "nothing";
    if (guarded() && !replace)
        return "guarded";
    endPress();
    const QList<sidecar::Entry> list = entries();
    const QFileInfo target(m_file);
    auto fail = [&] {
        m_backend->m_error = "save-measurements";
        m_backend->m_errorDetail = QDir::toNativeSeparators(target.absolutePath());
        emit m_backend->statusChanged();
        return QString("failed");
    };

    // QSaveFile follows a symlink, which could point back to the scan.
    if (target.isSymLink())
        return fail();

    QString outcome = "saved";
    if (list.isEmpty()) {
        // None left: the file goes, rather than keeping an empty list about.
        if (target.exists()) {
            if (!QFile::remove(m_file))
                return fail();
            outcome = "removed";
        } else {
            outcome = "nothing";
        }
    } else {
        // The reader limits the number of measurements and volumes, and
        // how far off a slice a point can lie. Keep the last good file if
        // opening this one again would lose any of the user's work.
        const auto grid = sidecar::gridOf(*m_backend->m_volume);
        const QByteArray bytes = sidecar::format(list, grid);
        if (!sidecar::parse(bytes, grid).error.isEmpty())
            return fail();

        // Whole or not at all: where no temporary file can be written beside
        // it, fail rather than write over the old one in place.
        QSaveFile file(m_file);
        file.setDirectWriteFallback(false);
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
            return fail();
    }
    m_saved = list;
    m_problem.clear();
    m_skipped = 0;
    m_unfitted = false;
    if (m_backend->m_error == "save-measurements") {
        m_backend->m_error.clear();
        m_backend->m_errorDetail.clear();
        emit m_backend->statusChanged();
    }
    emit changed();
    return outcome;
}
