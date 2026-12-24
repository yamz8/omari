import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "stage.js" as Stage

// How the scan is shown and what is under the pointer: the window and
// level, the active pane's zoom, the voxel the pointer is on, what has been
// measured, and what a drag measures. On a corner plate of the single view,
// and in the panel beside the three planes.
ColumnLayout {
    id: lines

    // Text.AlignLeft or Text.AlignRight, by the corner the lines sit in.
    // Mirroring flips it along with the corner.
    property int alignment: Text.AlignRight
    // Put before each line's objectName, so the panel's lines and the
    // plate's can be told apart.
    property string prefix: ""
    // The widest a line can be, in pixels, where that is known.
    property real room: 0
    // Text whose items keep apart in a right-to-left line needs to know.
    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    property real zoom: 1
    // What is under the pointer: a map from backend.probe, empty off the slice.
    property var probed: ({})
    // What a drag draws ("ruler", "angle", "region", or "" for nothing), and
    // whether an angle waits for its second arm.
    property string tool: ""
    property bool unfinished: false
    // The measurements on the slices that show, briefly, and the selected
    // one's numbers in full, a line each.
    property string measured: ""
    property var selection: []
    // Whether the measurements differ from those saved beside the scan, and
    // why the saved ones couldn't be read, if they couldn't.
    property bool unsaved: false
    property string fileProblem: ""

    spacing: 2

    function number(value, decimals) {
        // Read so that whatever shows the number follows a switch of language.
        void translator.language
        return Number(value).toLocaleString(Qt.locale(), 'f', decimals)
    }
    // A voxel's value, with decimals only when it has them.
    function value(v) {
        return lines.number(v, Number.isInteger(v) ? 0 : 2)
    }

    // How the pair shows, with the strength of an overlay.
    function compareText(mode, opacity, colored) {
        switch (mode) {
        case 0: return qsTr("Side by side")
        case 1: return colored ? qsTr("Overlay %1%").arg(lines.number(opacity, 0)) : qsTr("Overlay %1% in gray").arg(lines.number(opacity, 0))
        case 2: return qsTr("Second scan alone")
        default: return qsTr("First scan alone")
        }
    }

    Label {
        objectName: lines.prefix + "compare"
        Layout.fillWidth: true
        visible: backend.secondLoaded
        text: qsTr("%1 · D to change").arg(lines.compareText(backend.compareMode, backend.overlayOpacity, backend.overlayColored))
        color: "#e0e0e0"
        horizontalAlignment: lines.alignment
        wrapMode: Text.Wrap
    }
    // With a second scan, each has its own window; the one the keys change
    // reads brighter.
    Label {
        objectName: lines.prefix + "window"
        Layout.fillWidth: true
        text: Stage.line(backend.secondLoaded
              ? qsTr("First scan: window %1 · level %2").arg(lines.number(backend.windowWidth, 0)).arg(lines.number(backend.windowLevel, 0))
              : qsTr("Window %1 · Level %2").arg(lines.number(backend.windowWidth, 0)).arg(lines.number(backend.windowLevel, 0)), lines.rightToLeft, lines.room)
        color: backend.secondLoaded && backend.windowScan === 0 ? "#e0e0e0" : "#a0a0a0"
        horizontalAlignment: lines.alignment
        // Wrapped rather than cut short, which would lose which scan it is.
        wrapMode: Text.Wrap
    }
    Label {
        objectName: lines.prefix + "secondWindow"
        Layout.fillWidth: true
        visible: backend.secondLoaded
        text: Stage.line(qsTr("Second scan: window %1 · level %2").arg(lines.number(backend.secondWindowWidth, 0)).arg(lines.number(backend.secondWindowLevel, 0)), lines.rightToLeft, lines.room)
        color: backend.windowScan === 1 ? "#e0e0e0" : "#a0a0a0"
        horizontalAlignment: lines.alignment
        // Wrapped rather than cut short, which would lose which scan it is.
        wrapMode: Text.Wrap
    }
    Label {
        objectName: lines.prefix + "zoom"
        Layout.fillWidth: true
        visible: lines.zoom > 1
        text: qsTr("Zoom %1%").arg(lines.number(lines.zoom * 100, 0))
        color: "#a0a0a0"
        horizontalAlignment: lines.alignment
        wrapMode: Text.Wrap
    }
    Label {
        objectName: lines.prefix + "probe"
        Layout.fillWidth: true
        visible: lines.probed.value !== undefined
        text: Stage.line(!visible ? ""
              : lines.probed.second !== undefined
              ? qsTr("Voxel %1, %2, %3 · Value %4, second scan %5").arg(lines.number(lines.probed.x + 1, 0)).arg(lines.number(lines.probed.y + 1, 0)).arg(lines.number(lines.probed.z + 1, 0)).arg(lines.value(lines.probed.value)).arg(lines.value(lines.probed.second))
              // Where the second scan doesn't reach it has no value to give.
              : lines.probed.outsideSecond
              ? qsTr("Voxel %1, %2, %3 · Value %4, outside the second scan").arg(lines.number(lines.probed.x + 1, 0)).arg(lines.number(lines.probed.y + 1, 0)).arg(lines.number(lines.probed.z + 1, 0)).arg(lines.value(lines.probed.value))
              : qsTr("Voxel %1, %2, %3 · Value %4").arg(lines.number(lines.probed.x + 1, 0)).arg(lines.number(lines.probed.y + 1, 0)).arg(lines.number(lines.probed.z + 1, 0)).arg(lines.value(lines.probed.value)), lines.rightToLeft, lines.room)
        color: "#e0e0e0"
        horizontalAlignment: lines.alignment
        // Numbers cut short would read as other numbers, so a narrow plate
        // (side by side, in a small window) wraps them instead.
        wrapMode: Text.Wrap
    }
    Label {
        objectName: lines.prefix + "measured"
        Layout.fillWidth: true
        visible: text !== ""
        text: lines.measured
        color: "#a0a0a0"
        horizontalAlignment: lines.alignment
        wrapMode: Text.Wrap
    }
    Repeater {
        model: lines.selection
        delegate: Label {
            required property int index
            required property string modelData
            objectName: lines.prefix + "selection" + index
            Layout.fillWidth: true
            text: Stage.line(modelData, lines.rightToLeft, lines.room)
            color: "#e0e0e0"
            horizontalAlignment: lines.alignment
            // Numbers, wrapped rather than cut short, like the probe's.
            wrapMode: Text.Wrap
        }
    }
    Label {
        objectName: lines.prefix + "fileProblem"
        Layout.fillWidth: true
        visible: text !== ""
        text: lines.fileProblem
        color: Stage.lifted(theme.colors.red || theme.accent)
        horizontalAlignment: lines.alignment
        wrapMode: Text.Wrap
    }
    Label {
        objectName: lines.prefix + "unsaved"
        Layout.fillWidth: true
        // What to do next stands apart from the numbers above it, where
        // there is room.
        Layout.topMargin: lines.room > 0 ? 8 : 0
        visible: lines.unsaved
        text: qsTr("Measurements not saved · Ctrl+S to save")
        color: Stage.lifted(theme.accent)
        horizontalAlignment: lines.alignment
        wrapMode: Text.Wrap
    }
    Label {
        objectName: lines.prefix + "measuring"
        Layout.fillWidth: true
        Layout.topMargin: lines.room > 0 && !lines.unsaved ? 8 : 0
        visible: lines.tool !== ""
        text: lines.tool === "ruler" ? qsTr("Ruler: drag from one end to the other")
            : lines.tool === "region" ? qsTr("Region: drag across the ellipse, Shift for a circle")
            : lines.unfinished ? qsTr("Angle: click to place the second arm, Esc to drop it")
            : qsTr("Angle: drag the first arm to the vertex, then click")
        color: Stage.lifted(theme.accent)
        font.bold: true
        horizontalAlignment: lines.alignment
        // How to use the tool is said in full, however narrow the plate.
        wrapMode: Text.Wrap
    }
}
