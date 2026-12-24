import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Omari
import "stage.js" as Stage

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
    // What a left drag draws: "ruler", "angle", "region", or "" for nothing.
    property string tool: ""
    // The measurements on the slice that shows, with their labels, as
    // SliceView draws them; what is measured is backend.measurements'.
    property var annotations: []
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
    // What else lies over the pane, as rects in its pixels, such as the
    // window's plates of text: the measurements' labels keep clear of them,
    // as of the pane's own letters and caption, where there is room.
    property var covered: []

    // How far down the letter at the top and the caption reach.
    readonly property real topClear: Math.max(edgeTop.visible ? edgeTop.y + edgeTop.height : 0,
                                              captionPlate.visible ? captionPlate.y + captionPlate.height : 0) + 4
    readonly property real zoom: view.zoom
    readonly property point offset: view.offset
    readonly property int plane: planeView ? planeView.plane : 0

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
        // Read so that whatever shows the number follows a switch of language.
        void translator.language
        return Number(value).toLocaleString(Qt.locale(), 'f', 0)
    }

    SliceView {
        id: view
        objectName: pane.prefix + "view"
        // All of the pane, so that a zoomed slice runs to its edges; fitted,
        // the slice leaves this margin around it.
        anchors.fill: parent
        margin: pane.margin
        image: pane.planeView ? (pane.showsSecond ? pane.planeView.secondImage : pane.planeView.image) : undefined
        aspect: pane.planeView ? pane.planeView.aspect : 1
        crosshairVisible: pane.crosshairShown
        crosshair: pane.planeView ? pane.planeView.crosshair : Qt.point(0, 0)
        crosshairColor: Stage.lifted(theme.accent)
        annotations: pane.annotations
        annotationColor: Stage.lifted(theme.accent)
        labelRadius: Math.min(4, theme.radius)
        avoid: pane.covered.concat([edgeLeft, edgeRight, edgeTop, edgeBottom, captionPlate])
                           .filter(it => it.visible === undefined || it.visible)
                           .map(it => Qt.rect(it.x - view.x, it.y - view.y, it.width, it.height))
    }

    // The letters at the sides are halfway down, or just below whatever
    // covers that place, such as a tall plate of text.
    function dodge(x, width, height) {
        let y = (pane.height - height) / 2
        for (const r of pane.covered)
            if (x < r.x + r.width && r.x < x + width && y < r.y + r.height && r.y < y + height)
                y = Math.max(y, r.y + r.height + 4)
        return Math.min(y, pane.height - height)
    }

    Label { id: edgeLeft; objectName: pane.prefix + "edgeLeft"; anchors.left: parent.left; y: pane.dodge(x, width, height); anchors.margins: 8; text: pane.planeView ? pane.planeView.leftEdge : ""; color: "#d0d0d0"; font.bold: true; padding: 4; visible: text !== ""; background: Rectangle { color: "#b0000000"; radius: Math.min(4, theme.radius) } }
    Label { id: edgeRight; objectName: pane.prefix + "edgeRight"; anchors.right: parent.right; y: pane.dodge(x, width, height); anchors.margins: 8; text: pane.planeView ? pane.planeView.rightEdge : ""; color: "#d0d0d0"; font.bold: true; padding: 4; visible: text !== ""; background: Rectangle { color: "#b0000000"; radius: Math.min(4, theme.radius) } }
    Label { id: edgeTop; objectName: pane.prefix + "edgeTop"; anchors.top: parent.top; anchors.horizontalCenter: parent.horizontalCenter; anchors.margins: 6; text: pane.planeView ? pane.planeView.topEdge : ""; color: "#d0d0d0"; font.bold: true; padding: 4; visible: text !== ""; background: Rectangle { color: "#b0000000"; radius: Math.min(4, theme.radius) } }
    Label { id: edgeBottom; objectName: pane.prefix + "edgeBottom"; anchors.bottom: parent.bottom; anchors.horizontalCenter: parent.horizontalCenter; anchors.margins: 6; text: pane.planeView ? pane.planeView.bottomEdge : ""; color: "#d0d0d0"; font.bold: true; padding: 4; visible: text !== ""; background: Rectangle { color: "#b0000000"; radius: Math.min(4, theme.radius) } }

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
        border.color: Stage.lifted(theme.accent)
    }

    // The plane and its slice, in the corner the edge letters leave free.
    Rectangle {
        id: captionPlate
        objectName: pane.prefix + "caption"
        visible: pane.captioned
        anchors.left: parent.left
        anchors.top: parent.top
        // Beside the first scan's plate it keeps that plate's measures, so
        // that the two names stand in line.
        readonly property bool beside: !pane.linked
        anchors.margins: beside ? 8 : 6
        width: Math.min(parent.width / 2 - 24, caption.implicitWidth + (beside ? 16 : 12))
        height: caption.implicitHeight + (beside ? 12 : 8)
        radius: Math.min(4, theme.radius)
        color: "#b0000000"

        // A layout, not a Column: its implicit width is its widest line's,
        // which the plate is sized by.
        ColumnLayout {
            id: caption
            anchors.fill: parent
            anchors.leftMargin: captionPlate.beside ? 8 : 6
            anchors.rightMargin: captionPlate.beside ? 8 : 6
            anchors.topMargin: captionPlate.beside ? 6 : 4
            anchors.bottomMargin: captionPlate.beside ? 6 : 4
            spacing: captionPlate.beside ? 2 : 0

            Label {
                Layout.fillWidth: true
                text: pane.title
                color: pane.active ? Stage.lifted(theme.accent) : "#e0e0e0"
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
        border.color: Stage.lifted(theme.accent)
        opacity: 0.6
    }

    // The wheel walks the slices, or zooms with Ctrl held. A left drag
    // changes how the intensities show, up for brighter and right for more
    // contrast, as radiology viewers do; linked, it points instead, and
    // changes them with Shift held. With a tool, it draws a measurement
    // instead, or drags a handle of one, and a click on a measurement's
    // label or handle selects it. The right or middle button moves a zoomed
    // slice about.
    MouseArea {
        id: pointer
        objectName: pane.prefix + "pointer"
        anchors.fill: view
        acceptedButtons: Qt.LeftButton | Qt.RightButton | Qt.MiddleButton
        hoverEnabled: true
        cursorShape: overHandle ? Qt.SizeAllCursor : pane.tool !== "" || pane.linked ? Qt.CrossCursor : Qt.ArrowCursor
        property point last
        // What the drag does: "draw", "handle", "point", "window" or "pan",
        // or "" for nothing.
        property string dragging: ""
        // Where a drawing drag started, in the item's pixels and the slice's.
        property point start
        property point startAt
        // The measurement a drag draws or adjusts, and which of its handles.
        property int editing: -1
        property int handle: -1
        property bool overHandle: false
        // How far the wheel has turned towards the next slice, in the
        // eighths of a degree it counts in.
        property real turned: 0

        readonly property var measurements: backend.measurements

        function activate() {
            if (pane.linked)
                backend.plane = pane.plane
        }
        function look(mouse) {
            const at = view.toImage(mouse.x, mouse.y)
            pane.probed(backend.probe(pane.plane, at.x, at.y))
        }
        // A press with a tool: it places an angle's second arm, picks up a
        // measurement by its label or handle, or starts a new one, which is
        // only made once the pointer has moved, so that a click adds nothing.
        function pressTool(mouse, at) {
            if (measurements.unfinished >= 0) {
                if (measurements.current.plane === pane.plane)
                    measurements.movePoint(measurements.unfinished, 2, at)
                measurements.unfinished = -1
                return ""
            }
            const hit = view.hit(mouse.x, mouse.y)
            if (hit.index !== undefined) {
                measurements.selected = hit.index
                editing = hit.index
                handle = hit.handle
                return hit.handle >= 0 ? "handle" : ""
            }
            editing = -1
            // A region is drawn out by its opposite corner, a ruler and an
            // angle by their second point.
            handle = pane.tool === "region" ? 2 : 1
            start = Qt.point(mouse.x, mouse.y)
            startAt = at
            return "draw"
        }
        onEntered: activate()
        onPressed: mouse => {
            activate()
            last = Qt.point(mouse.x, mouse.y)
            const at = view.toImage(mouse.x, mouse.y)
            if (mouse.button !== Qt.LeftButton)
                dragging = "pan"
            else if (pane.tool !== "")
                dragging = pressTool(mouse, at)
            else if (pane.linked && !(mouse.modifiers & Qt.ShiftModifier))
                dragging = "point"
            else
                dragging = "window"
            if (dragging === "point")
                backend.pointAt(pane.plane, at.x, at.y)
        }
        onPositionChanged: mouse => {
            look(mouse)
            const at = view.toImage(mouse.x, mouse.y)
            const circle = (mouse.modifiers & Qt.ShiftModifier) !== 0
            if (!pressed) {
                // An angle's second arm follows the pointer until a click.
                if (measurements.unfinished >= 0 && measurements.current.plane === pane.plane)
                    measurements.movePoint(measurements.unfinished, 2, at)
                const hit = pane.tool !== "" ? view.hit(mouse.x, mouse.y) : ({})
                overHandle = hit.handle !== undefined && hit.handle >= 0
                return
            }
            if (dragging === "draw") {
                if (editing < 0) {
                    if (Math.hypot(mouse.x - start.x, mouse.y - start.y) < 4)
                        return
                    editing = measurements.add(pane.tool, pane.plane, pane.planeView.slice, [startAt])
                }
                // While its first arm is drawn, an angle's second lies on it.
                if (pane.tool === "angle")
                    measurements.movePoint(editing, 2, at)
                measurements.movePoint(editing, handle, at, circle)
            } else if (dragging === "handle") {
                measurements.movePoint(editing, handle, at, circle)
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
        onReleased: {
            // An angle's first arm is down; its second follows the pointer.
            if (dragging === "draw" && editing >= 0 && pane.tool === "angle")
                measurements.unfinished = editing
            // What this drag changed is one change to take back.
            measurements.settle()
            dragging = ""
        }
        onExited: {
            turned = 0
            pane.probed({})
        }
        // A notch of a mouse wheel is 120. A touchpad, or a finer wheel,
        // sends many small turns instead, which add up to a notch, and may
        // move sideways, which is no turn at all.
        onWheel: wheel => {
            activate()
            const turn = wheel.angleDelta.y
            if (turn === 0)
                return
            if (wheel.modifiers & Qt.ControlModifier) {
                turned = 0
                view.zoomBy(Math.pow(1.25, turn / 120), wheel.x, wheel.y)
            } else {
                // Turning back starts over, rather than first undoing a part.
                if (turned * turn < 0)
                    turned = 0
                turned += turn
                const slices = Math.trunc(turned / 120)
                turned -= slices * 120
                if (slices !== 0)
                    backend.step(slices)
            }
            look(wheel)
        }
    }
}
