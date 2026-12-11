import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// How the scan is shown and what is under the pointer: the window and
// level, the active pane's zoom, the voxel the pointer is on, and whether a
// drag measures. On a corner plate of the single view, and in the panel
// beside the three planes.
ColumnLayout {
    id: lines

    // Text.AlignLeft or Text.AlignRight, by the corner the lines sit in.
    // Mirroring flips it along with the corner.
    property int alignment: Text.AlignRight
    // Put before each line's objectName, so the panel's lines and the
    // plate's can be told apart.
    property string prefix: ""
    property real zoom: 1
    // What is under the pointer: a map from backend.probe, empty off the slice.
    property var probed: ({})
    property bool measuring: false
    readonly property int elision: alignment === Text.AlignRight ? Text.ElideLeft : Text.ElideRight

    spacing: 2

    function number(value, decimals) {
        return Number(value).toLocaleString(Qt.locale(translator.language), 'f', decimals)
    }

    Label {
        objectName: lines.prefix + "window"
        Layout.fillWidth: true
        text: qsTr("Window %1 · Level %2").arg(lines.number(backend.windowWidth, 0)).arg(lines.number(backend.windowLevel, 0))
        color: "#a0a0a0"
        horizontalAlignment: lines.alignment
        elide: lines.elision
    }
    Label {
        objectName: lines.prefix + "zoom"
        Layout.fillWidth: true
        visible: lines.zoom > 1
        text: qsTr("Zoom %1%").arg(lines.number(lines.zoom * 100, 0))
        color: "#a0a0a0"
        horizontalAlignment: lines.alignment
    }
    Label {
        objectName: lines.prefix + "probe"
        Layout.fillWidth: true
        visible: lines.probed.value !== undefined
        text: visible ? qsTr("Voxel %1, %2, %3 · Value %4").arg(lines.number(lines.probed.x + 1, 0)).arg(lines.number(lines.probed.y + 1, 0)).arg(lines.number(lines.probed.z + 1, 0)).arg(lines.number(lines.probed.value, Number.isInteger(lines.probed.value) ? 0 : 2)) : ""
        color: "#e0e0e0"
        horizontalAlignment: lines.alignment
        elide: lines.elision
    }
    Label {
        objectName: lines.prefix + "measuring"
        Layout.fillWidth: true
        visible: lines.measuring
        text: qsTr("Measuring: drag to draw a ruler")
        color: theme.accent
        font.bold: true
        horizontalAlignment: lines.alignment
        elide: lines.elision
    }
}
