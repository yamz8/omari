import QtQuick
import QtQuick.Controls
import Omari

// The scan in 3D: its surface, cut open at the point the three planes share,
// on black, as the slices are. A drag turns it, the wheel zooms, and a double
// click turns it back to how it opened. It answers what the window asks of
// the pane the keys act on, as a plane's pane does.
Item {
    id: pane

    // How much of the foot of the pane a plate takes in the corner of the
    // patient's sides, which are then drawn above it.
    property real platesBelow: 0
    // Put before the objectName of each part, as for a plane's pane.
    property string prefix: "solid."
    // Whether the part before the point is cut away, whether the surface is
    // a faint shell rather than solid, and whether it turns by itself.
    property bool cut: true
    property bool glass: false
    property bool spinning: false
    // The size it is drawn at. While the pane glides to another size, the
    // picture it has is scaled into the pane rather than drawn again and
    // again on the way.
    property real settledWidth: width
    property real settledHeight: height

    readonly property real zoom: view.zoom
    // Whether it is as large as it opened.
    readonly property bool fitted: view.zoom === 1
    // Why there is no picture, in a sentence, or nothing.
    readonly property string problem: view.problem === "thin" ? qsTr("This scan is too thin to show in 3D.")
                                    : view.problem === "empty" ? qsTr("There is nothing in this scan to show in 3D.") : ""
    // Nothing of its own reaches down from its top edge.
    readonly property real topClear: 6

    function zoomBy(factor) { view.zoomBy(factor) }
    // The keys that move a zoomed slice turn the scan, as a drag does.
    function panBy(dx, dy) { view.turnBy(dx, dy) }
    function resetZoom() { view.resetView() }

    // Which side of the patient is where is a fact about the picture, so
    // this never mirrors in a right-to-left language.
    LayoutMirroring.enabled: false
    LayoutMirroring.childrenInherit: true

    // Black, as the slices beside it are, whatever the theme.
    Rectangle {
        anchors.fill: parent
        color: "black"
    }

    // The picture that shows, to save it.
    function picture() { return view.picture() }

    SolidView {
        id: view
        objectName: pane.prefix + "view"
        x: (pane.width - width) / 2
        y: (pane.height - height) / 2
        width: pane.settledWidth
        height: pane.settledHeight
        scale: width > 0 && height > 0 && pane.width > 0 && pane.height > 0 ? Math.min(pane.width / width, pane.height / height) : 1
        source: backend
        cut: pane.cut
        glass: pane.glass
        spinning: pane.spinning
        background: "black"
        highlight: theme.accent
        foreground: "#d0d0d0"
        // The letters of the patient's sides keep out of the way of what is
        // said of the voxel under the pointer, which follows the language.
        sidesAtLeft: Qt.application.layoutDirection === Qt.RightToLeft
        sidesAbove: pane.platesBelow
        labelScale: theme.textSize / 12
    }

    Label {
        objectName: pane.prefix + "problem"
        anchors.centerIn: parent
        width: Math.min(parent.width - 48, implicitWidth)
        visible: text !== ""
        text: pane.problem
        color: "#d0d0d0"
        opacity: 0.7
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.Wrap
    }

    BusyIndicator {
        anchors.centerIn: parent
        running: view.busy
        visible: running
    }

    // A drag turns the scan, and with Shift changes brightness and contrast
    // as it does over a plane, which the cut faces follow.
    MouseArea {
        id: pointer
        objectName: pane.prefix + "pointer"
        anchors.fill: view
        acceptedButtons: Qt.LeftButton | Qt.RightButton | Qt.MiddleButton
        cursorShape: pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor
        property point last
        onPressed: mouse => last = Qt.point(mouse.x, mouse.y)
        onPositionChanged: mouse => {
            if (!pressed)
                return
            if (mouse.modifiers & Qt.ShiftModifier) {
                // Of the first scan, which is the one drawn here, whichever
                // scan the planes beside it show.
                backend.brighten((last.y - mouse.y) / 400, 0)
                backend.sharpen(Math.pow(2, (mouse.x - last.x) / 200), 0)
            } else {
                view.turnBy(mouse.x - last.x, mouse.y - last.y)
            }
            last = Qt.point(mouse.x, mouse.y)
        }
        onDoubleClicked: view.resetView()
        // A notch of a mouse wheel is 120; a touchpad sends many small turns.
        onWheel: wheel => {
            if (wheel.angleDelta.y !== 0)
                view.zoomBy(Math.pow(1.25, wheel.angleDelta.y / 120))
        }
    }
}
