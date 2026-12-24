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

    // Text is as large as the desktop's: 14 pixels at its usual size of 12,
    // and what is measured in pixels around it grows by the same.
    font.pixelSize: Math.round(14 * theme.textSize / 12)
    // The window keeps the font it opened with unless told of another.
    font.family: translator.fontFamily
    readonly property real em: font.pixelSize / 14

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
    // How to use what was just chosen, said for a few seconds in the corner
    // and then left to the shortcuts (?).
    property string hint: ""
    // Whether a second scan was open, to tell one opening from one changing,
    // and whether the three planes have been explained.
    property bool comparing: false
    property bool pointingExplained: false
    // Whether the three planes draw the crosshair through the shared point.
    property bool crosshair: true
    // Set once the user has answered for the measurements, so that the
    // window closes without asking again.
    property bool leaving: false
    // Why the measurements saved beside the scan couldn't be read, if they
    // couldn't.
    readonly property string fileProblem: win.fileProblemText(backend.measurements.problem, backend.measurements.skipped, translator.language)
    // The pane the keys act on: the single one, or the large one of the
    // three, which is the active plane's.
    readonly property PlanePane activePane: backend.layout === 1 && panes.count === 3 ? panes.itemAt(backend.plane) as PlanePane : single
    // Which scan the picture shows, and so whose numbers a region's label
    // gives: the second when it shows alone, otherwise the first (beside it,
    // the second's own pane gives the second's).
    readonly property int shownScan: backend.secondLoaded && backend.compareMode === 2 ? 1 : 0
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
    // What the corner says of the measurements: how many are out of sight,
    // and of the selected one what its label on a single slice doesn't say
    // already, where it is always there in full.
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
        win.suggest(name === "ruler" ? qsTr("Ruler: drag from one end to the other")
                  : name === "region" ? qsTr("Region: drag across the ellipse, Shift for a circle")
                  : name === "angle" ? qsTr("Angle: drag the first arm to the vertex, then click") : "")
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
            // A number and its sign read left to right in any language;
            // alone in a right-to-left line the sign would lead.
            const degrees = "\u200e" + qsTr("%1°").arg(win.number(m.degrees, 1)) + "\u200e"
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
        // An angle with one arm has no number to give yet.
        const waiting = backend.measurements.unfinished
        return backend.measurements.items.map((m, index) => index === waiting ? Object.assign({ label: [], brief: "" }, m)
                                                                               : Object.assign(win.plate(m, scan), m))
                                         .filter(m => m.plane === plane && m.slice === slice)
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

    // Says how to use something for a few seconds, in the corner.
    function suggest(text) {
        win.hint = text
        if (text !== "")
            hintTimer.restart()
    }

    // What the keys do that takes more than a line, so that the shortcuts
    // sheet can do the same.
    function playOrOpen() {
        if (backend.loaded)
            win.playing = !win.playing
        else
            backend.chooseScan()
    }
    function changeCompare() {
        if (backend.secondLoaded)
            backend.cycleCompare()
        else
            win.tell(qsTr("Shift+O opens a second scan to compare with this one"))
    }
    function fitSecond() {
        if (backend.secondLoaded)
            backend.toggleFit()
        else
            win.tell(qsTr("Shift+O opens a second scan to compare with this one"))
    }
    function chooseSeries(forSecond) {
        seriesList.forSecond = forSecond
        seriesList.open()
    }
    function removeAll() {
        const removed = backend.measurements.count - (backend.measurements.unfinished >= 0 ? 1 : 0)
        backend.measurements.clear()
        if (removed > 0)
            win.tell(qsTr("Removed %Ln measurements · Ctrl+Z to undo", "", removed))
    }
    function copyMeasurements() {
        const copied = backend.measurements.copy()
        if (copied > 0)
            win.tell(qsTr("Copied %Ln measurements", "", copied))
    }
    function showDetails() { details.open() }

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
            // A study of several series, or a scan of several volumes, says
            // once how to get to the others.
            win.suggest(backend.series.length > 1 ? qsTr("Series %1 of %2 · S to choose").arg(win.number(backend.seriesIndex + 1, 0)).arg(win.number(backend.series.length, 0))
                      : backend.volumeCount > 1 ? qsTr("Volume %1 of %2 · [ ] to step").arg(win.number(backend.volume + 1, 0)).arg(win.number(backend.volumeCount, 0)) : "")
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
            if (backend.secondLoaded && !win.comparing)
                win.suggest([qsTr("D to change"), qsTr("F to fit by the pictures"), qsTr("Shift+D to close")].join(" · "))
            win.comparing = backend.secondLoaded
        }
        // The three planes say once what a click does there.
        function onLayoutChanged() {
            if (backend.layout === 1 && !win.pointingExplained) {
                win.pointingExplained = true
                win.suggest(qsTr("Click to move the crosshair, Shift and drag for brightness and contrast"))
            }
        }
    }
    // A hint is in the language it was given in.
    Connections {
        target: translator
        function onChanged() { win.hint = "" }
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
    Timer { id: hintTimer; interval: 6000; onTriggered: win.hint = "" }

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
    Shortcut { sequence: "Space"; onActivated: win.playOrOpen() }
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
    Shortcut { sequence: "Shift+S"; enabled: win.viewing && backend.series.length > 1; onActivated: win.chooseSeries(true) }
    Shortcut { sequence: "Shift+D"; enabled: win.viewing && (backend.secondLoaded || backend.secondLoading); onActivated: backend.closeSecond() }
    Shortcut { sequence: "D"; enabled: win.viewing; onActivated: win.changeCompare() }
    // Fits the second to the first by the pictures, only when asked, and
    // goes back to placing it by position.
    Shortcut { sequence: "F"; enabled: win.viewing; onActivated: win.fitSecond() }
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
        onActivated: win.removeAll()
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
        onActivated: win.copyMeasurements()
    }
    Shortcut { sequence: "E"; enabled: win.viewing; onActivated: backend.exportSlice() }
    Shortcut { sequence: "Shift+E"; enabled: win.viewing; onActivated: win.exportAnnotated() }
    Shortcut { sequence: "S"; enabled: win.viewing && backend.series.length > 1; onActivated: win.chooseSeries(false) }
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
                            covered: stage.platesOver(single, stage.plates)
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
                            covered: stage.platesOver(second, stage.plates)
                            planeView: backend.planes[backend.plane]
                            showsSecond: true
                            captioned: true
                            title: backend.secondName
                            // As the first's plate says the first's.
                            subtitle: qsTr("Window %1 · Level %2").arg(win.number(backend.secondWindowWidth, 0)).arg(win.number(backend.secondWindowLevel, 0))
                            subtitleLit: backend.windowScan === 1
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
                    }

                    // The three planes, linked through one point: the active
                    // one large, for working on, and the other two small
                    // beside it, always in the same order, for seeing where
                    // the point lies. The keys 1, 2, 3 and Tab, the plane
                    // buttons below, and a click on a small pane's caption
                    // choose which is large; pointing in a small pane only
                    // moves the point, so that nothing jumps under the hand.
                    // Which side of the patient is where is part of how a
                    // picture is read, so the panes never mirror.
                    Item {
                        id: grid
                        LayoutMirroring.enabled: false
                        LayoutMirroring.childrenInherit: true
                        readonly property real gap: 2
                        // The small panes go beside the large one, or below
                        // it in a tall window: whichever leaves the large
                        // one's slice, about as wide as it is tall, larger.
                        readonly property bool beside: Math.min(width * 2 / 3, height) >= Math.min(width, height * 2 / 3)
                        // Whether either small pane has no room for the words of its
                        // slice's number, so that neither says them.
                        readonly property bool brief: {
                            let any = false
                            for (let i = 0; i < panes.count; ++i) {
                                const it = panes.itemAt(i)
                                any = any || (it !== null && it.wantsBrief)
                            }
                            return any
                        }
                        readonly property real largeWidth: beside ? Math.round((width - gap) * 2 / 3) : width
                        readonly property real largeHeight: beside ? height : Math.round((height - gap) * 2 / 3)
                        readonly property real smallWidth: beside ? width - gap - largeWidth : (width - gap) / 2
                        readonly property real smallHeight: beside ? (height - gap) / 2 : height - gap - largeHeight
                        // Axial, sagittal, coronal, less the large one.
                        readonly property var order: [0, 2, 1].filter(plane => plane !== backend.plane)

                        Rectangle {
                            x: grid.beside ? grid.largeWidth : 0
                            y: grid.beside ? 0 : grid.largeHeight
                            width: grid.beside ? grid.gap : grid.width
                            height: grid.beside ? grid.height : grid.gap
                            color: "#2a2a2a"
                        }
                        Rectangle {
                            x: grid.beside ? grid.largeWidth + grid.gap : grid.smallWidth
                            y: grid.beside ? grid.smallHeight : grid.largeHeight + grid.gap
                            width: grid.beside ? grid.smallWidth : grid.gap
                            height: grid.beside ? grid.gap : grid.smallHeight
                            color: "#2a2a2a"
                        }

                        // Indexed by plane, so that itemAt(backend.plane) is
                        // the large pane.
                        Repeater {
                            id: panes
                            model: 3
                            delegate: PlanePane {
                                required property int index
                                readonly property bool large: backend.plane === index
                                // Which of the two small places it has.
                                readonly property int place: Math.max(0, grid.order.indexOf(index))
                                objectName: "pane" + index
                                prefix: "pane" + index + "."
                                x: large ? 0 : grid.beside ? grid.largeWidth + grid.gap : place * (grid.smallWidth + grid.gap)
                                y: large ? 0 : grid.beside ? place * (grid.smallHeight + grid.gap) : grid.largeHeight + grid.gap
                                width: large ? grid.largeWidth : grid.smallWidth
                                height: large ? grid.largeHeight : grid.smallHeight
                                margin: large ? 36 : 28
                                covered: large ? stage.platesOver(this, stage.plates) : []
                                planeView: backend.planes[index]
                                title: win.planes[index]
                                linked: true
                                captioned: !large
                                briefly: grid.brief
                                crosshairShown: win.crosshair
                                tool: win.tool
                                annotations: win.annotationsOn(index, planeView.slice, win.shownScan)
                                onProbed: voxel => win.probed = voxel
                                onChosen: backend.plane = index
                            }
                        }
                    }
                }

                // The pane the plates of text are over: the single one, or
                // the large one of the three. Side by side the second plate
                // goes over the second scan's pane, so that each pane carries
                // what is said of its own scan.
                readonly property Item firstPane: win.activePane
                readonly property Item lastPane: backend.layout === 0 && page.sideBySide ? second : win.activePane
                // The plates go in the top corners of the picture, beside
                // the letter at its top edge. Side by side in a narrow
                // window, where that leaves the second too narrow to read,
                // it spans its pane instead, below the letter and the
                // pane's caption, where a narrow pane has black to spare
                // above the slice. They are over the picture rather than
                // beside it, so that the slice never moves as what they say
                // grows or shrinks.
                readonly property real cornerWidth: firstPane.width / 2 - 40
                readonly property bool across: backend.layout === 0 && page.sideBySide && cornerWidth < 150
                // A plate may run down past the letter at the side, which
                // moves down out of its way, so long as it leaves that
                // letter room; beyond that it scrolls.
                function room(pane, top) {
                    return pane.y + pane.height - top - 56
                }
                readonly property var plates: [aboutPlate, showingPlate, probePlate].map(it => it.visible ? Qt.rect(it.x, it.y, it.width, it.height) : Qt.rect(0, 0, 0, 0))
                // The plates, in the pixels of a pane.
                function platesOver(pane, plates) {
                    return plates.filter(r => r.width > 0).map(r => Qt.rect(r.x - pane.x, r.y - pane.y, r.width, r.height))
                }

                // What is open and how it is shown, in a corner of the
                // picture, on a dark plate so it reads over a zoomed slice.
                // The corner follows the language's direction, and stays over
                // the first scan's pane.
                Rectangle {
                    id: aboutPlate
                    objectName: "aboutPlate"
                    visible: backend.loaded
                    x: win.rightToLeft ? stage.firstPane.x + stage.firstPane.width - width - 6 : stage.firstPane.x + 6
                    y: stage.firstPane.y + 6
                    width: Math.min(stage.cornerWidth, about.implicitWidth + 12)
                    height: Math.min(stage.room(stage.firstPane, y), about.implicitHeight + 8)
                    radius: Math.min(4, theme.radius)
                    color: "#b0000000"

                    Flickable {
                        id: aboutView
                        objectName: "aboutView"
                        anchors.fill: parent
                        anchors.leftMargin: 6
                        anchors.rightMargin: 6
                        anchors.topMargin: 4
                        anchors.bottomMargin: 4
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
                            room: stage.cornerWidth - 12
                            alignment: Text.AlignLeft
                            zoom: win.activePane.zoom
                            fitted: win.activePane.fitted
                            unsaved: backend.measurements.unsaved
                        }
                    }
                }

                // What there is to say for now, in the opposite corner: the
                // second scan, a measurement, a tool, what is under the
                // pointer. Gone when there is nothing. Side by side it stays
                // over the second scan's pane, which never mirrors, so that
                // each pane carries one plate in any language.
                Rectangle {
                    id: showingPlate
                    objectName: "showingPlate"
                    readonly property bool mirrored: win.rightToLeft && !(backend.layout === 0 && page.sideBySide)
                    visible: backend.loaded && showing.said
                    LayoutMirroring.enabled: mirrored
                    LayoutMirroring.childrenInherit: true
                    x: mirrored ? stage.lastPane.x + 6 : stage.lastPane.x + stage.lastPane.width - width - 6
                    y: stage.lastPane.y + (stage.across ? stage.lastPane.topClear : 6)
                    width: Math.min(stage.across ? stage.lastPane.width - 12 : stage.cornerWidth, showing.implicitWidth + 12)
                    height: Math.min(stage.room(stage.lastPane, y), showing.implicitHeight + 8)
                    radius: Math.min(4, theme.radius)
                    color: "#b0000000"

                    Flickable {
                        id: showingView
                        objectName: "showingView"
                        anchors.fill: parent
                        anchors.leftMargin: 6
                        anchors.rightMargin: 6
                        anchors.topMargin: 4
                        anchors.bottomMargin: 4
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
                            room: stage.across ? 0 : stage.cornerWidth - 12
                            alignment: Text.AlignRight
                            // Its own pane's caption names the second scan.
                            named: !(backend.layout === 0 && page.sideBySide)
                            tool: win.tool
                            unfinished: backend.measurements.unfinished >= 0
                            hint: win.hint
                            measured: win.cornerMeasured
                            // The small panes' labels are brief, so with the
                            // three planes the selected one is said in full.
                            // Side by side in a narrow window, each pane's
                            // own label has the numbers, and saying them
                            // again here would cover the slice.
                            selection: backend.layout === 1 && !win.selectionShows ? win.selectionLines
                                     : stage.across && page.paneWidth < 460 && win.selectionShows ? [] : win.cornerSelection
                            fileProblem: win.fileProblem
                        }
                    }
                }

                // What is under the pointer, always in the same place: the
                // foot of the first pane, in its first corner, or across it
                // above the letter there where the corner is too narrow for
                // a number to stay whole.
                Rectangle {
                    id: probePlate
                    objectName: "probePlate"
                    readonly property string said: win.probed.value === undefined ? ""
                        : win.probed.second !== undefined
                        ? qsTr("Voxel %1, %2, %3 · Value %4, second scan %5").arg(win.number(win.probed.x + 1, 0)).arg(win.number(win.probed.y + 1, 0)).arg(win.number(win.probed.z + 1, 0)).arg(win.value(win.probed.value)).arg(win.value(win.probed.second))
                        // Where the second scan doesn't reach it has no value to give.
                        : win.probed.outsideSecond
                        ? qsTr("Voxel %1, %2, %3 · Value %4, outside the second scan").arg(win.number(win.probed.x + 1, 0)).arg(win.number(win.probed.y + 1, 0)).arg(win.number(win.probed.z + 1, 0)).arg(win.value(win.probed.value))
                        : qsTr("Voxel %1, %2, %3 · Value %4").arg(win.number(win.probed.x + 1, 0)).arg(win.number(win.probed.y + 1, 0)).arg(win.number(win.probed.z + 1, 0)).arg(win.value(win.probed.value))
                    // Its widest item, which no row can be narrower than.
                    readonly property real widest: Math.max(...said.split(" · ").map(part => probeMetrics.advanceWidth(part)))
                    readonly property bool across: widest > stage.cornerWidth - 12
                    readonly property real room: (across ? stage.firstPane.width - 12 : stage.cornerWidth) - 12
                    visible: backend.loaded && said !== ""
                    x: win.rightToLeft ? stage.firstPane.x + stage.firstPane.width - width - 6 : stage.firstPane.x + 6
                    y: stage.firstPane.y + stage.firstPane.height - height - (across ? 34 : 6)
                    width: Math.min(room, probe.implicitWidth) + 12
                    height: probe.implicitHeight + 8
                    radius: Math.min(4, theme.radius)
                    color: "#b0000000"

                    FontMetrics { id: probeMetrics; font: probe.font }
                    Label {
                        id: probe
                        objectName: "probe"
                        x: 6
                        y: 4
                        width: parent.width - 12
                        text: Stage.line(probePlate.said, win.rightToLeft, probePlate.room, text => probeMetrics.advanceWidth(text))
                        color: "#e0e0e0"
                        font.features: { "tnum": 1 }
                        horizontalAlignment: win.rightToLeft ? Text.AlignRight : Text.AlignLeft
                        // A number cut short would read as another number.
                        wrapMode: Text.Wrap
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
                        font.pixelSize: Math.round(28 * win.em)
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
                    // With the three planes it goes at the foot of the
                    // large one, where it covers no line between panes.
                    readonly property Item over: backend.loaded && backend.layout === 1 ? win.activePane : null
                    readonly property real room: over ? over.width : parent.width
                    visible: errorLabel.text !== ""
                    x: (over ? over.x : 0) + (room - width) / 2
                    y: (over ? over.y + over.height : parent.height) - height - 36
                    width: Math.min(room - 64, errorLabel.implicitWidth + 32)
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
                Layout.preferredHeight: Math.round(56 * win.em)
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
                                height: Math.round(32 * win.em)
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
                        // Figures of one width, so that the bar keeps still
                        // as the slices go by.
                        id: position
                        font.features: { "tnum": 1 }
                        text: qsTr("Slice %1 of %2").arg(win.number(backend.slice + 1, 0)).arg(win.number(backend.sliceCount, 0))
                        // As wide as at the last slice, whose number has the
                        // most figures, so the slider's end keeps still too.
                        Layout.preferredWidth: Math.ceil(Math.max(implicitWidth, widest.advanceWidth))
                        horizontalAlignment: Text.AlignRight
                        TextMetrics {
                            id: widest
                            font: position.font
                            text: qsTr("Slice %1 of %2").arg(win.number(backend.sliceCount, 0)).arg(win.number(backend.sliceCount, 0))
                        }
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

    ShortcutsHelp { id: help; host: win }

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
        implicitHeight: Math.round(32 * win.em)
        opacity: hintArea.containsMouse ? 1 : 0.7
        Accessible.role: Accessible.Button
        Accessible.name: qsTr("Shortcuts")
        Accessible.onPressAction: help.open()

        Row {
            id: hintRow
            anchors.verticalCenter: parent.verticalCenter
            spacing: 8
            Rectangle {
                width: Math.round(22 * win.em)
                height: width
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
}
