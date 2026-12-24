import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "stage.js" as Stage

// What is open: the scan's name, its size in voxels and in millimeters, and
// which series and volume of it are showing. On a corner plate of the single
// view, and in the panel beside the three planes.
ColumnLayout {
    id: lines

    // Text.AlignLeft or Text.AlignRight, by the corner the lines sit in.
    // Mirroring flips it along with the corner.
    property int alignment: Text.AlignLeft
    // Put before each line's objectName, so the panel's lines and the
    // plate's can be told apart.
    property string prefix: ""
    // Without the scan's size and its voxels', which the scan details (I)
    // also give, where room is short.
    property bool brief: false
    // The widest a line can be, in pixels, where that is known.
    property real room: 0
    // Text whose items keep apart in a right-to-left line needs to know.
    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    readonly property int elision: alignment === Text.AlignRight ? Text.ElideLeft : Text.ElideRight

    spacing: 2

    // Whether the file gives the voxel's size along any axis, and along all.
    readonly property bool sized: backend.sized.indexOf(true) >= 0
    readonly property bool whollySized: backend.sized.indexOf(false) < 0
    // A size, or a question mark where the file doesn't give it.
    function size(axis, mm) {
        return backend.sized[axis] ? lines.number(mm, mm < 0.1 ? 3 : 2) : "?"
    }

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
        font.bold: true
        horizontalAlignment: lines.alignment
        elide: lines.elision
    }
    Label {
        objectName: lines.prefix + "size"
        Layout.fillWidth: true
        visible: !lines.brief
        text: qsTr("%1 × %2 × %3 voxels").arg(lines.number(backend.columns, 0)).arg(lines.number(backend.rows, 0)).arg(lines.number(backend.depth, 0))
        color: "#a0a0a0"
        horizontalAlignment: lines.alignment
        // Numbers cut short would read as other numbers, so a narrow plate
        // (side by side, in a small window) wraps them instead.
        wrapMode: Text.Wrap
    }
    Label {
        objectName: lines.prefix + "spacing"
        Layout.fillWidth: true
        visible: !lines.brief && lines.sized
        text: qsTr("%1 × %2 × %3 mm").arg(lines.size(0, backend.spacingX)).arg(lines.size(1, backend.spacingY)).arg(lines.size(2, backend.spacingZ))
        color: "#a0a0a0"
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
        text: qsTr("Series %1 of %2 · S to choose").arg(lines.number(backend.seriesIndex + 1, 0)).arg(lines.number(backend.series.length, 0))
        color: "#a0a0a0"
        horizontalAlignment: lines.alignment
        wrapMode: Text.Wrap
    }
    Label {
        objectName: lines.prefix + "secondName"
        Layout.fillWidth: true
        visible: backend.secondLoaded
        text: Stage.line(qsTr("Compared with %1 · Shift+D to close").arg(backend.secondName), lines.rightToLeft, lines.room)
        color: "#e0e0e0"
        horizontalAlignment: lines.alignment
        // The name is what matters here, and is often one long word, so it
        // wraps anywhere rather than losing its end.
        wrapMode: Text.WrapAtWordBoundaryOrAnywhere
    }
    // Scans that don't say where they lie may not be lined up at all, which
    // is worth knowing before reading anything into the pair.
    Label {
        objectName: lines.prefix + "linedUp"
        Layout.fillWidth: true
        visible: backend.linedUpByCenters
        text: qsTr("Lined up by their centers: these scans don't say where they lie")
        color: "#a0a0a0"
        horizontalAlignment: lines.alignment
        wrapMode: Text.Wrap
    }
    // Whether the second was moved by a fit, and how far, so that a picture
    // moved from where the files place it never passes for one that wasn't.
    Label {
        objectName: lines.prefix + "fit"
        Layout.fillWidth: true
        // That it is where the files place it goes without saying where
        // there is little room (? lists F); that it was moved never does.
        visible: backend.secondLoaded && (!lines.brief || backend.fitted || backend.fitting)
        readonly property string said: backend.fitting ? qsTr("Fitting to the first by the pictures · F to stop")
            : backend.fitted ? qsTr("Fitted by the pictures: moved %1 mm, turned %2° · F to place by position").arg(lines.number(backend.fitShift, 1)).arg(lines.number(backend.fitAngle, 1))
            : backend.linedUpByCenters ? qsTr("F to fit by the pictures")
            : qsTr("Placed by position · F to fit by the pictures")
        // The longest line here, which fills up where there is little room.
        text: lines.room > 0 ? Stage.line(said, lines.rightToLeft, lines.room) : said
        color: backend.fitted ? "#e0e0e0" : "#a0a0a0"
        horizontalAlignment: lines.alignment
        wrapMode: Text.Wrap
    }
    Label {
        objectName: lines.prefix + "volumeLine"
        Layout.fillWidth: true
        visible: backend.volumeCount > 1
        text: qsTr("Volume %1 of %2 · [ ] to step").arg(lines.number(backend.volume + 1, 0)).arg(lines.number(backend.volumeCount, 0))
        color: "#a0a0a0"
        horizontalAlignment: lines.alignment
        wrapMode: Text.Wrap
    }
}
