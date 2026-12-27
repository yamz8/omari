import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Omari
import "stage.js" as Stage

// One plane of the scan as a picture: the slice, the sides of the patient at
// its edges, and the mouse on it. The window shows one alone, or all three,
// one large and two small, where they are linked: a click points all three
// at one place, and each draws a crosshair through it.
Item {
    id: pane

    // The PlaneView from backend.planes that this pane shows.
    property var planeView
    // The plane's name, shown in the corner when linked.
    property string title
    // Put before the objectName of each part, so that the panes' parts can
    // be told apart: "" names them view and pointer, "pane0." pane0.view.
    property string prefix: ""
    // With the three planes: a left click or drag points, and Shift and a
    // drag changes brightness and contrast.
    property bool linked: false
    property bool crosshairShown: false
    // What a left drag draws: "ruler", "angle", "region", "volume" (which a
    // click grows, and a drag sets the reach of), or "" for nothing.
    property string tool: ""
    // The measurements on the slice that shows, with their labels, as
    // SliceView draws them; what is measured is backend.measurements'.
    property var annotations: []
    // Room around the slice for the letters at its edges.
    property int margin: 36
    // Whether it shows the second scan alone, beside the first's pane,
    // rather than what the plane shows by backend.compareMode.
    property bool showsSecond: false
    // Whether the corner says the title, and for a linked pane its slice:
    // the small panes of the three do, and the second scan's own pane. The
    // large one is the plane the bar below is about.
    property bool captioned: linked
    // Whether the keys act on this pane's plane while it is one of several
    // small ones, as beside the scan in 3D: its title then reads in the
    // accent, where otherwise the large pane is the one.
    property bool current: false
    // What the caption says under the title where it doesn't say the slice,
    // and whether that reads brighter: the second scan's window, and whether
    // the keys change it.
    property string subtitle: ""
    property bool subtitleLit: false
    // How much of the caption shows: it fades in on a pane that is gliding
    // out from under the window's own text.
    property real captionFade: 1
    // A point to mark, in the slice's pixels: where the pointer is in the
    // pane beside this one.
    property bool markerShown: false
    property point marker
    // What else lies over the pane, as rects in its pixels, such as the
    // window's plates of text: the measurements' labels keep clear of them,
    // as of the pane's own letters and caption, where there is room.
    property var covered: []
    // Whether the slice's number has no room for its words here, and whether
    // it goes without them anyway, as when a pane beside this one must: the
    // captions of panes that show together read alike.
    readonly property bool wantsBrief: captioned && linked && sliceWidth.advanceWidth > sliceLabel.room
    property bool briefly: false

    // How far down the letter at the top and the caption reach.
    readonly property real topClear: Math.max(edgeTop.visible ? edgeTop.y + edgeTop.height : 0,
                                              captionPlate.visible ? captionPlate.y + captionPlate.height : 0) + 4
    readonly property real zoom: view.zoom
    // Whether the slice is as it opened, fitted to the patient.
    readonly property bool fitted: view.fitted
    readonly property point offset: view.offset
    readonly property int plane: planeView ? planeView.plane : 0

    // What is under the pointer, from backend.probe; empty when it leaves.
    signal probed(var voxel)
    // The caption was clicked: a small pane asks to be the large one.
    signal chosen()

    function zoomBy(factor) { view.zoomBy(factor, view.width / 2, view.height / 2) }
    function panBy(dx, dy) { view.panBy(dx, dy) }
    function resetZoom() { view.resetZoom() }
    // Paints the slice again as its pane now is.
    function repaint() { view.crosshairChanged() }
    // Shows the same part of the slice as another pane of the same size.
    // One that is fitted is followed by fitting, which gives the same view
    // and stays fitted as the window is resized.
    function follow(other) {
        if (other.fitted)
            view.resetZoom()
        else
            view.setView(other.zoom, other.offset)
    }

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

    // The black the slice is on, so that a pane gliding over another hides
    // it.
    Rectangle {
        anchors.fill: parent
        color: "black"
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
        content: pane.planeView ? pane.planeView.content : Qt.rect(0, 0, 1, 1)
        crosshairVisible: pane.crosshairShown
        crosshair: pane.planeView ? pane.planeView.crosshair : Qt.point(0, 0)
        crosshairColor: Stage.lifted(theme.accent)
        annotations: pane.annotations
        annotationColor: Stage.lifted(theme.accent)
        labelRadius: Math.min(4, theme.radius)
        labelScale: theme.textSize / 12
        avoid: pane.covered.concat([edgeLeft, edgeRight, edgeTop, edgeBottom, captionPlate])
                           .filter(it => it.visible === undefined || it.visible)
                           .map(it => Qt.rect(it.x - view.x, it.y - view.y, it.width, it.height))
        onImageChanged: pointer.requestProbe()
        onZoomChanged: pointer.requestProbe()
        onOffsetChanged: pointer.requestProbe()
        onWidthChanged: pointer.requestProbe()
        onHeightChanged: pointer.requestProbe()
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
        opacity: pane.captionFade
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
            spacing: 2

            Label {
                Layout.fillWidth: true
                objectName: pane.prefix + "title"
                text: pane.title
                color: pane.current ? Stage.lifted(theme.accent) : "#e0e0e0"
                elide: Text.ElideRight
            }
            Label {
                id: sliceLabel
                objectName: pane.prefix + "label"
                Layout.fillWidth: true
                // The second scan's pane shows the slice the bar gives, and
                // says how that scan shows instead.
                visible: pane.linked || pane.subtitle !== ""
                font.features: { "tnum": 1 }
                readonly property string full: pane.planeView ? qsTr("Slice %1 of %2").arg(pane.number(pane.planeView.slice + 1)).arg(pane.number(pane.planeView.sliceCount)) : ""
                // The numbers alone, where a small pane has no room for the
                // words: cut short they would read as other numbers.
                readonly property string brief: pane.planeView ? pane.number(pane.planeView.slice + 1) + " / " + pane.number(pane.planeView.sliceCount) : ""
                readonly property real room: pane.width / 2 - 24 - 12
                // The subtitle breaks at its dots, like the plates' lines.
                text: !pane.linked ? Stage.line(pane.subtitle, Qt.application.layoutDirection === Qt.RightToLeft, room, text => captionMetrics.advanceWidth(text))
                    : pane.wantsBrief || pane.briefly ? brief : full
                color: !pane.linked && pane.subtitleLit ? "#e0e0e0" : "#a0a0a0"
                wrapMode: pane.linked ? Text.NoWrap : Text.Wrap
                elide: pane.linked ? Text.ElideRight : Text.ElideNone
                TextMetrics { id: sliceWidth; font: sliceLabel.font; text: sliceLabel.full }
                FontMetrics { id: captionMetrics; font: sliceLabel.font }
            }
        }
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
        // Whether the press that grows a volume has become a drag, which
        // sets how far the volume reaches from then on.
        property bool reaching: false
        // The measurement a drag draws or adjusts, and which of its handles.
        // It is a place in the list, and follows when a saved volume before
        // it turns out not to fit the scan and is taken out mid-drag.
        property int editing: -1
        readonly property Connections places: Connections {
            target: backend.measurements
            function onDiscarded(index) {
                if (pointer.editing === index)
                    pointer.editing = -1
                else if (pointer.editing > index)
                    --pointer.editing
            }
        }
        property int handle: -1
        property bool overHandle: false
        // How far the wheel has turned towards the next slice, in the
        // eighths of a degree it counts in.
        property real turned: 0

        readonly property var measurements: backend.measurements

        function look(x, y) {
            const at = view.toImage(x, y)
            pane.probed(backend.probe(pane.plane, at.x, at.y))
        }
        // A key or playback can change the slice under a stationary pointer.
        // Read it once the picture and its transform have both settled, and
        // only if this pane still owns the pointer.
        function refreshProbe() {
            if (pointer.visible && pointer.containsMouse)
                pointer.look(pointer.mouseX, pointer.mouseY)
        }
        function requestProbe() {
            if (pointer.visible && pointer.containsMouse)
                Qt.callLater(pointer.refreshProbe)
        }
        // A press with a tool: it places an angle's second arm, picks up a
        // measurement by its label or handle, or starts a new one, which is
        // only made once the pointer has moved, so that a click adds nothing.
        // With the volume tool a click is all it takes: it grows a volume
        // from the voxel under it, unless that is inside one already there,
        // which it selects.
        function pressTool(mouse, at) {
            if (measurements.unfinished >= 0) {
                if (measurements.current.plane === pane.plane)
                    measurements.movePoint(measurements.unfinished, 2, at)
                measurements.unfinished = -1
                return ""
            }
            const hit = view.hit(mouse.x, mouse.y, pane.tool === "volume")
            if (hit.index !== undefined) {
                measurements.selected = hit.index
                editing = hit.index
                handle = hit.handle
                return hit.handle >= 0 ? "handle" : ""
            }
            editing = -1
            if (pane.tool === "volume") {
                start = Qt.point(mouse.x, mouse.y)
                reaching = false
                measurements.grow(pane.plane, pane.planeView.slice, at, pane.showsSecond)
                return "grow"
            }
            // A region is drawn out by its opposite corner, a ruler and an
            // angle by their second point.
            handle = pane.tool === "region" ? 2 : 1
            start = Qt.point(mouse.x, mouse.y)
            startAt = at
            return "draw"
        }
        onPressed: mouse => {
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
            look(mouse.x, mouse.y)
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
            } else if (dragging === "grow") {
                // Away from the press the volume reaches further, back
                // toward it less; a hand that only trembles is a click.
                const far = Math.hypot(mouse.x - start.x, mouse.y - start.y)
                reaching = reaching || far >= 4
                if (reaching)
                    measurements.growTo(far)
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
            if (dragging === "grow")
                measurements.growEnd()
            // What this drag changed is one change to take back.
            measurements.settle()
            dragging = ""
        }
        // A press taken away, as when its pane goes while it is held, never
        // releases: what it was growing ends as it would have.
        onCanceled: {
            if (dragging === "grow")
                measurements.growEnd()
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
                    backend.stepPlane(pane.plane, slices)
            }
            look(wheel.x, wheel.y)
        }
    }

    // A click on a small pane's caption makes its plane the large one. Over
    // the pointer's own area, which would take the click for the slice.
    MouseArea {
        objectName: pane.prefix + "captionArea"
        x: captionPlate.x
        y: captionPlate.y
        width: captionPlate.width
        height: captionPlate.height
        visible: captionPlate.visible && pane.linked
        cursorShape: Qt.PointingHandCursor
        onClicked: pane.chosen()
    }
}
