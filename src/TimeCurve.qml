import QtQuick
import QtQuick.Controls
import "stage.js" as Stage

// How one voxel's value changes across the volumes of a time series: a small
// curve in the foot of the first scan's pane, in the corner the pointer's
// readout leaves free. It is of the voxel under the pointer, or with the
// pointer off the slices, of the point the planes are cut through. Its
// height is that voxel's own range, so that a small change shows. A click
// goes to the volume under it. Only ever of the first scan: where the pane
// shows the second scan alone, the curve would be the first scan's values
// over a picture of the second, and is put away until the first shows again.
Rectangle {
    id: curve

    // The window: whether the curve is asked for, what its pointer is over,
    // and how it writes a value.
    property var host
    // The pane it is over, and the widest it can be there.
    property Item pane
    property real room: 0
    // The pointer's readout, which the curve moves above where that spans
    // the foot of the pane.
    property Item readout

    readonly property real em: host.em
    readonly property bool shown: host.curveShown && backend.loaded && backend.volumeCount > 1
                                  && !(backend.secondLoaded && backend.compareMode === 2)
    // The voxel last pointed at, kept while the pointer is on the curve
    // itself: reaching for the curve doesn't change what it is of.
    property var held
    readonly property var pointed: host.probed.x !== undefined ? host.probed : area.containsMouse ? held : undefined
    readonly property int voxelX: pointed !== undefined ? pointed.x : backend.pointX
    readonly property int voxelY: pointed !== undefined ? pointed.y : backend.pointY
    readonly property int voxelZ: pointed !== undefined ? pointed.z : backend.pointZ
    // Counted up as a scan opens: the same voxel of another scan has other
    // values, which asking the backend again by itself wouldn't show.
    property int scans: 0
    readonly property var values: shown && scans >= 0 ? backend.valuesAt(voxelX, voxelY, voxelZ) : []
    // The lowest and highest of them, or nothing when none is a number.
    readonly property var range: {
        let low = Infinity, high = -Infinity
        for (const value of values) {
            if (isFinite(value)) {
                low = Math.min(low, value)
                high = Math.max(high, value)
            }
        }
        return low <= high ? [low, high] : []
    }
    readonly property int volume: backend.volume
    readonly property color ink: Stage.lifted(theme.accent)
    // Room around the line for the dot on it.
    readonly property real inset: Math.round(4 * em)

    // The volume at a place across the panel, counted along the line.
    function volumeAt(x) {
        const span = plot.width - 2 * curve.inset
        return Math.round((x - plot.x - curve.inset) / span * (curve.values.length - 1))
    }
    function forget() {
        if (!area.containsMouse && curve.host.probed.x === undefined)
            curve.held = undefined
    }

    objectName: "curve"
    visible: shown
    x: host.rightToLeft ? pane.x + 6 : pane.x + pane.width - width - 6
    y: readout.visible && readout.across ? readout.y - height - 4 : pane.y + pane.height - height - 6
    width: Math.min(room, Math.round(196 * em))
    height: plot.y + plot.height + 6
    radius: Math.min(4, theme.radius)
    color: "#b0000000"

    // Time runs from left to right in any language, as the sides of the
    // patient stay where they are.
    LayoutMirroring.enabled: false
    LayoutMirroring.childrenInherit: true

    Connections {
        target: curve.host
        // The pointer leaves the slice before it is known to be on the
        // curve, so what it pointed at is only forgotten after both.
        function onProbedChanged() {
            if (curve.host.probed.x !== undefined)
                curve.held = curve.host.probed
            else
                Qt.callLater(curve.forget)
        }
    }
    Connections {
        target: backend
        function onScanChanged() {
            curve.held = undefined
            ++curve.scans
        }
    }

    Label {
        id: voxel
        objectName: "curveVoxel"
        x: 6
        y: 4
        width: parent.width - 12
        text: Stage.line(qsTr("Voxel %1, %2, %3").arg(curve.host.number(curve.voxelX + 1, 0)).arg(curve.host.number(curve.voxelY + 1, 0)).arg(curve.host.number(curve.voxelZ + 1, 0)), curve.host.rightToLeft)
        color: "#a0a0a0"
        font.features: { "tnum": 1 }
        horizontalAlignment: curve.host.rightToLeft ? Text.AlignRight : Text.AlignLeft
        // A number cut short would read as another number.
        wrapMode: Text.Wrap
    }
    // The highest value at the top of the line and the lowest at its foot.
    Label {
        id: highest
        objectName: "curveHighest"
        x: 6
        y: plot.y
        width: Math.max(implicitWidth, lowest.implicitWidth)
        text: curve.range.length > 0 ? curve.host.value(curve.range[1]) : ""
        color: "#a0a0a0"
        font.pixelSize: Math.round(11 * curve.em)
        font.features: { "tnum": 1 }
        horizontalAlignment: Text.AlignRight
    }
    Label {
        id: lowest
        objectName: "curveLowest"
        x: 6
        y: plot.y + plot.height - height
        width: highest.width
        text: curve.range.length > 0 ? curve.host.value(curve.range[0]) : ""
        color: "#a0a0a0"
        font.pixelSize: Math.round(11 * curve.em)
        font.features: { "tnum": 1 }
        horizontalAlignment: Text.AlignRight
    }
    Canvas {
        id: plot
        objectName: "curvePlot"
        x: highest.x + highest.width + 6
        y: voxel.y + voxel.height + 4
        width: parent.width - x - 6
        // Low in a low pane, so that it stays clear of the letter at the side.
        height: Math.round(Math.min(52 * curve.em, curve.pane.height / 6))

        onPaint: {
            const ctx = getContext("2d")
            ctx.reset()
            const count = curve.values.length
            if (count < 2 || curve.range.length === 0)
                return
            const low = curve.range[0], high = curve.range[1]
            const across = i => curve.inset + (width - 2 * curve.inset) * i / (count - 1)
            // A voxel that never changes is a level line halfway up.
            const down = value => curve.inset + (height - 2 * curve.inset) * (high > low ? (high - value) / (high - low) : 0.5)

            // The volume that shows: a faint line down, and a dot on the curve.
            const now = Math.round(across(curve.volume)) + 0.5
            ctx.lineWidth = 1
            ctx.strokeStyle = "#70ffffff"
            ctx.beginPath()
            ctx.moveTo(now, 0)
            ctx.lineTo(now, height)
            ctx.stroke()

            ctx.lineWidth = Math.max(1, 1.25 * curve.em)
            ctx.lineJoin = "round"
            ctx.strokeStyle = curve.ink
            ctx.beginPath()
            // A value that is no number leaves a gap.
            let drawing = false
            for (let i = 0; i < count; ++i) {
                const value = curve.values[i]
                if (!isFinite(value)) {
                    drawing = false
                } else if (drawing) {
                    ctx.lineTo(across(i), down(value))
                } else {
                    ctx.moveTo(across(i), down(value))
                    drawing = true
                }
            }
            ctx.stroke()

            const value = curve.values[curve.volume]
            // Light, and ringed in black, to stand out on a line that is
            // dense with volumes.
            if (isFinite(value)) {
                ctx.fillStyle = "#e0e0e0"
                ctx.strokeStyle = "black"
                ctx.lineWidth = Math.max(1, curve.em)
                ctx.beginPath()
                ctx.arc(across(curve.volume), down(value), 3 * curve.em, 0, 2 * Math.PI)
                ctx.fill()
                ctx.stroke()
            }
        }
        onWidthChanged: requestPaint()
        onHeightChanged: requestPaint()
        onVisibleChanged: requestPaint()
    }
    onValuesChanged: plot.requestPaint()
    onVolumeChanged: plot.requestPaint()
    onInkChanged: plot.requestPaint()
    onInsetChanged: plot.requestPaint()

    // Over all of the panel, so that the slice under it takes no click meant
    // for the curve; a press or a drag goes to the volume it is across from.
    MouseArea {
        id: area
        objectName: "curveArea"
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onPressed: mouse => backend.volume = curve.volumeAt(mouse.x)
        onPositionChanged: mouse => {
            if (pressed)
                backend.volume = curve.volumeAt(mouse.x)
        }
        onExited: curve.forget()
    }
}
