import QtQuick
import QtQuick.Controls

// Every shortcut, grouped by what it acts on, in two columns when they fit
// the window and in one that scrolls when they don't. A row is true of the
// layout that shows: the three planes take a plain drag for pointing, and
// have no room for the two scans side by side. It is the window's menu too:
// typing looks a row up by what it does or by its keys, the arrows go from
// one found to the next, and Enter does what the row says. Its keys are
// shortcuts of its own, which work while it is open and the window's don't.
Popup {
    id: panel
    objectName: "help"
    // In the middle of the window with every row. As what is typed takes
    // rows away it grows shorter from the bottom, and the line typed in
    // stays where it is.
    property real whole: 0
    Binding on whole { when: panel.query === ""; value: panel.height; restoreMode: Binding.RestoreNone }
    x: Math.round(((parent ? parent.width : 0) - width) / 2)
    y: Math.round(((parent ? parent.height : 0) - (query === "" ? height : whole)) / 2)
    modal: true
    // Material dims what is behind with a light wash on a dark theme, which
    // turns a dark scan pale; a dark scrim keeps it dark on either.
    Overlay.modal: Rectangle { color: theme.light ? "#59000000" : "#a6000000" }
    focus: true
    padding: 0
    background: Rectangle {
        color: theme.background
        border.color: theme.colors.selection
        radius: theme.radius
    }
    onAboutToShow: {
        search.text = ""
        flick.contentY = 0
        // What a row can do now is asked as the sheet opens.
        panel.asked += 1
    }

    // The window, whose functions the rows call.
    property var host
    property int asked: 0
    // What is looked for, and the rows found that can be done, in order.
    readonly property string query: search.text.trim().toLocaleLowerCase()
    // Key names stay the same in every language. A row can describe several
    // shortcuts, so an exact key takes precedence over its usual action.
    readonly property string key: search.text.trim().toLowerCase()
    function hasKey(row) {
        return row.byKey !== undefined && Object.keys(row.byKey).includes(panel.key)
    }
    function command(row) {
        return panel.hasKey(row) ? row.byKey[panel.key] : row.run
    }
    readonly property var found: {
        void panel.asked
        const list = []
        if (panel.query === "")
            return list
        panel.sections.forEach((section, at) => section.rows.forEach((row, index) => {
            if (panel.matches(section, row) && panel.command(row) && panel.can(row))
                list.push({ section: at, row: index, rank: panel.rank(row) })
        }))
        // The nearest first, and among equals the first on the sheet.
        return list.sort((a, b) => a.rank - b.rank || a.section - b.section || a.row - b.row)
    }
    // How near a row is to what is looked for: its keys themselves, then
    // what it does starting with it, then a word of it starting with it.
    function rank(row) {
        const action = row.action.toLocaleLowerCase()
        if (panel.hasKey(row) || row.keys.toLowerCase().split(/\s+/).includes(panel.key))
            return 0
        if (action.startsWith(panel.query))
            return 1
        return action.includes(" " + panel.query) ? 2 : 3
    }
    property int current: 0
    onQueryChanged: {
        panel.current = 0
        panel.reveal()
    }
    function matches(section, row) {
        return panel.query === "" || row.action.toLocaleLowerCase().includes(panel.query)
            || panel.hasKey(row) || row.keys.toLowerCase().includes(panel.key) || section.title.toLocaleLowerCase().includes(panel.query)
    }
    function can(row) {
        return row.on === undefined || row.on()
    }
    // Goes to the next row found, or the one before, and around.
    function move(by) {
        if (panel.found.length === 0)
            return
        panel.current = (panel.current + by + panel.found.length) % panel.found.length
        panel.reveal()
    }
    // Brings the chosen row into view.
    function reveal() {
        const hit = panel.found[panel.current]
        const block = hit ? blocks.itemAt(hit.section) as ShortcutSection : null
        const row = block ? block.rowAt(hit.row) : null
        if (!row)
            return
        const top = sheet.y + block.y + row.y
        if (top < flick.contentY + 8)
            flick.contentY = Math.max(0, top - 8)
        else if (top + row.height > flick.contentY + flick.height - 8)
            flick.contentY = Math.min(flick.contentHeight - flick.height, top + row.height + 8 - flick.height)
    }
    // Does what the chosen row says, once the sheet is out of its way.
    function run() {
        const hit = panel.found[panel.current]
        if (!hit)
            return
        const action = panel.command(panel.sections[hit.section].rows[hit.row])
        panel.close()
        Qt.callLater(action)
    }

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    readonly property bool linked: backend.layout !== 0
    // Whether the large pane is the scan in 3D.
    readonly property bool solid: backend.layout === 2

    // Each section a title and its rows, each row the keys and what they do.
    // In an order that splits into two columns of nearly one height, which
    // is what lets them fit the smallest window.
    // Keys stay as they are in every language; the few words among them
    // (a drag) are translated.
    readonly property var sections: [
        { title: qsTr("Scan"), rows: [
            { keys: "O", action: qsTr("Open a scan"), run: () => host.whenSaved(() => backend.chooseScan()) },
            { keys: "S", action: qsTr("Choose another series"), on: () => host.viewing && backend.series.length > 1, run: () => host.chooseSeries(false) },
            { keys: "I", action: qsTr("Scan details"), on: () => host.viewing, run: () => host.showDetails() },
            { keys: "E  Shift+E", action: qsTr("Save the slice as a picture, plain or with its measurements"), on: () => host.viewing, run: () => host.exportShown(),
              byKey: { "shift+e": () => host.exportAnnotated() } }
        ] },
        { title: qsTr("Planes and slices"), rows: [
            { keys: "1  2  3", action: qsTr("Axial, coronal, sagittal"), on: () => host.viewing,
              byKey: { "1": () => backend.plane = 0, "2": () => backend.plane = 1, "3": () => backend.plane = 2 } },
            { keys: "Tab", action: qsTr("Next plane"), on: () => host.viewing, run: () => backend.plane = (backend.plane + 1) % 3 },
            { keys: "V", action: qsTr("One plane, or all three"), on: () => host.viewing, run: () => backend.layout = backend.layout === 1 ? 0 : 1 },
            { keys: "4", action: qsTr("The scan in 3D, and back"), on: () => host.viewing, run: () => host.toggleSolid() }
        ].concat(panel.solid ? [{ keys: "X  Shift+X", action: qsTr("Cut open or whole, solid or see-through"), on: () => host.viewing, run: () => host.toggleCross(),
                                  byKey: { "shift+x": () => host.glass = !host.glass } }]
               : panel.linked ? [{ keys: "X", action: qsTr("Hide or show the crosshair"), on: () => host.viewing, run: () => host.toggleCross() }] : []).concat([
            { keys: "↑  ↓", action: qsTr("Next or previous slice (also K, J, and the wheel)"), on: () => host.viewing, run: () => backend.step(1),
              byKey: { "↓": () => backend.step(-1), j: () => backend.step(-1), k: () => backend.step(1),
                       down: () => backend.step(-1), up: () => backend.step(1) } },
            { keys: "PgUp  PgDn", action: qsTr("Ten slices at a time"), on: () => host.viewing, run: () => backend.step(10),
              byKey: { pgdn: () => backend.step(-10), pgdown: () => backend.step(-10) } },
            { keys: "Home  End", action: qsTr("First or last slice"), on: () => host.viewing, run: () => backend.slice = 0,
              byKey: { end: () => backend.slice = backend.sliceCount - 1 } },
            { keys: "[  ]", action: qsTr("Previous or next volume"), on: () => host.viewing && backend.volumeCount > 1, run: () => backend.volume = backend.volume + 1,
              byKey: { "[": () => backend.volume = backend.volume - 1 } },
            { keys: "T", action: qsTr("Plot a voxel across the volumes"), on: () => host.viewing && backend.volumeCount > 1, run: () => host.toggleCurve() },
            { keys: "Space", action: panel.solid ? qsTr("Turn the scan slowly, or pause") : qsTr("Play through the slices, or pause"), on: () => host.viewing, run: () => host.playOrOpen() }
        ]) },
        { title: qsTr("Compare"), rows: [
            { keys: "Shift+O", action: qsTr("Open a second scan to compare"), on: () => host.viewing, run: () => backend.chooseSecondScan() },
            { keys: "Shift+S", action: qsTr("Compare with another series of the study"), on: () => host.viewing && backend.series.length > 1, run: () => host.chooseSeries(true) },
            { keys: "D", action: panel.linked ? qsTr("Overlaid, or either scan alone") : qsTr("Side by side, overlaid, or either scan alone"), on: () => host.viewing && backend.secondLoaded, run: () => host.changeCompare() },
            { keys: ",  .", action: qsTr("Fainter or stronger overlay"), on: () => host.viewing && backend.secondLoaded, run: () => backend.overlayOpacity = backend.overlayOpacity + 10,
              byKey: { ",": () => backend.overlayOpacity = backend.overlayOpacity - 10 } },
            { keys: "Shift+H", action: qsTr("Overlay in color or in gray"), on: () => host.viewing && backend.secondLoaded, run: () => backend.overlayColored = !backend.overlayColored },
            { keys: "Alt+B/C/R/W", action: qsTr("Brightness and contrast of the second scan"), on: () => host.viewing && backend.secondLoaded,
              byKey: { "alt+b": () => backend.brighten(0.05, 1), "alt+shift+b": () => backend.brighten(-0.05, 1),
                       "alt+c": () => backend.sharpen(1.1, 1), "alt+shift+c": () => backend.sharpen(1 / 1.1, 1),
                       "alt+r": () => backend.resetWindow(1), "alt+w": () => host.nextWindow(1) } },
            { keys: "F", action: qsTr("Fit the second scan by the pictures, or place it by position"), on: () => host.viewing && backend.secondLoaded, run: () => host.fitSecond() },
            { keys: "Shift+D", action: qsTr("Close the second scan"), on: () => host.viewing && (backend.secondLoaded || backend.secondLoading), run: () => backend.closeSecond() }
        ] },
        { title: qsTr("Picture"), rows: [
            { keys: "B  Shift+B", action: qsTr("Brighter or darker"), on: () => host.viewing, run: () => backend.brighten(0.05),
              byKey: { "shift+b": () => backend.brighten(-0.05) } },
            { keys: "C  Shift+C", action: qsTr("More or less contrast"), on: () => host.viewing, run: () => backend.sharpen(1.1),
              byKey: { "shift+c": () => backend.sharpen(1 / 1.1) } },
            { keys: panel.linked ? qsTr("Shift+drag") : qsTr("Drag"), action: qsTr("Brightness up and down, contrast sideways"), on: () => host.viewing },
            { keys: "R  W", action: qsTr("Reset brightness and contrast, or take the file's own"), on: () => host.viewing, run: () => backend.resetWindow(),
              byKey: { w: () => host.nextWindow(-1) } },
            { keys: "+  −  0", action: panel.solid ? qsTr("Zoom in, zoom out, the opening view (or the wheel, and a double click)") : qsTr("Zoom in, zoom out, fit (or Ctrl and the wheel)"), on: () => host.viewing, run: () => host.activePane.zoomBy(1.25),
              byKey: { "-": () => host.activePane.zoomBy(0.8), "−": () => host.activePane.zoomBy(0.8), "0": () => host.activePane.resetZoom() } },
            { keys: "Shift+←↑↓→", action: panel.solid ? qsTr("Turn the scan (or drag)") : qsTr("Move a zoomed slice (or drag with the right button)"), on: () => host.viewing,
              byKey: { "shift+left": () => host.activePane.panBy(60, 0), "shift+right": () => host.activePane.panBy(-60, 0),
                       "shift+up": () => host.activePane.panBy(0, 60), "shift+down": () => host.activePane.panBy(0, -60) } }
        ] },
        { title: qsTr("Measure"), rows: [
            { keys: "M", action: qsTr("Measure a distance with a ruler (Esc to stop)"), on: () => host.viewing, run: () => host.toggleTool("ruler") },
            { keys: "A", action: qsTr("Measure an angle: drag one arm, then click the other"), on: () => host.viewing, run: () => host.toggleTool("angle") },
            { keys: "G", action: qsTr("Measure the values in an ellipse (Shift for a circle)"), on: () => host.viewing, run: () => host.toggleTool("region") },
            { keys: "Shift+G", action: qsTr("Measure the volume of what you click"), on: () => host.viewing, run: () => host.toggleTool("volume") }
        // Only there with something to go to: the two columns have no row
        // to spare in the smallest window.
        ].concat(backend.measurements.count > 0 ? [{ keys: "N  Shift+N", action: qsTr("Go to the next or previous measurement"), on: () => host.viewing,
                                                     run: () => backend.measurements.showNext(1),
                                                     byKey: { "shift+n": () => backend.measurements.showNext(-1) } }] : []).concat([
            { keys: "Del  Shift+Del", action: qsTr("Remove the selected measurement, or all of them"),
              on: () => host.viewing && backend.measurements.count > 0 && (panel.key !== "del" || backend.measurements.selected >= 0),
              run: () => backend.measurements.selected >= 0 ? backend.measurements.removeSelected() : host.removeAll(),
              byKey: { del: () => backend.measurements.removeSelected(), "shift+del": () => host.removeAll() } },
            { keys: "Ctrl+Z", action: qsTr("Undo a change to a measurement (with Shift, redo)"),
              on: () => host.viewing && (panel.key === "ctrl+shift+z" ? backend.measurements.canRedo : backend.measurements.canUndo || backend.measurements.unfinished >= 0),
              run: () => backend.measurements.undo(), byKey: { "ctrl+shift+z": () => backend.measurements.redo() } },
            { keys: "Ctrl+C", action: qsTr("Copy the measurements as a table"), on: () => host.viewing && backend.measurements.count > 0, run: () => host.copyMeasurements() },
            { keys: "Ctrl+S", action: qsTr("Save the measurements beside the scan"), on: () => host.viewing, run: () => host.saveMeasurements(null) }
        ]) },
        { title: qsTr("App"), rows: [
            { keys: "F1", action: qsTr("Show or hide the shortcuts"), run: () => {} },
            { keys: "Q", action: qsTr("Quit"), run: () => host.close() }
        ] }
    ]

    // The room the window leaves, and how the sections are laid out in it:
    // two columns of a readable width when the window is wide enough and
    // their taller one fits its height, otherwise one column, which scrolls
    // when it must. A column is as wide either way, so that its sections
    // are as tall either way and the choice can't change its own answer.
    readonly property real roomWidth: (panel.parent ? panel.parent.width : 720) - 16
    // Less the line to search on, which stays above the rows.
    // In the smallest window the line and the margins close up, so that the
    // rows have the room they had before there was a line.
    readonly property bool tight: (panel.parent ? panel.parent.height : 600) < 640
    readonly property int rowsTop: tight ? 8 : 12
    readonly property int rowsBottom: tight ? 10 : margin
    readonly property real roomHeight: (panel.parent ? panel.parent.height : 600) - (tight ? 0 : 16) - head.height
    readonly property int margin: 16
    readonly property int gap: 28
    readonly property real halfWidth: Math.min(476, (roomWidth - 2 * margin - gap) / 2)
    // Rows breathe a little where there is room to, and sit close in the
    // smallest window, which two columns only just fit in some languages.
    readonly property int rowSpacing: roomHeight >= 660 ? 3 : 1
    readonly property bool wideEnough: halfWidth >= 260
    readonly property real columnWidth: wideEnough ? halfWidth : Math.max(200, roomWidth - 2 * margin)
    readonly property bool twoColumns: wideEnough && sheet.split.tallest <= roomHeight - rowsTop - rowsBottom
    // As wide as the widest keys, so that every action starts at one edge,
    // but never so wide that the actions are squeezed: the longest keys
    // wrap at their spaces instead.
    readonly property real keyWidth: {
        let widest = 0
        for (const section of panel.sections)
            for (const row of section.rows)
                widest = Math.max(widest, keyFont.advanceWidth(row.keys))
        return Math.min(Math.ceil(widest) + 2, Math.round(panel.columnWidth * 0.3))
    }

    // Moves the view, as far as there is to see.
    function scroll(by) {
        flick.contentY = Math.max(0, Math.min(flick.contentHeight - flick.height, flick.contentY + by))
    }

    contentItem: Item {
        implicitWidth: flick.implicitWidth
        implicitHeight: head.height + flick.implicitHeight

    // Where to type what is looked for. A plain input: the sheet is the
    // only thing here to type in, so it needs no frame to say so.
    Item {
        id: head
        width: parent.width
        height: Math.round((panel.tight ? 30 : 40) * panel.font.pixelSize / 14)
        LayoutMirroring.enabled: panel.rightToLeft
        LayoutMirroring.childrenInherit: true

        TextInput {
            id: search
            objectName: "helpSearch"
            focus: true
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            anchors.leftMargin: panel.margin
            anchors.rightMargin: panel.margin
            font: panel.font
            color: theme.foreground
            selectionColor: theme.colors.selection
            selectedTextColor: theme.foreground
            horizontalAlignment: TextInput.AlignLeft
            clip: true
            // With nothing typed the keys still read as the sheet's own.
            Keys.onPressed: event => {
                if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                    panel.run()
                    event.accepted = true
                } else if (event.key === Qt.Key_F1) {
                    panel.close()
                    event.accepted = true
                } else if (search.text === "" && event.key === Qt.Key_Home) {
                    flick.contentY = 0
                    event.accepted = true
                } else if (search.text === "" && event.key === Qt.Key_End) {
                    panel.scroll(flick.contentHeight)
                    event.accepted = true
                }
            }
        }
        Label {
            objectName: "helpSearchHint"
            anchors.fill: search
            visible: search.text === ""
            text: qsTr("Search")
            opacity: 0.5
            horizontalAlignment: Text.AlignLeft
            verticalAlignment: Text.AlignVCenter
        }
        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.margins: 1
            height: 1
            color: theme.colors.selection
        }
    }

    Flickable {
        id: flick
        objectName: "helpView"
        anchors.top: head.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        implicitWidth: sheet.width + 2 * panel.margin
        implicitHeight: Math.min(panel.roomHeight, contentHeight)
        contentWidth: width
        contentHeight: sheet.height + panel.rowsTop + panel.rowsBottom
        clip: true
        interactive: contentHeight > height
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: QuietScrollBar {}

        // The keys' font, to measure them by. The popup sizes itself to its
        // one item, so this is kept in here.
        Label { id: keyLabel; visible: false; font.bold: true }
        FontMetrics { id: keyFont; font: keyLabel.font }

        // A popup is not an Item and doesn't inherit the window's
        // mirroring, so its content opts in.
        LayoutMirroring.enabled: panel.rightToLeft
        LayoutMirroring.childrenInherit: true

        // The arrows scroll, or with something looked for, go from one
        // row found to the next. Letters are typed, so K and J are too.
        Shortcut { sequence: "Up"; enabled: panel.opened; onActivated: panel.query === "" ? panel.scroll(-40) : panel.move(-1) }
        Shortcut { sequences: ["Down", "Tab"]; enabled: panel.opened; onActivated: panel.query === "" ? panel.scroll(40) : panel.move(1) }
        Shortcut { sequence: "PgUp"; enabled: panel.opened; onActivated: panel.scroll(-flick.height * 0.9) }
        Shortcut { sequence: "PgDown"; enabled: panel.opened; onActivated: panel.scroll(flick.height * 0.9) }

        // The sections in order, down the first column and on down the
        // second, split where the two come out most nearly even. Placed by
        // x, which mirroring leaves alone, so the columns swap by hand.
        Item {
            id: sheet
            x: panel.margin
            y: panel.rowsTop
            width: panel.twoColumns ? 2 * panel.columnWidth + panel.gap : panel.columnWidth
            height: panel.twoColumns ? split.tallest : split.total

            readonly property int spacing: 12
            readonly property var heights: {
                const list = []
                for (let i = 0; i < blocks.count; ++i) {
                    const block = blocks.itemAt(i)
                    list.push(block && block.visible ? block.implicitHeight : 0)
                }
                return list
            }
            // Where the second column starts, and how tall the columns are.
            readonly property var split: {
                const h = sheet.heights
                // A section with no row found has no height, and no space.
                const sum = (from, to) => {
                    const shown = h.slice(from, to).filter(height => height > 0)
                    return shown.reduce((a, b) => a + b, 0) + Math.max(0, shown.length - 1) * sheet.spacing
                }
                let best = { at: h.length, tallest: sum(0, h.length) }
                for (let at = 1; at < h.length; ++at) {
                    const tallest = Math.max(sum(0, at), sum(at, h.length))
                    if (tallest < best.tallest)
                        best = { at: at, tallest: tallest }
                }
                best.total = sum(0, h.length)
                return best
            }

            Repeater {
                id: blocks
                model: panel.sections
                // Positioners rather than layouts, which measure a wrapped
                // line before it has its width and leave a gap below it.
                delegate: ShortcutSection {}
                component ShortcutSection: Column {
                    id: block
                    required property var modelData
                    required property int index
                    objectName: "helpSection" + index
                    readonly property bool second: panel.twoColumns && index >= sheet.split.at
                    readonly property real across: second ? panel.columnWidth + panel.gap : 0
                    x: panel.rightToLeft ? sheet.width - panel.columnWidth - across : across
                    y: {
                        const first = second ? sheet.split.at : 0
                        let top = 0
                        for (let i = first; i < index; ++i)
                            top += sheet.heights[i] > 0 ? sheet.heights[i] + sheet.spacing : 0
                        return top
                    }
                    width: panel.columnWidth
                    spacing: panel.rowSpacing
                    // With something looked for, only what was found stays.
                    visible: panel.query === "" || modelData.rows.some(row => panel.matches(modelData, row))
                    function rowAt(at) { return rows.itemAt(at) }

                    // Quiet: the keys are what is looked for.
                    Label {
                        width: parent.width
                        bottomPadding: 2
                        text: block.modelData.title
                        opacity: 0.6
                        font.bold: true
                        font.pixelSize: Math.round(12 * panel.font.pixelSize / 14)
                        font.capitalization: Font.AllUppercase
                        font.letterSpacing: 0.6
                        horizontalAlignment: Text.AlignLeft
                        elide: Text.ElideRight
                    }
                    Repeater {
                        id: rows
                        model: block.modelData.rows
                        delegate: Item {
                            id: line
                            required property var modelData
                            required property int index
                            // What can't be done now is quieter, and with
                            // something looked for, what isn't it is gone.
                            readonly property bool able: { void panel.asked; return panel.can(modelData) }
                            readonly property bool chosen: {
                                const hit = panel.query !== "" ? panel.found[panel.current] : undefined
                                return !!hit && hit.section === block.index && hit.row === index
                            }
                            width: block.width
                            height: words.height
                            visible: panel.matches(block.modelData, modelData)
                            opacity: able ? 1 : 0.45

                            // The row Enter would do.
                            Rectangle {
                                visible: line.chosen
                                x: -6
                                y: -1
                                width: line.width + 12
                                height: line.height + 2
                                radius: Math.min(4, theme.radius)
                                color: theme.colors.selection

                                // The key that does it, which needs no words.
                                Label {
                                    anchors.right: parent.right
                                    anchors.rightMargin: 8
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: "\u21b5"
                                    opacity: 0.6
                                }
                            }
                            Row {
                                id: words
                                width: line.width
                                spacing: 14

                                Label {
                                    width: panel.keyWidth
                                    text: line.modelData.keys
                                    color: theme.accent
                                    font.bold: true
                                    wrapMode: Text.Wrap
                                    horizontalAlignment: Text.AlignLeft
                                }
                                Label {
                                    width: line.width - panel.keyWidth - words.spacing
                                    text: line.modelData.action
                                    wrapMode: Text.Wrap
                                    horizontalAlignment: Text.AlignLeft
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    }
}
