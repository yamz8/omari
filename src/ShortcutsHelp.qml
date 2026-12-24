import QtQuick
import QtQuick.Controls

// Every shortcut, grouped by what it acts on, in two columns when they fit
// the window and in one that scrolls when they don't. A row is true of the
// layout that shows: the three planes take a plain drag for pointing, and
// have no room for the two scans side by side. Its keys are shortcuts of
// its own, which work while it is open and the window's don't.
Popup {
    id: panel
    objectName: "help"
    anchors.centerIn: Overlay.overlay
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
    onAboutToShow: flick.contentY = 0

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    readonly property bool linked: backend.layout === 1

    // Each section a title and its rows, each row the keys and what they do.
    // Keys stay as they are in every language; the few words among them
    // (a drag) are translated.
    readonly property var sections: [
        { title: qsTr("Scan"), rows: [
            { keys: "O", action: qsTr("Open a scan") },
            { keys: "S", action: qsTr("Choose another series") },
            { keys: "I", action: qsTr("Scan details") },
            { keys: "E  Shift+E", action: qsTr("Save the slice as a picture, plain or with its measurements") }
        ] },
        { title: qsTr("Planes and slices"), rows: [
            { keys: "1  2  3", action: qsTr("Axial, coronal, sagittal") },
            { keys: "Tab", action: qsTr("Next plane") },
            { keys: "V", action: qsTr("One plane, or all three") }
        ].concat(panel.linked ? [{ keys: "X", action: qsTr("Hide or show the crosshair") }] : []).concat([
            { keys: "↑  ↓", action: qsTr("Next or previous slice (also K, J, and the wheel)") },
            { keys: "PgUp  PgDn", action: qsTr("Ten slices at a time") },
            { keys: "Home  End", action: qsTr("First or last slice") },
            { keys: "[  ]", action: qsTr("Previous or next volume") },
            { keys: "Space", action: qsTr("Play through the slices, or pause") }
        ]) },
        { title: qsTr("Picture"), rows: [
            { keys: "B  Shift+B", action: qsTr("Brighter or darker") },
            { keys: "C  Shift+C", action: qsTr("More or less contrast") },
            { keys: panel.linked ? qsTr("Shift+drag") : qsTr("Drag"), action: qsTr("Brightness up and down, contrast sideways") },
            { keys: "R  W", action: qsTr("Reset brightness and contrast, or take the file's own") },
            { keys: "+  −  0", action: qsTr("Zoom in, zoom out, fit (or Ctrl and the wheel)") },
            { keys: "Shift+←↑↓→", action: qsTr("Move a zoomed slice (or drag with the right button)") }
        ] },
        { title: qsTr("Compare"), rows: [
            { keys: "Shift+O", action: qsTr("Open a second scan to compare") },
            { keys: "Shift+S", action: qsTr("Compare with another series of the study") },
            { keys: "D", action: panel.linked ? qsTr("Overlaid, or either scan alone") : qsTr("Side by side, overlaid, or either scan alone") },
            { keys: ",  .", action: qsTr("Fainter or stronger overlay") },
            { keys: "Shift+H", action: qsTr("Overlay in color or in gray") },
            { keys: "Alt+B/C/R/W", action: qsTr("Brightness and contrast of the second scan") },
            { keys: "F", action: qsTr("Fit the second scan by the pictures, or place it by position") },
            { keys: "Shift+D", action: qsTr("Close the second scan") }
        ] },
        { title: qsTr("Measure"), rows: [
            { keys: "M", action: qsTr("Measure a distance with a ruler (Esc to stop)") },
            { keys: "A", action: qsTr("Measure an angle: drag one arm, then click the other") },
            { keys: "G", action: qsTr("Measure the values in an ellipse (Shift for a circle)") },
            { keys: "Del  Shift+Del", action: qsTr("Remove the selected measurement, or all of them") },
            { keys: "Ctrl+Z", action: qsTr("Undo a change to a measurement (with Shift, redo)") },
            { keys: "Ctrl+C", action: qsTr("Copy the measurements as a table") },
            { keys: "Ctrl+S", action: qsTr("Save the measurements beside the scan") }
        ] },
        { title: qsTr("App"), rows: [
            { keys: "?", action: qsTr("Show or hide the shortcuts") },
            { keys: "Q", action: qsTr("Quit") }
        ] }
    ]

    // The room the window leaves, and how the sections are laid out in it:
    // two columns of a readable width when the window is wide enough and
    // their taller one fits its height, otherwise one column, which scrolls
    // when it must. A column is as wide either way, so that its sections
    // are as tall either way and the choice can't change its own answer.
    readonly property real roomWidth: (panel.parent ? panel.parent.width : 720) - 16
    readonly property real roomHeight: (panel.parent ? panel.parent.height : 600) - 16
    readonly property int margin: 16
    readonly property int gap: 28
    readonly property real halfWidth: Math.min(420, (roomWidth - 2 * margin - gap) / 2)
    // Rows breathe a little where there is room to, and sit close in the
    // smallest window, which two columns only just fit in some languages.
    readonly property int rowSpacing: roomHeight >= 660 ? 3 : 1
    readonly property bool wideEnough: halfWidth >= 260
    readonly property real columnWidth: wideEnough ? halfWidth : Math.max(200, roomWidth - 2 * margin)
    readonly property bool twoColumns: wideEnough && sheet.split.tallest <= roomHeight - 2 * margin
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

    Flickable {
        id: flick
        objectName: "helpView"
        anchors.fill: parent
        implicitWidth: sheet.width + 2 * panel.margin
        implicitHeight: Math.min(panel.roomHeight, contentHeight)
        contentWidth: width
        contentHeight: sheet.height + 2 * panel.margin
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

        Shortcut { sequence: "?"; enabled: panel.opened; onActivated: panel.close() }
        Shortcut { sequences: ["Up", "K"]; enabled: panel.opened; onActivated: panel.scroll(-40) }
        Shortcut { sequences: ["Down", "J"]; enabled: panel.opened; onActivated: panel.scroll(40) }
        Shortcut { sequence: "PgUp"; enabled: panel.opened; onActivated: panel.scroll(-flick.height * 0.9) }
        Shortcut { sequence: "PgDown"; enabled: panel.opened; onActivated: panel.scroll(flick.height * 0.9) }
        Shortcut { sequence: "Home"; enabled: panel.opened; onActivated: flick.contentY = 0 }
        Shortcut { sequence: "End"; enabled: panel.opened; onActivated: panel.scroll(flick.contentHeight) }

        // The sections in order, down the first column and on down the
        // second, split where the two come out most nearly even. Placed by
        // x, which mirroring leaves alone, so the columns swap by hand.
        Item {
            id: sheet
            x: panel.margin
            y: panel.margin
            width: panel.twoColumns ? 2 * panel.columnWidth + panel.gap : panel.columnWidth
            height: panel.twoColumns ? split.tallest : split.total

            readonly property int spacing: 12
            readonly property var heights: {
                const list = []
                for (let i = 0; i < blocks.count; ++i) {
                    const block = blocks.itemAt(i)
                    list.push(block ? block.implicitHeight : 0)
                }
                return list
            }
            // Where the second column starts, and how tall the columns are.
            readonly property var split: {
                const h = sheet.heights
                const sum = (from, to) => h.slice(from, to).reduce((a, b) => a + b, 0) + Math.max(0, to - from - 1) * sheet.spacing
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
                delegate: Column {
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
                            top += sheet.heights[i] + sheet.spacing
                        return top
                    }
                    width: panel.columnWidth
                    spacing: panel.rowSpacing

                    // Quiet: the keys are what is looked for.
                    Label {
                        width: parent.width
                        bottomPadding: 2
                        text: block.modelData.title
                        opacity: 0.6
                        font.bold: true
                        font.pixelSize: 12
                        font.capitalization: Font.AllUppercase
                        font.letterSpacing: 0.6
                        horizontalAlignment: Text.AlignLeft
                        elide: Text.ElideRight
                    }
                    Repeater {
                        model: block.modelData.rows
                        delegate: Row {
                            required property var modelData
                            width: block.width
                            spacing: 14

                            Label {
                                width: panel.keyWidth
                                text: modelData.keys
                                color: theme.accent
                                font.bold: true
                                wrapMode: Text.Wrap
                                horizontalAlignment: Text.AlignLeft
                            }
                            Label {
                                width: block.width - panel.keyWidth - parent.spacing
                                text: modelData.action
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
