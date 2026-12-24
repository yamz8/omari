import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "stage.js" as Stage

// What is open and how it is shown: the scan's name, its brightness and
// contrast as a window and a level, its zoom when it has one, and which
// series and volume of it are showing, and whether its measurements are
// saved. In the first corner of the picture.
// What the scan's grid is, the scan details (I) say.
ColumnLayout {
    id: lines

    // Text.AlignLeft or Text.AlignRight, by the corner the lines sit in.
    // Mirroring flips it along with the corner.
    property int alignment: Text.AlignLeft
    // Put before each line's objectName, so that lines can be told apart.
    property string prefix: ""
    // The widest a line can be, in pixels, where that is known.
    property real room: 0
    // The zoom of the pane the lines are over, and whether that pane is as
    // it opened, fitted to the patient: only a zoom the user chose is said.
    property real zoom: 1
    property bool fitted: true
    // Whether the measurements differ from those saved beside the scan.
    property bool unsaved: false
    // Text whose items keep apart in a right-to-left line needs to know.
    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    readonly property int elision: alignment === Text.AlignRight ? Text.ElideLeft : Text.ElideRight

    spacing: 2

    // How wide a line of text is, for breaking one at its dots.
    Label { id: sample; visible: false }
    FontMetrics { id: metrics; font: sample.font }
    function wide(text) { return metrics.advanceWidth(text) }

    // Whether the file gives the voxel's size along any axis, and along all.
    readonly property bool sized: backend.sized.indexOf(true) >= 0
    readonly property bool whollySized: backend.sized.indexOf(false) < 0

    function number(value, decimals) {
        // Read so that whatever shows the number follows a switch of language.
        void translator.language
        return Number(value).toLocaleString(Qt.locale(), 'f', decimals)
    }

    Label {
        objectName: lines.prefix + "name"
        Layout.fillWidth: true
        text: backend.description !== "" ? backend.description : backend.fileName
        color: "#e0e0e0"
        horizontalAlignment: lines.alignment
        elide: lines.elision
    }
    // With a second scan, each has its own window under its own name; the
    // one the keys change reads brighter.
    Label {
        objectName: lines.prefix + "window"
        Layout.fillWidth: true
        text: Stage.line(qsTr("Window %1 · Level %2").arg(lines.number(backend.windowWidth, 0)).arg(lines.number(backend.windowLevel, 0)), lines.rightToLeft, lines.room, lines.wide)
        color: backend.secondLoaded && backend.windowScan === 0 ? "#e0e0e0" : "#a0a0a0"
        font.features: { "tnum": 1 }
        horizontalAlignment: lines.alignment
        wrapMode: Text.Wrap
    }
    Label {
        objectName: lines.prefix + "zoom"
        Layout.fillWidth: true
        visible: !lines.fitted
        text: qsTr("Zoom %1%").arg(lines.number(lines.zoom * 100, 0))
        color: "#a0a0a0"
        font.features: { "tnum": 1 }
        horizontalAlignment: lines.alignment
        wrapMode: Text.Wrap
    }
    // A length in pixels must never pass for one in millimeters, so this
    // stays however little room there is.
    Label {
        objectName: lines.prefix + "unsized"
        Layout.fillWidth: true
        visible: !lines.whollySized
        text: lines.sized ? qsTr("The file gives only part of the voxel size: lengths across the rest are in pixels (px)")
                          : qsTr("The file doesn't give the voxel size: lengths are in pixels (px)")
        color: Stage.lifted(theme.colors.red || theme.accent)
        horizontalAlignment: lines.alignment
        wrapMode: Text.Wrap
    }
    Label {
        objectName: lines.prefix + "seriesLine"
        Layout.fillWidth: true
        visible: backend.series.length > 1
        text: qsTr("Series %1 of %2").arg(lines.number(backend.seriesIndex + 1, 0)).arg(lines.number(backend.series.length, 0))
        color: "#a0a0a0"
        horizontalAlignment: lines.alignment
        wrapMode: Text.Wrap
    }
    Label {
        objectName: lines.prefix + "volumeLine"
        Layout.fillWidth: true
        visible: backend.volumeCount > 1
        text: qsTr("Volume %1 of %2").arg(lines.number(backend.volume + 1, 0)).arg(lines.number(backend.volumeCount, 0))
        color: "#a0a0a0"
        font.features: { "tnum": 1 }
        horizontalAlignment: lines.alignment
        wrapMode: Text.Wrap
    }
    // Last of what is said of the scan, and so always in the same place.
    Label {
        objectName: lines.prefix + "unsaved"
        Layout.fillWidth: true
        visible: lines.unsaved
        text: qsTr("Measurements not saved")
        color: Stage.lifted(theme.accent)
        horizontalAlignment: lines.alignment
        wrapMode: Text.Wrap
    }
}
