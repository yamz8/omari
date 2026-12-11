import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Omari

// One plane of the scan as a picture: the slice, the sides of the patient at
// its edges, and the mouse on it. The window shows one alone, or three in a
// grid where they are linked: a click points all three at one place, and
// each draws a crosshair through it.
Item {
    id: pane

    // The PlaneView from backend.planes that this pane shows.
    property var planeView
    // The plane's name, shown in the corner when linked.
    property string title
    // Put before the objectName of each part, so that the panes' parts can
    // be told apart: "" names them view and pointer, "pane0." pane0.view.
    property string prefix: ""
    // In the grid: a left click or drag points, Shift and a drag changes
    // brightness and contrast, hovering makes the pane the active one, and
    // the pane says which plane and slice it shows.
    property bool linked: false
    property bool active: false
    property bool crosshairShown: false
    // Whether a left drag draws a ruler; what to draw is the window's.
    property bool measuring: false
    property bool rulerVisible: false
    property point rulerStart
    property point rulerEnd
    property string rulerLabel
    // Room around the slice for the letters at its edges.
    property int margin: 36
    // Whether it shows the second scan alone, beside the first's pane,
    // rather than what the plane shows by backend.compareMode.
    property bool showsSecond: false
    // Whether the corner says the title and the slice; linked panes do.
    property bool captioned: linked
    // A point to mark, in the slice's pixels: where the pointer is in the
    // pane beside this one.
    property bool markerShown: false
    property point marker

    readonly property real zoom: view.zoom
    readonly property point offset: view.offset
    readonly property int plane: planeView ? planeView.plane : 0

    // A ruler is being drawn from start to end, in the slice's pixels.
    signal ruling(point start, point end)
    // What is under the pointer, from backend.probe; empty when it leaves.
    signal probed(var voxel)

    function zoomBy(factor) { view.zoomBy(factor, view.width / 2, view.height / 2) }
    function panBy(dx, dy) { view.panBy(dx, dy) }
    function resetZoom() { view.resetZoom() }
    // Shows the same part of the slice as another pane of the same size.
    function follow(other) { view.setView(other.zoom, other.offset) }

    // A plane's slices are its own, so a pane that turns to another plane
    // starts fitted to it.
    onPlaneChanged: view.resetZoom()

    // Which side of the patient is where is a fact about the picture, so
    // this never mirrors in a right-to-left language.
    LayoutMirroring.enabled: false
    LayoutMirroring.childrenInherit: true

    function number(value) {
        return Number(value).toLocaleString(Qt.locale(translator.language), 'f', 0)
    }

    SliceView {
        id: view
        objectName: pane.prefix + "view"
        anchors.fill: parent
        anchors.margins: pane.margin
        image: pane.planeView ? (pane.showsSecond ? pane.planeView.secondImage : pane.planeView.image) : undefined
        aspect: pane.planeView ? pane.planeView.aspect : 1
        crosshairVisible: pane.crosshairShown
        crosshair: pane.planeView ? pane.planeView.crosshair : Qt.point(0, 0)
        crosshairColor: theme.accent
        rulerVisible: pane.rulerVisible
        rulerStart: pane.rulerStart
        rulerEnd: pane.rulerEnd
        rulerColor: theme.accent
        rulerLabel: pane.rulerLabel
    }

    Label { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter; anchors.margins: 8; text: pane.planeView ? pane.planeView.leftEdge : ""; color: "#d0d0d0"; font.bold: true; padding: 4; visible: text !== ""; background: Rectangle { color: "#b0000000"; radius: Math.min(4, theme.radius) } }
    Label { anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter; anchors.margins: 8; text: pane.planeView ? pane.planeView.rightEdge : ""; color: "#d0d0d0"; font.bold: true; padding: 4; visible: text !== ""; background: Rectangle { color: "#b0000000"; radius: Math.min(4, theme.radius) } }
    Label { anchors.top: parent.top; anchors.horizontalCenter: parent.horizontalCenter; anchors.margins: 6; text: pane.planeView ? pane.planeView.topEdge : ""; color: "#d0d0d0"; font.bold: true; padding: 4; visible: text !== ""; background: Rectangle { color: "#b0000000"; radius: Math.min(4, theme.radius) } }
    Label { anchors.bottom: parent.bottom; anchors.horizontalCenter: parent.horizontalCenter; anchors.margins: 6; text: pane.planeView ? pane.planeView.bottomEdge : ""; color: "#d0d0d0"; font.bold: true; padding: 4; visible: text !== ""; background: Rectangle { color: "#b0000000"; radius: Math.min(4, theme.radius) } }

    // Where a point of the slice is in the pane. fromImage is a function,
    // which no binding follows, so what moves the slice about is passed in
    // too: a binding that calls this is worked out again when any changes.
    function placed(point, zoom, offset, width, height, aspect) {
        return view.fromImage(point.x, point.y)
    }

    // A small ring where the pointer is in the other pane, so the same place
    // can be compared in both.
    Rectangle {
        objectName: pane.prefix + "marker"
        readonly property point at: pane.placed(pane.marker, view.zoom, view.offset, view.width, view.height, view.aspect)
        visible: pane.markerShown
        x: view.x + at.x - width / 2
        y: view.y + at.y - height / 2
        width: 12
        height: 12
        radius: width / 2
        color: "transparent"
        border.width: 2
        border.color: theme.accent
    }

    // The plane and its slice, in the corner the edge letters leave free.
    Rectangle {
        visible: pane.captioned
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.margins: 6
        width: Math.min(parent.width / 2 - 24, caption.implicitWidth + 12)
        height: caption.implicitHeight + 8
        radius: Math.min(4, theme.radius)
        color: "#b0000000"

        // A layout, not a Column: its implicit width is its widest line's,
        // which the plate is sized by.
        ColumnLayout {
            id: caption
            anchors.fill: parent
            anchors.leftMargin: 6
            anchors.rightMargin: 6
            anchors.topMargin: 4
            anchors.bottomMargin: 4
            spacing: 0

            Label {
                Layout.fillWidth: true
                text: pane.title
                color: pane.active ? theme.accent : "#e0e0e0"
                font.bold: true
                elide: Text.ElideRight
            }
            Label {
                objectName: pane.prefix + "label"
                Layout.fillWidth: true
                text: pane.planeView ? qsTr("Slice %1 of %2").arg(pane.number(pane.planeView.slice + 1)).arg(pane.number(pane.planeView.sliceCount)) : ""
                color: "#a0a0a0"
                elide: Text.ElideRight
            }
        }
    }

    // The active pane, which the keys act on, has a quiet outline.
    Rectangle {
        objectName: pane.prefix + "outline"
        anchors.fill: parent
        visible: pane.linked && pane.active
        color: "transparent"
        border.width: 1
        border.color: theme.accent
        opacity: 0.6
    }

    // The wheel walks the slices, or zooms with Ctrl held. A left drag
    // changes how the intensities show, up for brighter and right for more
    // contrast, as radiology viewers do; linked, it points instead, and
    // changes them with Shift held. While measuring it draws the ruler. The
    // right or middle button moves a zoomed slice about.
    MouseArea {
        id: pointer
        objectName: pane.prefix + "pointer"
        anchors.fill: view
        acceptedButtons: Qt.LeftButton | Qt.RightButton | Qt.MiddleButton
        hoverEnabled: true
        cursorShape: pane.measuring || pane.linked ? Qt.CrossCursor : Qt.ArrowCursor
        property point last
        // What the drag does: "rule", "point", "window" or "pan".
        property string dragging: ""
        property point start

        function activate() {
            if (pane.linked)
                backend.plane = pane.plane
        }
        function look(mouse) {
            const at = view.toImage(mouse.x, mouse.y)
            pane.probed(backend.probe(pane.plane, at.x, at.y))
        }
        onEntered: activate()
        onPressed: mouse => {
            activate()
            last = Qt.point(mouse.x, mouse.y)
            const at = view.toImage(mouse.x, mouse.y)
            if (mouse.button !== Qt.LeftButton)
                dragging = "pan"
            else if (pane.measuring)
                dragging = "rule"
            else if (pane.linked && !(mouse.modifiers & Qt.ShiftModifier))
                dragging = "point"
            else
                dragging = "window"
            if (dragging === "rule") {
                start = at
                pane.ruling(start, at)
            } else if (dragging === "point") {
                backend.pointAt(pane.plane, at.x, at.y)
            }
        }
        onPositionChanged: mouse => {
            look(mouse)
            if (!pressed)
                return
            const at = view.toImage(mouse.x, mouse.y)
            if (dragging === "rule") {
                pane.ruling(start, at)
            } else if (dragging === "point") {
                backend.pointAt(pane.plane, at.x, at.y)
            } else if (dragging === "window") {
                backend.brighten((last.y - mouse.y) / 400)
                backend.sharpen(Math.pow(2, (mouse.x - last.x) / 200))
            } else {
                view.panBy(mouse.x - last.x, mouse.y - last.y)
            }
            last = Qt.point(mouse.x, mouse.y)
        }
        onReleased: dragging = ""
        onExited: pane.probed({})
        onWheel: wheel => {
            activate()
            if (wheel.modifiers & Qt.ControlModifier)
                view.zoomBy(wheel.angleDelta.y > 0 ? 1.25 : 0.8, wheel.x, wheel.y)
            else
                backend.step(wheel.angleDelta.y > 0 ? 1 : -1)
            look(wheel)
        }
    }
}
