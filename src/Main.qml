import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import Omari

ApplicationWindow {
    id: win
    width: 960
    height: 720
    minimumWidth: 640
    minimumHeight: 460
    visible: true
    title: backend.loaded ? backend.fileName + " — Omari" : "Omari"
    color: theme.background

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    // Whether the slices are being played through, like a film.
    property bool playing: false
    readonly property var planes: [qsTr("Axial"), qsTr("Coronal"), qsTr("Sagittal")]

    // A number in the user's language, with as many decimals as it needs.
    function number(value, decimals) {
        return Number(value).toLocaleString(Qt.locale(translator.language), 'f', decimals)
    }

    // The backend says why an open failed as a code, so that the sentence
    // follows the language.
    function errorText(code, detail, language) {
        switch (code) {
        case "": return ""
        case "missing": return qsTr("Can't read %1.").arg(detail)
        case "compressed": return qsTr("This DICOM file is compressed with %1, which Omari can't read yet.").arg(detail)
        case "color": return qsTr("This DICOM file holds a color image, not a scan.")
        case "unsupported": return qsTr("Omari can't read %1 files yet.").arg(detail)
        case "truncated": return qsTr("The scan is cut short or damaged.")
        case "empty-folder": return qsTr("No DICOM images were found in %1.").arg(detail)
        case "picker": return detail
        default: return qsTr("That isn't a NIfTI or DICOM scan.")
        }
    }

    Connections {
        target: backend
        function onScanChanged() { win.playing = false }
    }

    // Playing stops while the window is in the background.
    Timer {
        interval: 80
        repeat: true
        running: win.playing && win.active && backend.loaded
        onTriggered: backend.advance()
    }

    Shortcut { sequence: "?"; onActivated: help.opened ? help.close() : help.open() }
    Shortcut { sequence: "Q"; onActivated: Qt.quit() }
    Shortcut { sequence: "O"; onActivated: backend.chooseScan() }
    Shortcut {
        sequence: "Space"
        onActivated: backend.loaded ? win.playing = !win.playing : backend.chooseScan()
    }
    Shortcut { sequence: "1"; enabled: backend.loaded; onActivated: backend.plane = 0 }
    Shortcut { sequence: "2"; enabled: backend.loaded; onActivated: backend.plane = 1 }
    Shortcut { sequence: "3"; enabled: backend.loaded; onActivated: backend.plane = 2 }
    Shortcut { sequence: "Tab"; enabled: backend.loaded; onActivated: backend.plane = (backend.plane + 1) % 3 }
    Shortcut { sequences: ["Up", "K"]; enabled: backend.loaded; onActivated: backend.step(1) }
    Shortcut { sequences: ["Down", "J"]; enabled: backend.loaded; onActivated: backend.step(-1) }
    Shortcut { sequence: "PgUp"; enabled: backend.loaded; onActivated: backend.step(10) }
    Shortcut { sequence: "PgDown"; enabled: backend.loaded; onActivated: backend.step(-10) }
    Shortcut { sequence: "Home"; enabled: backend.loaded; onActivated: backend.slice = 0 }
    Shortcut { sequence: "End"; enabled: backend.loaded; onActivated: backend.slice = backend.sliceCount - 1 }
    Shortcut { sequence: "B"; enabled: backend.loaded; onActivated: backend.brighten(0.05) }
    Shortcut { sequence: "Shift+B"; enabled: backend.loaded; onActivated: backend.brighten(-0.05) }
    Shortcut { sequence: "C"; enabled: backend.loaded; onActivated: backend.sharpen(1.1) }
    Shortcut { sequence: "Shift+C"; enabled: backend.loaded; onActivated: backend.sharpen(1 / 1.1) }
    Shortcut { sequence: "R"; enabled: backend.loaded; onActivated: backend.resetWindow() }

    // Right-to-left languages mirror the window; the Translator sets the
    // application's layout direction.
    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        ColumnLayout {
            anchors.fill: parent
            spacing: 0

            // The scan, on black whatever the theme: gray levels can only be
            // judged against it.
            Rectangle {
                id: stage
                Layout.fillWidth: true
                Layout.fillHeight: true
                color: backend.loaded ? "black" : theme.background

                DropArea {
                    anchors.fill: parent
                    onDropped: drop => { if (drop.hasUrls) backend.open(drop.urls[0]) }
                }

                // Which side of the patient is where is a fact about the
                // picture, so this part never mirrors.
                Item {
                    anchors.fill: parent
                    visible: backend.loaded
                    LayoutMirroring.enabled: false
                    LayoutMirroring.childrenInherit: true

                    SliceView {
                        id: view
                        objectName: "view"
                        anchors.fill: parent
                        anchors.margins: 36
                        image: backend.image
                        aspect: backend.aspect
                    }

                    Label { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter; anchors.margins: 12; text: backend.leftEdge; color: "#b0b0b0"; font.bold: true }
                    Label { anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter; anchors.margins: 12; text: backend.rightEdge; color: "#b0b0b0"; font.bold: true }
                    Label { anchors.top: parent.top; anchors.horizontalCenter: parent.horizontalCenter; anchors.margins: 10; text: backend.topEdge; color: "#b0b0b0"; font.bold: true }
                    Label { anchors.bottom: parent.bottom; anchors.horizontalCenter: parent.horizontalCenter; anchors.margins: 10; text: backend.bottomEdge; color: "#b0b0b0"; font.bold: true }

                    // The wheel walks the slices; a drag changes how the
                    // intensities show, up for brighter and right for more
                    // contrast, as radiology viewers do.
                    WheelHandler {
                        onWheel: event => backend.step(event.angleDelta.y > 0 ? 1 : -1)
                    }
                    DragHandler {
                        target: null
                        property point last
                        onActiveChanged: last = Qt.point(centroid.position.x, centroid.position.y)
                        onCentroidChanged: {
                            if (!active)
                                return
                            backend.brighten((last.y - centroid.position.y) / 400)
                            backend.sharpen(Math.pow(2, (centroid.position.x - last.x) / 200))
                            last = Qt.point(centroid.position.x, centroid.position.y)
                        }
                    }
                }

                // What is open, in a corner of the picture. The alignment is
                // written out so that mirroring flips it with the corner.
                ColumnLayout {
                    visible: backend.loaded
                    anchors.left: parent.left
                    anchors.top: parent.top
                    anchors.margins: 14
                    width: parent.width / 2 - 40
                    spacing: 2

                    Label {
                        objectName: "name"
                        Layout.fillWidth: true
                        text: backend.description !== "" ? backend.description : backend.fileName
                        color: "#e0e0e0"
                        font.bold: true
                        horizontalAlignment: Text.AlignLeft
                        elide: Text.ElideRight
                    }
                    Label {
                        objectName: "size"
                        Layout.fillWidth: true
                        text: qsTr("%1 × %2 × %3 voxels").arg(win.number(backend.columns, 0)).arg(win.number(backend.rows, 0)).arg(win.number(backend.depth, 0))
                        color: "#a0a0a0"
                        horizontalAlignment: Text.AlignLeft
                        elide: Text.ElideRight
                    }
                    Label {
                        Layout.fillWidth: true
                        text: qsTr("%1 × %2 × %3 mm").arg(win.number(backend.spacingX, 2)).arg(win.number(backend.spacingY, 2)).arg(win.number(backend.spacingZ, 2))
                        color: "#a0a0a0"
                        horizontalAlignment: Text.AlignLeft
                        elide: Text.ElideRight
                    }
                }

                // Nothing open yet: say how to open something.
                ColumnLayout {
                    visible: !backend.loaded && !backend.loading
                    anchors.centerIn: parent
                    width: Math.min(parent.width - 64, 520)
                    spacing: 16

                    Label {
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        text: qsTr("Open an MRI scan")
                        font.pixelSize: 28
                        wrapMode: Text.Wrap
                    }
                    Label {
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        text: qsTr("A NIfTI file (.nii, .nii.gz), or any DICOM file of a series. You can also drop a file or a folder here.")
                        // Quieter than the text beside it, and readable on any theme.
                        opacity: 0.7
                        wrapMode: Text.Wrap
                    }
                    Button {
                        id: openButton
                        objectName: "openButton"
                        Layout.alignment: Qt.AlignHCenter
                        text: qsTr("Open")
                        highlighted: true
                        Material.roundedScale: theme.radius
                        focusPolicy: Qt.NoFocus
                        onClicked: backend.chooseScan()
                        // A highlighted button colors its caption by
                        // Material's own rule, which can't read on every accent.
                        contentItem: Label {
                            text: openButton.text
                            font: openButton.font
                            color: theme.accentForeground
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                    }
                }

                BusyIndicator {
                    anchors.centerIn: parent
                    running: backend.loading
                    visible: backend.loading
                }

                // Why the last open failed, over whatever is still showing.
                Rectangle {
                    visible: backend.error !== ""
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: 36
                    width: Math.min(parent.width - 64, errorLabel.implicitWidth + 32)
                    height: errorLabel.height + 20
                    radius: theme.radius
                    color: theme.background
                    border.color: theme.colors.red || theme.accent

                    Label {
                        id: errorLabel
                        objectName: "error"
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.margins: 16
                        horizontalAlignment: Text.AlignHCenter
                        // The language is passed so the sentence is rebuilt on a switch.
                        text: win.errorText(backend.error, backend.errorDetail, translator.language)
                        wrapMode: Text.Wrap
                    }
                }
            }

            // Where in the scan the view is.
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 56
                visible: backend.loaded
                color: theme.background

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 12
                    anchors.rightMargin: 16
                    spacing: 12

                    Row {
                        spacing: 2
                        Repeater {
                            model: win.planes
                            delegate: Rectangle {
                                required property int index
                                required property string modelData
                                readonly property bool current: backend.plane === index
                                width: planeLabel.implicitWidth + 24
                                height: 32
                                radius: Math.min(4, theme.radius)
                                color: current ? theme.accent : "transparent"

                                Label {
                                    id: planeLabel
                                    anchors.centerIn: parent
                                    text: modelData
                                    color: parent.current ? theme.accentForeground : theme.foreground
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    onClicked: backend.plane = index
                                }
                            }
                        }
                    }

                    Slider {
                        objectName: "slider"
                        Layout.fillWidth: true
                        from: 0
                        to: Math.max(1, backend.sliceCount - 1)
                        stepSize: 1
                        value: backend.slice
                        focusPolicy: Qt.NoFocus
                        onMoved: backend.slice = value
                    }

                    Label {
                        objectName: "position"
                        text: qsTr("Slice %1 of %2").arg(win.number(backend.slice + 1, 0)).arg(win.number(backend.sliceCount, 0))
                    }
                    Label {
                        objectName: "window"
                        text: qsTr("Window %1 · Level %2").arg(win.number(backend.windowWidth, 0)).arg(win.number(backend.windowLevel, 0))
                        // Quieter than the text beside it, and readable on any theme.
                        opacity: 0.7
                    }
                }
            }
        }
    }

    Popup {
        id: help
        objectName: "help"
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        padding: 24
        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection
            radius: theme.radius
        }

        ColumnLayout {
            spacing: 8
            // A popup is not an Item and doesn't inherit the window's
            // mirroring, so its content opts in.
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            Repeater {
                model: [
                    { keys: "O", action: qsTr("Open a scan") },
                    { keys: "1  2  3", action: qsTr("Axial, coronal, sagittal") },
                    { keys: "Tab", action: qsTr("Next plane") },
                    { keys: "↑  ↓", action: qsTr("Next or previous slice (also K, J, and the wheel)") },
                    { keys: "PgUp  PgDn", action: qsTr("Ten slices at a time") },
                    { keys: "Home  End", action: qsTr("First or last slice") },
                    { keys: "Space", action: qsTr("Play through the slices, or pause") },
                    { keys: "B  Shift+B", action: qsTr("Brighter or darker (or drag up and down)") },
                    { keys: "C  Shift+C", action: qsTr("More or less contrast (or drag sideways)") },
                    { keys: "R", action: qsTr("Reset brightness and contrast") },
                    { keys: "?", action: qsTr("Show or hide the shortcuts") },
                    { keys: "Q", action: qsTr("Quit") }
                ]
                delegate: RowLayout {
                    required property var modelData
                    spacing: 24

                    Label {
                        Layout.preferredWidth: 110
                        text: modelData.keys
                        color: theme.accent
                        font.bold: true
                    }
                    Label { text: modelData.action }
                }
            }
        }
    }
}
