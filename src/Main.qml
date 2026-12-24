import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import Omari
import "stage.js" as Stage

ApplicationWindow {
    id: win
    width: 960
    height: 720
    minimumWidth: 720
    minimumHeight: 600
    visible: true
    title: backend.loaded ? backend.fileName + " — Omari" : "Omari"
    color: theme.background

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    // Whether the slices are being played through, like a film.
    property bool playing: false
    readonly property var planes: [qsTr("Axial"), qsTr("Coronal"), qsTr("Sagittal")]
    // What a left drag draws, rather than changing brightness and contrast
    // or pointing: "ruler", "angle", "region", or "" for nothing. What it
    // draws is kept in backend.measurements.
    property string tool: ""
    // What is under the pointer: a map from backend.probe, empty off the slice.
    property var probed: ({})
    // What was just saved, shown for a few seconds.
    property string notice: ""
    // Whether the three planes draw the crosshair through the shared point.
    property bool crosshair: true
    // Set once the user has answered for the measurements, so that the
    // window closes without asking again.
    property bool leaving: false
    // Why the measurements saved beside the scan couldn't be read, if they
    // couldn't.
    readonly property string fileProblem: win.fileProblemText(backend.measurements.problem, backend.measurements.skipped, translator.language)
    // The pane the keys act on: the single one, or the active plane's in the
    // grid.
    readonly property PlanePane activePane: backend.layout === 1 && panes.count === 3 ? panes.itemAt(backend.plane) as PlanePane : single
    // Which scan the picture shows, and so whose numbers a region's label
    // gives: the second when it shows alone, otherwise the first (beside it,
    // the second's own pane gives the second's).
    readonly property int shownScan: backend.secondLoaded && backend.compareMode === 2 ? 1 : 0
    // The measurements on the slices that show, briefly, and the selected
    // one in full, for the lines beside the picture.
    readonly property string measuredLine: {
        const all = backend.measurements.items
        const here = all.filter(m => win.showing(m))
        const elsewhere = all.length - here.length
        const others = elsewhere > 0 ? qsTr("%Ln on other slices", "", elsewhere) : ""
        if (here.length === 0)
            return others
        const listed = qsTr("Measured here: %1").arg(here.map(m => Stage.item(win.plate(m, win.shownScan).brief, win.rightToLeft)).join(" · "))
        return others !== "" ? listed + " · " + others : listed
    }
    // Whether the selected measurement is on the slice that shows.
    readonly property bool selectionShows: backend.measurements.current.plane === backend.plane && backend.measurements.current.slice === backend.slice
    readonly property var selectionLines: {
        const m = backend.measurements.current
        if (m.kind === undefined)
            return []
        const where = win.showing(m) ? "" : " · " + qsTr("%1, slice %2").arg(win.planes[m.plane]).arg(win.number(m.slice + 1, 0))
        if (m.kind === "ruler")
            return [qsTr("Ruler %1").arg(win.plate(m, 0).brief) + where]
        if (m.kind === "angle")
            return [qsTr("Angle %1").arg(win.plate(m, 0).brief) + where]
        if (m.second === undefined)
            return [qsTr("Region · Mean %1 · SD %2").arg(win.value(m.mean)).arg(win.value(m.sd)) + where,
                    qsTr("Range %1–%2").arg(win.value(m.min)).arg(win.value(m.max)) + " · " + win.area(m.area, m.millimeters) + " · " + qsTr("%Ln voxels", "", m.count)]
        // With a second scan the outline is over the same place in both, so
        // each scan's numbers get a line, named as the window lines name them.
        return [qsTr("Region · %1").arg(win.area(m.area, m.millimeters)) + where,
                win.regionLine(qsTr("First scan: mean %1 · SD %2"), m),
                m.second.count > 0 ? win.regionLine(qsTr("Second scan: mean %1 · SD %2"), m.second)
                                   : qsTr("Second scan: doesn't reach the region")]
    }
    // The same two for the corner of a single slice, without what the labels
    // on it say already: the selected one's label is always there in full.
    // The panel beside the three planes, with small labels and more room of
    // its own, says it all.
    readonly property string cornerMeasured: {
        const elsewhere = backend.measurements.items.filter(m => !win.showing(m)).length
        return elsewhere > 0 ? qsTr("%Ln on other slices", "", elsewhere) : ""
    }
    readonly property var cornerSelection: {
        const m = backend.measurements.current
        // With a second scan only these lines name each scan's numbers.
        if (m.kind === undefined || !win.showing(m) || (m.kind === "region" && m.second !== undefined))
            return win.selectionLines
        return m.kind === "region" && m.count > 0 ? [qsTr("Range %1–%2").arg(win.value(m.min)).arg(win.value(m.max))] : []
    }
    // One scan's numbers for a region, in the pattern that names the scan.
    function regionLine(pattern, stats) {
        return pattern.arg(win.value(stats.mean)).arg(win.value(stats.sd))
               + " · " + qsTr("Range %1–%2").arg(win.value(stats.min)).arg(win.value(stats.max))
               + " · " + qsTr("%Ln voxels", "", stats.count)
    }

    // Picks the tool a drag draws with, or none. An angle still waiting for
    // its second arm is dropped.
    function chooseTool(name) {
        if (backend.measurements.unfinished >= 0)
            backend.measurements.cancel()
        win.tool = name
    }
    function toggleTool(name) {
        win.chooseTool(win.tool === name ? "" : name)
    }

    // Whether a measurement is on a slice that shows: any of the three in
    // the grid, the active plane's alone.
    function showing(m) {
        return backend.layout === 1 ? m.slice === backend.planes[m.plane].slice
                                    : m.plane === backend.plane && m.slice === backend.slice
    }

    // A value of the scan, with the decimals its size calls for: none for
    // the hundreds of a typical MRI, more for a scan scaled from 0 to 1.
    function value(v) {
        const size = Math.abs(v)
        return win.number(v, Number.isInteger(v) || size >= 100 ? 0 : size >= 10 ? 1 : 2)
    }
    // An area, in square centimeters once it is a square centimeter; in
    // pixels where the file doesn't say how large one is.
    function area(mm2, millimeters) {
        if (!millimeters)
            return qsTr("%1 px²").arg(win.number(mm2, mm2 < 10 ? 1 : 0))
        return mm2 >= 100 ? qsTr("%1 cm²").arg(win.number(mm2 / 100, 1)) : qsTr("%1 mm²").arg(win.number(mm2, mm2 < 10 ? 1 : 0))
    }
    // What a measurement's label on the slice says: its lines, and a brief
    // one for when there isn't room for them. A region's numbers are those of
    // `scan`, 0 the first and 1 the second; a ruler or an angle is only
    // geometry, the same over either.
    function plate(m, scan) {
        if (m.kind === "ruler") {
            const length = (m.millimeters ? qsTr("%1 mm") : qsTr("%1 px")).arg(win.number(m.length, 1))
            return { label: [length], brief: length }
        }
        if (m.kind === "angle") {
            const degrees = qsTr("%1°").arg(win.number(m.degrees, 1))
            return { label: [degrees], brief: degrees }
        }
        const stats = scan === 1 && m.second !== undefined ? m.second : m
        const size = win.area(m.area, m.millimeters) + " · " + qsTr("%Ln voxels", "", stats.count)
        if (stats.count === 0)
            return { label: [Stage.line(size, win.rightToLeft)], brief: win.area(m.area, m.millimeters) }
        return {
            label: [Stage.line(qsTr("Mean %1 · SD %2").arg(win.value(stats.mean)).arg(win.value(stats.sd)), win.rightToLeft), Stage.line(size, win.rightToLeft)],
            brief: qsTr("Mean %1").arg(win.value(stats.mean))
        }
    }
    // The measurements a pane draws on the slice it shows, with their labels
    // in the numbers of the scan it shows.
    function annotationsOn(plane, slice, scan) {
        return backend.measurements.items.filter(m => m.plane === plane && m.slice === slice)
                                         .map(m => Object.assign(win.plate(m, scan), m))
    }

    // Saves the slice with its measurements and the patient's sides on it, in
    // the numbers of the scan the pane under the keys shows.
    function exportAnnotated() {
        const scan = win.shownScan === 1 || (backend.secondLoaded && backend.compareMode === 0 && backend.layout === 0 && backend.hoveredScan === 1) ? 1 : 0
        backend.exportAnnotated(win.annotationsOn(backend.plane, backend.slice, scan), Stage.lifted(theme.accent), Math.min(4, theme.radius))
    }
    // Goes to the next range of values the file asks for, and says which.
    function nextWindow(scan) {
        const shown = backend.nextWindow(scan)
        if (shown.file === undefined)
            win.tell(qsTr("The file asks for no brightness and contrast of its own"))
        else if (!shown.file)
            win.tell(qsTr("Brightness and contrast that show most of the scan"))
        else
            win.tell(shown.name !== "" ? qsTr("The file's own brightness and contrast: %1").arg(shown.name)
                                       : qsTr("The file's own brightness and contrast"))
    }

    // Does what would replace or drop the measurements once they are saved,
    // or the user has said to go ahead without; asks first only when some
    // aren't saved.
    function whenSaved(action) {
        if (!backend.measurements.unsaved) {
            action()
            return
        }
        unsavedQuestion.action = action
        unsavedQuestion.open()
    }
    // Saves the measurements beside the scan, and then does `then`, if
    // given, unless saving failed. A file that couldn't be read is only
    // replaced once the user says so.
    function saveMeasurements(then) {
        if (backend.measurements.guarded) {
            replaceQuestion.action = then
            replaceQuestion.open()
            return
        }
        win.afterSave(backend.measurements.save(false), then)
    }
    function afterSave(outcome, then) {
        const name = backend.measurements.file.substring(backend.measurements.file.lastIndexOf("/") + 1)
        const saved = backend.measurements.count - (backend.measurements.unfinished >= 0 ? 1 : 0)
        if (outcome === "saved")
            win.tell(qsTr("Saved %Ln measurements in %1", "", saved).arg(name))
        else if (outcome === "removed")
            win.tell(qsTr("Removed the saved measurements"))
        else if (outcome === "nothing")
            win.tell(qsTr("No measurements to save"))
        // A save that failed says why, and nothing goes ahead.
        if (outcome !== "failed" && outcome !== "guarded" && then)
            then()
    }
    function fileProblemText(code, skipped, language) {
        switch (code) {
        case "": return ""
        case "unreadable": return qsTr("The saved measurements can't be read.")
        case "too-large": return qsTr("The saved measurements file is too large to read.")
        case "version": return qsTr("The saved measurements are from a newer Omari.")
        case "grid": return qsTr("The saved measurements are of a scan with another grid.")
        case "partial": return qsTr("%Ln saved measurements don't fit this scan and aren't shown.", "", skipped)
        default: return qsTr("The saved measurements file is damaged.")
        }
    }

    // Says something for a few seconds, in the place a save is announced.
    function tell(text) {
        win.notice = text
        noticeTimer.restart()
    }

    // A series' name: its description, or its number when it has none,
    // and for a part of a series cut in parts, which part it is.
    function seriesName(series) {
        const parts = [series.description !== "" ? series.description : qsTr("Series %1").arg(win.number(series.number, 0))]
        if (series.plane !== undefined && series.plane >= 0)
            parts.push(win.planes[series.plane])
        if (series.part !== undefined && series.part > 0)
            parts.push(qsTr("Part %1").arg(win.number(series.part, 0)))
        return parts.join(" · ")
    }

    // A number in the user's language, with as many decimals as it needs.
    function number(value, decimals) {
        // Read so that whatever shows the number follows a switch of language.
        void translator.language
        return Number(value).toLocaleString(Qt.locale(), 'f', decimals)
    }

    // The backend says why an open failed as a code, so that the sentence
    // follows the language.
    function errorText(code, detail, language) {
        switch (code) {
        case "": return ""
        case "missing": return qsTr("Can't read %1.").arg(detail)
        case "compressed": return qsTr("This DICOM file is compressed with %1, which Omari can't read yet.").arg(detail)
        case "color": return qsTr("This DICOM file holds a color image, not a scan.")
        case "unsupported": return qsTr("Omari can't read %1 files yet.").arg(detail)
        case "truncated": return qsTr("The scan is cut short or damaged.")
        case "too-large": return qsTr("The scan is too large for this computer's memory, or damaged.")
        case "empty-folder": return qsTr("No DICOM images were found in %1.").arg(detail)
        case "ffmpeg": return qsTr("Reading %1 images needs ffmpeg, which isn't installed.").arg(detail)
        case "save": return qsTr("Couldn't save %1.").arg(detail)
        case "save-measurements": return qsTr("Couldn't save the measurements in %1. They are still here.").arg(detail)
        case "apart": return qsTr("These scans don't overlap: the second lies wholly outside the first.")
        case "fit-flat": return qsTr("Couldn't fit the second scan: one of the two is blank. It stays placed by position.")
        case "fit-overlap": return qsTr("Couldn't fit the second scan: too little of the two overlaps. It stays placed by position.")
        case "fit-bounds": return qsTr("Couldn't fit the second scan: no good fit within 50 mm and 30°. It stays placed by position.")
        case "fit-unrelated": return qsTr("Couldn't fit the second scan: the two pictures share too little. It stays placed by position.")
        case "fit-no-gain": return qsTr("The second scan already lines up: nothing fits better than its position.")
        case "picker": return detail
        default: return qsTr("That isn't a NIfTI or DICOM scan.")
        }
    }

    Connections {
        target: backend
        function onScanChanged() {
            win.playing = false
            win.probed = ({})
            single.resetZoom()
            second.resetZoom()
            for (let i = 0; i < panes.count; ++i)
                (panes.itemAt(i) as PlanePane).resetZoom()
        }
        function onSaved(fileName) {
            win.tell(qsTr("Saved %1").arg(fileName))
        }
        // What the pointer last read gave the second scan's value, or should
        // have; it reads again once the pointer moves.
        function onSecondChanged() {
            win.probed = ({})
        }
    }
    // What was saved beside the scan is said as it opens.
    Connections {
        target: backend.measurements
        function onOpened(count, problem, skipped) {
            if (problem !== "")
                win.tell(win.fileProblemText(problem, skipped, translator.language))
            else if (count > 0)
                win.tell(qsTr("Showing %Ln saved measurements", "", count))
        }
    }

    // Closing the window, by Q or by the desktop, asks first when there are
    // measurements that aren't saved.
    onClosing: close => {
        if (win.leaving || !backend.measurements.unsaved)
            return
        close.accepted = false
        win.whenSaved(() => {
            win.leaving = true
            win.close()
        })
    }

    Timer { id: noticeTimer; interval: 4000; onTriggered: win.notice = "" }

    // Playing stops while the window is in the background.
    Timer {
        interval: 80
        repeat: true
        running: win.playing && win.active && backend.loaded
        onTriggered: backend.advance()
    }

    // A modal popup takes the window's shortcuts away while it is open, so
    // these only ever act on the scan.
    readonly property bool viewing: backend.loaded

    Shortcut { sequence: "?"; onActivated: help.open() }
    Shortcut { sequence: "Q"; onActivated: win.close() }
    Shortcut { sequence: "O"; onActivated: win.whenSaved(() => backend.chooseScan()) }
    Shortcut { sequence: "Ctrl+S"; enabled: win.viewing; onActivated: win.saveMeasurements(null) }
    Shortcut {
        sequence: "Space"
        onActivated: backend.loaded ? win.playing = !win.playing : backend.chooseScan()
    }
    Shortcut { sequence: "1"; enabled: win.viewing; onActivated: backend.plane = 0 }
    Shortcut { sequence: "2"; enabled: win.viewing; onActivated: backend.plane = 1 }
    Shortcut { sequence: "3"; enabled: win.viewing; onActivated: backend.plane = 2 }
    Shortcut { sequence: "Tab"; enabled: win.viewing; onActivated: backend.plane = (backend.plane + 1) % 3 }
    Shortcut { sequences: ["Up", "K"]; enabled: win.viewing; onActivated: backend.step(1) }
    Shortcut { sequences: ["Down", "J"]; enabled: win.viewing; onActivated: backend.step(-1) }
    Shortcut { sequence: "PgUp"; enabled: win.viewing; onActivated: backend.step(10) }
    Shortcut { sequence: "PgDown"; enabled: win.viewing; onActivated: backend.step(-10) }
    Shortcut { sequence: "Home"; enabled: win.viewing; onActivated: backend.slice = 0 }
    Shortcut { sequence: "End"; enabled: win.viewing; onActivated: backend.slice = backend.sliceCount - 1 }
    Shortcut { sequence: "B"; enabled: win.viewing; onActivated: backend.brighten(0.05) }
    Shortcut { sequence: "Shift+B"; enabled: win.viewing; onActivated: backend.brighten(-0.05) }
    Shortcut { sequence: "C"; enabled: win.viewing; onActivated: backend.sharpen(1.1) }
    Shortcut { sequence: "Shift+C"; enabled: win.viewing; onActivated: backend.sharpen(1 / 1.1) }
    Shortcut { sequence: "R"; enabled: win.viewing; onActivated: backend.resetWindow() }
    Shortcut { sequence: "W"; enabled: win.viewing; onActivated: win.nextWindow(-1) }
    Shortcut { sequence: "+"; enabled: win.viewing; onActivated: win.activePane.zoomBy(1.25) }
    // The same key without Shift, on most layouts.
    Shortcut { sequence: "="; enabled: win.viewing; onActivated: win.activePane.zoomBy(1.25) }
    Shortcut { sequence: "-"; enabled: win.viewing; onActivated: win.activePane.zoomBy(0.8) }
    Shortcut { sequence: "0"; enabled: win.viewing; onActivated: win.activePane.resetZoom() }
    Shortcut { sequence: "Shift+Left"; enabled: win.viewing; onActivated: win.activePane.panBy(60, 0) }
    Shortcut { sequence: "Shift+Right"; enabled: win.viewing; onActivated: win.activePane.panBy(-60, 0) }
    Shortcut { sequence: "Shift+Up"; enabled: win.viewing; onActivated: win.activePane.panBy(0, 60) }
    Shortcut { sequence: "Shift+Down"; enabled: win.viewing; onActivated: win.activePane.panBy(0, -60) }
    Shortcut { sequence: "V"; enabled: win.viewing; onActivated: backend.layout = backend.layout === 1 ? 0 : 1 }
    Shortcut { sequence: "X"; enabled: win.viewing && backend.layout === 1; onActivated: win.crosshair = !win.crosshair }
    // A second scan, to compare with the first: opened, shown in one of four
    // ways, overlaid more or less strongly, and windowed on its own.
    Shortcut { sequence: "Shift+O"; enabled: win.viewing; onActivated: backend.chooseSecondScan() }
    Shortcut {
        sequence: "Shift+S"
        enabled: win.viewing && backend.series.length > 1
        onActivated: { seriesList.forSecond = true; seriesList.open() }
    }
    Shortcut { sequence: "Shift+D"; enabled: win.viewing && (backend.secondLoaded || backend.secondLoading); onActivated: backend.closeSecond() }
    Shortcut {
        sequence: "D"
        enabled: win.viewing
        onActivated: backend.secondLoaded ? backend.cycleCompare() : win.tell(qsTr("Shift+O opens a second scan to compare with this one"))
    }
    // Fits the second to the first by the pictures, only when asked, and
    // goes back to placing it by position.
    Shortcut {
        sequence: "F"
        enabled: win.viewing
        onActivated: backend.secondLoaded ? backend.toggleFit() : win.tell(qsTr("Shift+O opens a second scan to compare with this one"))
    }
    Shortcut { sequence: ","; enabled: win.viewing && backend.secondLoaded; onActivated: backend.overlayOpacity = backend.overlayOpacity - 10 }
    Shortcut { sequence: "."; enabled: win.viewing && backend.secondLoaded; onActivated: backend.overlayOpacity = backend.overlayOpacity + 10 }
    Shortcut { sequence: "Shift+H"; enabled: win.viewing && backend.secondLoaded; onActivated: backend.overlayColored = !backend.overlayColored }
    Shortcut { sequence: "Alt+B"; enabled: win.viewing && backend.secondLoaded; onActivated: backend.brighten(0.05, 1) }
    Shortcut { sequence: "Alt+Shift+B"; enabled: win.viewing && backend.secondLoaded; onActivated: backend.brighten(-0.05, 1) }
    Shortcut { sequence: "Alt+C"; enabled: win.viewing && backend.secondLoaded; onActivated: backend.sharpen(1.1, 1) }
    Shortcut { sequence: "Alt+Shift+C"; enabled: win.viewing && backend.secondLoaded; onActivated: backend.sharpen(1 / 1.1, 1) }
    Shortcut { sequence: "Alt+R"; enabled: win.viewing && backend.secondLoaded; onActivated: backend.resetWindow(1) }
    Shortcut { sequence: "Alt+W"; enabled: win.viewing && backend.secondLoaded; onActivated: win.nextWindow(1) }
    Shortcut { sequence: "["; enabled: win.viewing && backend.volumeCount > 1; onActivated: backend.volume = backend.volume - 1 }
    Shortcut { sequence: "]"; enabled: win.viewing && backend.volumeCount > 1; onActivated: backend.volume = backend.volume + 1 }
    Shortcut { sequence: "M"; enabled: win.viewing; onActivated: win.toggleTool("ruler") }
    Shortcut { sequence: "A"; enabled: win.viewing; onActivated: win.toggleTool("angle") }
    Shortcut { sequence: "G"; enabled: win.viewing; onActivated: win.toggleTool("region") }
    Shortcut {
        sequences: ["Del", "Backspace"]
        enabled: win.viewing && backend.measurements.selected >= 0
        onActivated: backend.measurements.removeSelected()
    }
    Shortcut {
        sequence: "Shift+Del"
        enabled: win.viewing && backend.measurements.count > 0
        onActivated: {
            const removed = backend.measurements.count - (backend.measurements.unfinished >= 0 ? 1 : 0)
            backend.measurements.clear()
            if (removed > 0)
                win.tell(qsTr("Removed %Ln measurements · Ctrl+Z to undo", "", removed))
        }
    }
    // An unfinished angle is something to take back too.
    Shortcut {
        sequences: [StandardKey.Undo]
        enabled: win.viewing && (backend.measurements.canUndo || backend.measurements.unfinished >= 0)
        onActivated: backend.measurements.undo()
    }
    Shortcut {
        sequences: [StandardKey.Redo]
        enabled: win.viewing && backend.measurements.canRedo
        onActivated: backend.measurements.redo()
    }
    Shortcut {
        sequences: [StandardKey.Copy]
        enabled: win.viewing && backend.measurements.count > 0
        onActivated: {
            const copied = backend.measurements.copy()
            if (copied > 0)
                win.tell(qsTr("Copied %Ln measurements", "", copied))
        }
    }
    Shortcut { sequence: "E"; enabled: win.viewing; onActivated: backend.exportSlice() }
    Shortcut { sequence: "Shift+E"; enabled: win.viewing; onActivated: win.exportAnnotated() }
    Shortcut { sequence: "S"; enabled: win.viewing && backend.series.length > 1; onActivated: seriesList.open() }
    Shortcut { sequence: "I"; enabled: win.viewing; onActivated: details.open() }
    // Escape puts the ruler away, first the ruler and then the mode.
    // What it puts away is an angle still being drawn, and then the tool;
    // finished measurements stay.
    Shortcut {
        sequence: "Escape"
        enabled: win.viewing && win.tool !== ""
        onActivated: backend.measurements.unfinished >= 0 ? backend.measurements.cancel() : win.chooseTool("")
    }

    // Right-to-left languages mirror the window; the Translator sets the
    // application's layout direction.
    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        ColumnLayout {
            anchors.fill: parent
            spacing: 0

            // The scan, on black whatever the theme: gray levels can only be
            // judged against it.
            Rectangle {
                id: stage
                objectName: "stage"
                Layout.fillWidth: true
                Layout.fillHeight: true
                color: backend.loaded ? "black" : theme.background

                DropArea {
                    anchors.fill: parent
                    onDropped: drop => {
                        if (!drop.hasUrls)
                            return
                        const url = drop.urls[0]
                        win.whenSaved(() => backend.open(url))
                    }
                }

                // The active plane alone, or the three planes in a grid,
                // as backend.layout says.
                StackLayout {
                    anchors.fill: parent
                    visible: backend.loaded
                    currentIndex: backend.layout

                    // StackLayout sizes its pages and ignores their margins,
                    // so each page is a plain Item.
                    Item {
                        id: page
                        // With a second scan side by side, the first's pane
                        // takes the left half and the second's the right, at
                        // one size, so that a zoom and a pan carry over
                        // exactly. Which is which is part of how they are
                        // read, so they are placed by x and never mirror.
                        readonly property bool sideBySide: backend.secondLoaded && backend.compareMode === 0
                        readonly property real gap: 2
                        readonly property real paneWidth: sideBySide ? (width - gap) / 2 : width
                        // The plates of text go in the top corners of the
                        // picture, beside the letter at its top edge. Side by
                        // side, where that leaves them too narrow to read,
                        // each spans its own pane instead, below the letter
                        // and the pane's caption, where a narrow pane has
                        // black to spare above the slice. They are over the
                        // picture rather than beside it, so that the slice
                        // never moves as what they say grows or shrinks.
                        readonly property real cornerWidth: paneWidth / 2 - 40
                        readonly property bool across: sideBySide && cornerWidth < 200
                        // A plate may run down past the letter at the side,
                        // which moves down out of its way, so long as it
                        // leaves that letter room; beyond that it scrolls.
                        function room(top) {
                            return height - top - 56
                        }
                        readonly property var plates: [aboutPlate, showingPlate].map(it => Qt.rect(it.x, it.y, it.width, it.height))
                        // The plates, in the pixels of a pane.
                        function platesOver(pane) {
                            return page.plates.map(r => Qt.rect(r.x - pane.x, r.y - pane.y, r.width, r.height))
                        }

                        // The two panes show the same part of the slice.
                        function share(from, to) {
                            if (page.sideBySide)
                                to.follow(from)
                        }
                        onSideBySideChanged: page.share(single, second)

                        // What the pointer is over in either pane. Moving
                        // straight from one pane to the other, the one left
                        // may say so after the other has read its voxel, so
                        // leaving only clears what that pane itself read.
                        function probe(voxel, scan) {
                            if (voxel.x !== undefined)
                                backend.hoveredScan = scan
                            else if (page.sideBySide && backend.hoveredScan !== scan)
                                return
                            win.probed = voxel
                        }

                        PlanePane {
                            id: single
                            x: 0
                            width: page.paneWidth
                            height: page.height
                            covered: page.platesOver(single)
                            planeView: backend.planes[backend.plane]
                            title: win.planes[backend.plane]
                            tool: win.tool
                            annotations: win.annotationsOn(single.plane, backend.slice, win.shownScan)
                            markerShown: page.sideBySide && backend.hoveredScan === 1 && win.probed.column !== undefined
                            marker: win.probed.column !== undefined ? Qt.point(win.probed.column, win.probed.row) : Qt.point(0, 0)
                            onProbed: voxel => page.probe(voxel, 0)
                            onZoomChanged: page.share(single, second)
                            onOffsetChanged: page.share(single, second)
                        }

                        Rectangle { x: page.paneWidth; width: page.gap; height: page.height; color: "#2a2a2a"; visible: page.sideBySide }

                        // The second scan alone, titled with its name.
                        PlanePane {
                            id: second
                            objectName: "second"
                            prefix: "second."
                            visible: page.sideBySide
                            x: page.paneWidth + page.gap
                            width: page.paneWidth
                            height: page.height
                            covered: page.platesOver(second)
                            planeView: backend.planes[backend.plane]
                            showsSecond: true
                            captioned: true
                            title: backend.secondName
                            // Measurements are geometry, so they are drawn,
                            // and can be drawn, in either pane; a region's
                            // label here gives the second's numbers.
                            tool: win.tool
                            annotations: win.annotationsOn(second.plane, backend.slice, 1)
                            markerShown: page.sideBySide && backend.hoveredScan === 0 && win.probed.column !== undefined
                            marker: win.probed.column !== undefined ? Qt.point(win.probed.column, win.probed.row) : Qt.point(0, 0)
                            onProbed: voxel => page.probe(voxel, 1)
                            onZoomChanged: page.share(second, single)
                            onOffsetChanged: page.share(second, single)
                        }

                        // What is open, in a corner of the picture, on a dark
                        // plate so it reads over a zoomed slice. The corner
                        // follows the language's direction, and stays over
                        // the first scan's pane.
                        Rectangle {
                            id: aboutPlate
                            objectName: "aboutPlate"
                            x: win.rightToLeft ? single.x + single.width - width - 8 : single.x + 8
                            y: page.across ? single.topClear : 8
                            width: Math.min(page.across ? single.width - 16 : page.cornerWidth, about.implicitWidth + 16)
                            height: Math.min(page.room(y), about.implicitHeight + 12)
                            radius: Math.min(4, theme.radius)
                            color: "#b0000000"

                            Flickable {
                                id: aboutView
                                objectName: "aboutView"
                                anchors.fill: parent
                                anchors.leftMargin: 8
                                anchors.rightMargin: 8
                                anchors.topMargin: 6
                                anchors.bottomMargin: 6
                                contentWidth: width
                                contentHeight: about.implicitHeight
                                interactive: contentHeight > height
                                clip: interactive
                                boundsBehavior: Flickable.StopAtBounds
                                // In the plate's margin, so that it takes no width
                                // from the text: text that wraps shorter when it is
                                // narrower would send the bar away, and call it back.
                                ScrollBar.vertical: QuietScrollBar {
                                    parent: aboutPlate
                                    anchors.top: parent.top
                                    anchors.bottom: parent.bottom
                                    anchors.right: parent.right
                                    horizontalPadding: 2
                                }

                                ScanLines {
                                    id: about
                                    objectName: "about"
                                    width: aboutView.width
                                    // Across a narrow pane height is what is short, so
                                    // there the lines fill up.
                                    room: page.across ? 0 : page.cornerWidth - 16
                                    alignment: Text.AlignLeft
                                }
                            }
                        }

                        // How it is shown, and what is under the pointer, in
                        // the opposite corner. Side by side it stays over the
                        // second scan's pane, which never mirrors, so that
                        // each pane carries one plate in any language.
                        Rectangle {
                            id: showingPlate
                            objectName: "showingPlate"
                            LayoutMirroring.enabled: win.rightToLeft && !page.sideBySide
                            LayoutMirroring.childrenInherit: true
                            x: win.rightToLeft && !page.sideBySide ? 8 : page.width - width - 8
                            y: page.across ? second.topClear : 8
                            width: Math.min(page.across ? second.width - 16 : page.cornerWidth, showing.implicitWidth + 16)
                            height: Math.min(page.room(y), showing.implicitHeight + 12)
                            radius: Math.min(4, theme.radius)
                            color: "#b0000000"

                            Flickable {
                                id: showingView
                                objectName: "showingView"
                                anchors.fill: parent
                                anchors.leftMargin: 8
                                anchors.rightMargin: 8
                                anchors.topMargin: 6
                                anchors.bottomMargin: 6
                                contentWidth: width
                                contentHeight: showing.implicitHeight
                                interactive: contentHeight > height
                                clip: interactive
                                boundsBehavior: Flickable.StopAtBounds
                                ScrollBar.vertical: QuietScrollBar {
                                    parent: showingPlate
                                    anchors.top: parent.top
                                    anchors.bottom: parent.bottom
                                    anchors.right: parent.right
                                    horizontalPadding: 2
                                }

                                ViewLines {
                                    id: showing
                                    objectName: "showing"
                                    width: showingView.width
                                    room: page.across ? 0 : page.cornerWidth - 16
                                    alignment: Text.AlignRight
                                    zoom: single.zoom
                                    probed: win.probed
                                    tool: win.tool
                                    unfinished: backend.measurements.unfinished >= 0
                                    measured: win.cornerMeasured
                                    // Side by side in a narrow window, each pane's
                                    // own label has the numbers, and saying them
                                    // again here would cover the slice. The
                                    // range is still given in the other modes.
                                    selection: page.across && page.paneWidth < 460 && win.selectionShows ? [] : win.cornerSelection
                                    unsaved: backend.measurements.unsaved
                                    fileProblem: win.fileProblem
                                }
                            }
                        }
                    }

                    // The three planes, linked through one point: axial top
                    // left, sagittal top right, coronal below it, and what
                    // the plates say in the fourth cell, so that the pictures
                    // stay uncovered. Where each plane sits is part of how it
                    // is read, so the grid never mirrors; the panel does.
                    Item {
                        id: grid
                        LayoutMirroring.enabled: false
                        LayoutMirroring.childrenInherit: true
                        readonly property real gap: 2
                        readonly property real half: (height - gap) / 2
                        readonly property real cellHeight: half
                        // When what the panel says doesn't fit its cell, as
                        // laid out by the panel's twins below, the hint, which
                        // the shortcuts (?) also give, makes way, and the
                        // right column takes whatever width the slices on the
                        // left don't use, which only leaves less black beside
                        // them. If that is not enough, the scan's sizes, which
                        // the scan details (I) also give, make way too, and
                        // the lines close up and run nearer the edges, since
                        // most languages take more room than English. Past
                        // that the panel scrolls.
                        readonly property bool crowded: twin.implicitHeight + 48 > half
                        readonly property bool brief: crowded && wideTwin.implicitHeight + 32 > half
                        readonly property real panelMargin: brief ? 10 : crowded ? 16 : 24
                        readonly property real panelSide: brief ? 12 : 24
                        // The width the axial and coronal slices are drawn
                        // at, with the pane's margins either side.
                        function leftNeeds(plane) {
                            const view = backend.planes[plane]
                            return view ? (half - 56) * view.aspect + 56 : width
                        }
                        readonly property real cellWidth: crowded ? Math.max(width * 0.3, Math.min((width - gap) / 2, Math.max(leftNeeds(0), leftNeeds(1))))
                                                                  : (width - gap) / 2
                        readonly property real rightWidth: width - gap - cellWidth

                        Rectangle { x: grid.cellWidth; width: grid.gap; height: grid.height; color: "#2a2a2a" }
                        Rectangle { y: grid.cellHeight; width: grid.width; height: grid.gap; color: "#2a2a2a" }

                        // Indexed by plane, so that itemAt(backend.plane) is
                        // the active pane.
                        Repeater {
                            id: panes
                            model: 3
                            delegate: PlanePane {
                                required property int index
                                objectName: "pane" + index
                                prefix: "pane" + index + "."
                                x: index === 2 ? grid.cellWidth + grid.gap : 0
                                y: index === 1 ? grid.cellHeight + grid.gap : 0
                                width: index === 2 ? grid.rightWidth : grid.cellWidth
                                height: grid.cellHeight
                                margin: 28
                                planeView: backend.planes[index]
                                title: win.planes[index]
                                linked: true
                                active: backend.plane === index
                                crosshairShown: win.crosshair
                                tool: win.tool
                                annotations: win.annotationsOn(index, planeView.slice, win.shownScan)
                                onProbed: voxel => win.probed = voxel
                            }
                        }

                        // What is open and how it shows, as a quiet panel
                        // that reads in the language's direction.
                        Item {
                            objectName: "panel"
                            x: grid.cellWidth + grid.gap
                            y: grid.cellHeight + grid.gap
                            width: grid.rightWidth
                            height: grid.cellHeight
                            clip: true
                            LayoutMirroring.enabled: win.rightToLeft
                            LayoutMirroring.childrenInherit: true

                            Flickable {
                                id: panelView
                                objectName: "panelView"
                                anchors.fill: parent
                                contentWidth: width
                                contentHeight: Math.max(height, panelLines.implicitHeight + 2 * grid.panelMargin)
                                interactive: contentHeight > height
                                boundsBehavior: Flickable.StopAtBounds
                                ScrollBar.vertical: QuietScrollBar {}

                                ColumnLayout {
                                    id: panelLines
                                    x: grid.panelSide
                                    y: grid.panelMargin
                                    width: panelView.width - 2 * grid.panelSide
                                    // The hint, when there is room for it, at the foot.
                                    height: grid.crowded ? implicitHeight : panelView.contentHeight - 2 * grid.panelMargin
                                    spacing: grid.brief ? 6 : 14

                                    ScanLines {
                                        id: panelAbout
                                        Layout.fillWidth: true
                                        prefix: "panel."
                                        alignment: Text.AlignLeft
                                        brief: grid.brief
                                        spacing: grid.brief ? 0 : 2
                                    }
                                    ViewLines {
                                        id: panelShowing
                                        Layout.fillWidth: true
                                        prefix: "panel."
                                        alignment: Text.AlignLeft
                                        spacing: grid.brief ? 0 : 2
                                        zoom: win.activePane.zoom
                                        probed: win.probed
                                        tool: win.tool
                                        unfinished: backend.measurements.unfinished >= 0
                                        measured: win.measuredLine
                                        selection: win.selectionLines
                                        unsaved: backend.measurements.unsaved
                                        fileProblem: win.fileProblem
                                    }
                                    Item { Layout.fillHeight: true; visible: panelHint.visible }
                                    Label {
                                        id: panelHint
                                        objectName: "panel.hint"
                                        Layout.fillWidth: true
                                        visible: !grid.crowded
                                        text: qsTr("Click to move the crosshair, Shift and drag for brightness and contrast")
                                        color: "#808080"
                                        // A notice takes its place for as long as it shows.
                                        opacity: noticePlate.visible ? 0 : 1
                                        horizontalAlignment: Text.AlignLeft
                                        wrapMode: Text.Wrap
                                    }
                                }
                                // The panel's lines as they would be, laid out
                                // but never seen: in a cell of their own with
                                // the hint, and in the wider one without it.
                                PanelTwin {
                                    id: twin
                                    width: (grid.width - grid.gap) / 2 - 48
                                    hint: panelHint.text
                                }
                                PanelTwin {
                                    id: wideTwin
                                    width: grid.rightWidth - 48
                                }
                            }
                        }
                    }
                }

                // Nothing open yet: say how to open something.
                ColumnLayout {
                    visible: !backend.loaded && !backend.loading
                    anchors.centerIn: parent
                    width: Math.min(parent.width - 64, 520)
                    spacing: 16

                    Label {
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        text: qsTr("Open an MRI scan")
                        font.pixelSize: 28
                        wrapMode: Text.Wrap
                    }
                    Label {
                        // As wide as makes its lines about as long as each
                        // other, rather than leave a word or two on the last.
                        readonly property int rows: Math.ceil(implicitWidth / parent.width)
                        Layout.alignment: Qt.AlignHCenter
                        Layout.preferredWidth: rows > 1 ? Math.min(parent.width, implicitWidth / rows * 1.15) : parent.width
                        horizontalAlignment: Text.AlignHCenter
                        text: qsTr("A NIfTI file (.nii, .nii.gz), or any DICOM file of a series. You can also drop a file or a folder here.")
                        // Quieter than the text beside it, and readable on any theme.
                        opacity: 0.7
                        wrapMode: Text.Wrap
                    }
                    Button {
                        id: openButton
                        objectName: "openButton"
                        Layout.alignment: Qt.AlignHCenter
                        text: qsTr("Open")
                        highlighted: true
                        Material.roundedScale: theme.radius
                        focusPolicy: Qt.NoFocus
                        onClicked: backend.chooseScan()
                        // Drawn flat, like the planes' buttons: Material's own fill
                        // needs a shader, and is missing where there is none.
                        background: Rectangle {
                            implicitWidth: 64
                            implicitHeight: 36
                            radius: theme.radius
                            color: openButton.down ? Qt.darker(theme.accent, 1.15) : openButton.hovered ? Qt.lighter(theme.accent, 1.08) : theme.accent
                        }
                        // A highlighted button colors its caption by
                        // Material's own rule, which can't read on every accent.
                        contentItem: Label {
                            text: openButton.text
                            font: openButton.font
                            color: theme.accentForeground
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                    }
                    ShortcutsHint {
                        objectName: "emptyShortcutsHint"
                        Layout.alignment: Qt.AlignHCenter
                    }
                }

                BusyIndicator {
                    anchors.centerIn: parent
                    running: backend.loading || backend.secondLoading || backend.fitting
                    visible: running
                }

                // Why the last open or save failed, or what was just saved, over
                // whatever is showing.
                Rectangle {
                    id: noticePlate
                    objectName: "noticePlate"
                    // In the three planes it goes in the fourth cell, at the
                    // foot, where it covers no picture and no line between.
                    readonly property bool inPanel: backend.loaded && backend.layout === 1
                    readonly property real room: inPanel ? grid.rightWidth : parent.width
                    visible: errorLabel.text !== ""
                    x: (inPanel ? grid.cellWidth + grid.gap : 0) + (room - width) / 2
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: inPanel ? 16 : 36
                    width: Math.min(room - (inPanel ? 24 : 64), errorLabel.implicitWidth + 32)
                    height: errorLabel.height + 20
                    radius: theme.radius
                    color: theme.background
                    // Scans that already line up are good news, not an error.
                    border.color: backend.error !== "" && backend.error !== "fit-no-gain" ? (theme.colors.red || theme.accent) : theme.colors.selection

                    Label {
                        id: errorLabel
                        objectName: "error"
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.margins: 16
                        horizontalAlignment: Text.AlignHCenter
                        // The language is passed so the sentence is rebuilt on a switch.
                        text: backend.error !== "" ? win.errorText(backend.error, backend.errorDetail, translator.language) : win.notice
                        wrapMode: Text.Wrap
                    }
                }
            }

            // Where in the scan the view is.
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 56
                visible: backend.loaded
                color: theme.background

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 12
                    anchors.rightMargin: 16
                    spacing: 12

                    Row {
                        spacing: 2
                        Repeater {
                            model: win.planes
                            delegate: Rectangle {
                                required property int index
                                required property string modelData
                                readonly property bool current: backend.plane === index
                                width: planeLabel.implicitWidth + 24
                                height: 32
                                radius: Math.min(4, theme.radius)
                                color: current ? theme.accent : "transparent"

                                Label {
                                    id: planeLabel
                                    anchors.centerIn: parent
                                    text: modelData
                                    color: parent.current ? theme.accentForeground : theme.foreground
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    onClicked: backend.plane = index
                                }
                            }
                        }
                    }

                    Slider {
                        objectName: "slider"
                        Layout.fillWidth: true
                        from: 0
                        to: Math.max(1, backend.sliceCount - 1)
                        stepSize: 1
                        value: backend.slice
                        focusPolicy: Qt.NoFocus
                        onMoved: backend.slice = value
                    }

                    Label {
                        objectName: "position"
                        text: qsTr("Slice %1 of %2").arg(win.number(backend.slice + 1, 0)).arg(win.number(backend.sliceCount, 0))
                    }

                    ShortcutsHint {
                        objectName: "shortcutsHint"
                        // The key alone where the slider needs the room.
                        named: win.width >= 900
                    }
                }
            }
        }
    }

    ShortcutsHelp { id: help }

    // The series of the study, to open another, or to compare one with the
    // open one. Its keys are shortcuts of its own, which work while it is
    // open and the window's don't.
    Popup {
        id: seriesList
        objectName: "seriesList"
        // Whether the series chosen opens as the second scan.
        property bool forSecond: false
        readonly property int chosen: forSecond ? backend.secondSeriesIndex : backend.seriesIndex
        function choose(index) {
            // Another series of the first replaces its measurements; a
            // second scan to compare with leaves them.
            if (seriesList.forSecond)
                backend.chooseSecondSeries(index)
            else if (index !== backend.seriesIndex)
                win.whenSaved(() => backend.chooseSeries(index))
            seriesList.close()
        }
        anchors.centerIn: Overlay.overlay
        modal: true
        // Material dims what is behind with a light wash on a dark theme, which
        // turns a dark scan pale; a dark scrim keeps it dark on either.
        Overlay.modal: Rectangle { color: theme.light ? "#59000000" : "#a6000000" }
        focus: true
        padding: 16
        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection
            radius: theme.radius
        }
        // For a second scan, a series other than the first's to start on.
        onAboutToShow: seriesView.currentIndex = seriesList.chosen >= 0 ? seriesList.chosen : (backend.seriesIndex === 0 ? 1 : 0)
        onClosed: forSecond = false

        ListView {
            id: seriesView
            objectName: "seriesView"
            implicitWidth: Math.min(win.width - 96, 460)
            implicitHeight: Math.min(win.height - 160, contentHeight)
            clip: true
            model: backend.series
            spacing: 2
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            header: Label {
                objectName: "seriesHeading"
                width: ListView.view.width
                visible: seriesList.forSecond
                height: visible ? implicitHeight : 0
                bottomPadding: 8
                leftPadding: 12
                rightPadding: 12
                text: qsTr("Compare with")
                font.bold: true
                horizontalAlignment: Text.AlignLeft
            }

            Shortcut { sequences: ["Up", "K"]; enabled: seriesList.opened; onActivated: seriesView.decrementCurrentIndex() }
            Shortcut { sequences: ["Down", "J"]; enabled: seriesList.opened; onActivated: seriesView.incrementCurrentIndex() }
            Shortcut {
                sequences: ["Return", "Enter", "Space"]
                enabled: seriesList.opened
                onActivated: seriesList.choose(seriesView.currentIndex)
            }
            Shortcut { sequences: ["S", "Shift+S"]; enabled: seriesList.opened; onActivated: seriesList.close() }

            delegate: Rectangle {
                required property int index
                required property var modelData
                width: ListView.view.width
                height: 52
                radius: Math.min(4, theme.radius)
                color: ListView.isCurrentItem ? theme.colors.selection : "transparent"

                ColumnLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 12
                    anchors.rightMargin: 12
                    anchors.topMargin: 6
                    anchors.bottomMargin: 6
                    spacing: 0

                    Label {
                        Layout.fillWidth: true
                        text: win.seriesName(modelData)
                        font.bold: index === seriesList.chosen
                        horizontalAlignment: Text.AlignLeft
                        elide: Text.ElideRight
                    }
                    Label {
                        Layout.fillWidth: true
                        text: qsTr("%Ln images", "", modelData.images) + " · " + qsTr("%1 × %2").arg(win.number(modelData.columns, 0)).arg(win.number(modelData.rows, 0))
                        opacity: 0.7
                        horizontalAlignment: Text.AlignLeft
                        elide: Text.ElideRight
                    }
                }
                MouseArea {
                    anchors.fill: parent
                    onClicked: seriesList.choose(index)
                }
            }
        }
    }
    ScanDetails { id: details }

    QuestionPopup {
        id: unsavedQuestion
        objectName: "unsavedQuestion"
        heading: qsTr("Save the measurements?")
        body: qsTr("Some measurements on this scan aren't saved, and are lost if you go on without saving them.")
        acceptText: qsTr("Save")
        otherText: qsTr("Don't save")
        onAnswered: (which, then) => {
            if (which === 1)
                win.saveMeasurements(then)
            else if (then)
                then()
        }
    }
    QuestionPopup {
        id: replaceQuestion
        objectName: "replaceQuestion"
        heading: qsTr("Replace the saved measurements?")
        body: qsTr("%1 Saving replaces %2 with the measurements shown now.")
              .arg(win.fileProblem)
              .arg(backend.measurements.file.substring(backend.measurements.file.lastIndexOf("/") + 1))
        acceptText: qsTr("Replace")
        onAnswered: (which, then) => win.afterSave(backend.measurements.save(true), then)
    }

    // The one key that leads to all the others, always in sight, and a
    // button for whoever reaches for the mouse.
    component ShortcutsHint: Item {
        id: hint
        property bool named: true
        implicitWidth: hintRow.implicitWidth
        implicitHeight: 32
        opacity: hintArea.containsMouse ? 1 : 0.7
        Accessible.role: Accessible.Button
        Accessible.name: qsTr("Shortcuts")
        Accessible.onPressAction: help.open()

        Row {
            id: hintRow
            anchors.verticalCenter: parent.verticalCenter
            spacing: 8
            Rectangle {
                width: 22
                height: 22
                radius: Math.min(4, theme.radius)
                color: "transparent"
                border.color: theme.foreground
                Label { anchors.centerIn: parent; text: "?"; color: theme.foreground }
            }
            Label {
                visible: hint.named
                anchors.verticalCenter: parent.verticalCenter
                text: qsTr("Shortcuts")
                color: theme.foreground
            }
        }
        MouseArea {
            id: hintArea
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: help.open()
        }
    }

    // The grid's panel's lines, laid out to see how tall they are, never
    // shown; with the hint below them when it is given.
    component PanelTwin: ColumnLayout {
        id: twinLines
        property string hint: ""
        opacity: 0
        enabled: false
        spacing: 14

        ScanLines {
            Layout.fillWidth: true
            prefix: "twin."
            alignment: Text.AlignLeft
        }
        ViewLines {
            Layout.fillWidth: true
            prefix: "twin."
            alignment: Text.AlignLeft
            zoom: win.activePane.zoom
            probed: win.probed
            tool: win.tool
            unfinished: backend.measurements.unfinished >= 0
            measured: win.measuredLine
            selection: win.selectionLines
            unsaved: backend.measurements.unsaved
            fileProblem: win.fileProblem
        }
        Item { visible: twinLines.hint !== "" }
        Label {
            Layout.fillWidth: true
            visible: text !== ""
            text: twinLines.hint
            wrapMode: Text.Wrap
        }
    }
}
