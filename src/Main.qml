import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import Omari

ApplicationWindow {
    id: win
    width: 960
    height: 720
    minimumWidth: 720
    minimumHeight: 600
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
    // Whether a drag draws a ruler rather than changing brightness and contrast.
    property bool measuring: false
    // The ruler, in the pixels of the slice it was drawn on. It shows only
    // on that slice, and comes back when the view returns there.
    property bool ruled: false
    property point rulerStart
    property point rulerEnd
    property int rulerPlane: 0
    property int rulerSlice: 0
    // What is under the pointer: a map from backend.probe, empty off the slice.
    property var probed: ({})
    // What was just saved, shown for a few seconds.
    property string notice: ""
    // A plane's slices are its own, so each starts fitted to the window.
    readonly property int plane: backend.plane
    onPlaneChanged: view.resetZoom()

    // A series' name: its description, or its number when it has none.
    function seriesName(series) {
        return series.description !== "" ? series.description : qsTr("Series %1").arg(win.number(series.number, 0))
    }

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
        case "ffmpeg": return qsTr("Reading %1 images needs ffmpeg, which isn't installed.").arg(detail)
        case "save": return qsTr("Couldn't save %1.").arg(detail)
        case "picker": return detail
        default: return qsTr("That isn't a NIfTI or DICOM scan.")
        }
    }

    Connections {
        target: backend
        function onScanChanged() {
            win.playing = false
            win.ruled = false
            win.probed = ({})
            view.resetZoom()
        }
        function onSaved(fileName) {
            win.notice = qsTr("Saved %1").arg(fileName)
            noticeTimer.restart()
        }
    }

    Timer { id: noticeTimer; interval: 4000; onTriggered: win.notice = "" }

    // Playing stops while the window is in the background.
    Timer {
        interval: 80
        repeat: true
        running: win.playing && win.active && backend.loaded
        onTriggered: backend.advance()
    }

    // A modal popup takes the window's shortcuts away while it is open, so
    // these only ever act on the scan.
    readonly property bool viewing: backend.loaded

    Shortcut { sequence: "?"; onActivated: help.open() }
    Shortcut { sequence: "Q"; onActivated: Qt.quit() }
    Shortcut { sequence: "O"; onActivated: backend.chooseScan() }
    Shortcut {
        sequence: "Space"
        onActivated: backend.loaded ? win.playing = !win.playing : backend.chooseScan()
    }
    Shortcut { sequence: "1"; enabled: win.viewing; onActivated: backend.plane = 0 }
    Shortcut { sequence: "2"; enabled: win.viewing; onActivated: backend.plane = 1 }
    Shortcut { sequence: "3"; enabled: win.viewing; onActivated: backend.plane = 2 }
    Shortcut { sequence: "Tab"; enabled: win.viewing; onActivated: backend.plane = (backend.plane + 1) % 3 }
    Shortcut { sequences: ["Up", "K"]; enabled: win.viewing; onActivated: backend.step(1) }
    Shortcut { sequences: ["Down", "J"]; enabled: win.viewing; onActivated: backend.step(-1) }
    Shortcut { sequence: "PgUp"; enabled: win.viewing; onActivated: backend.step(10) }
    Shortcut { sequence: "PgDown"; enabled: win.viewing; onActivated: backend.step(-10) }
    Shortcut { sequence: "Home"; enabled: win.viewing; onActivated: backend.slice = 0 }
    Shortcut { sequence: "End"; enabled: win.viewing; onActivated: backend.slice = backend.sliceCount - 1 }
    Shortcut { sequence: "B"; enabled: win.viewing; onActivated: backend.brighten(0.05) }
    Shortcut { sequence: "Shift+B"; enabled: win.viewing; onActivated: backend.brighten(-0.05) }
    Shortcut { sequence: "C"; enabled: win.viewing; onActivated: backend.sharpen(1.1) }
    Shortcut { sequence: "Shift+C"; enabled: win.viewing; onActivated: backend.sharpen(1 / 1.1) }
    Shortcut { sequence: "R"; enabled: win.viewing; onActivated: backend.resetWindow() }
    Shortcut { sequence: "+"; enabled: win.viewing; onActivated: view.zoomBy(1.25, view.width / 2, view.height / 2) }
    // The same key without Shift, on most layouts.
    Shortcut { sequence: "="; enabled: win.viewing; onActivated: view.zoomBy(1.25, view.width / 2, view.height / 2) }
    Shortcut { sequence: "-"; enabled: win.viewing; onActivated: view.zoomBy(0.8, view.width / 2, view.height / 2) }
    Shortcut { sequence: "0"; enabled: win.viewing; onActivated: view.resetZoom() }
    Shortcut { sequence: "Shift+Left"; enabled: win.viewing; onActivated: view.panBy(60, 0) }
    Shortcut { sequence: "Shift+Right"; enabled: win.viewing; onActivated: view.panBy(-60, 0) }
    Shortcut { sequence: "Shift+Up"; enabled: win.viewing; onActivated: view.panBy(0, 60) }
    Shortcut { sequence: "Shift+Down"; enabled: win.viewing; onActivated: view.panBy(0, -60) }
    Shortcut { sequence: "["; enabled: win.viewing && backend.volumeCount > 1; onActivated: backend.volume = backend.volume - 1 }
    Shortcut { sequence: "]"; enabled: win.viewing && backend.volumeCount > 1; onActivated: backend.volume = backend.volume + 1 }
    Shortcut { sequence: "M"; enabled: win.viewing; onActivated: win.measuring = !win.measuring }
    Shortcut { sequence: "E"; enabled: win.viewing; onActivated: backend.exportSlice() }
    Shortcut { sequence: "S"; enabled: win.viewing && backend.series.length > 1; onActivated: seriesList.open() }
    Shortcut { sequence: "I"; enabled: win.viewing; onActivated: details.open() }
    // Escape puts the ruler away, first the ruler and then the mode.
    Shortcut {
        sequence: "Escape"
        enabled: win.viewing && (win.measuring || win.ruled)
        onActivated: win.ruled ? win.ruled = false : win.measuring = false
    }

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
                        rulerVisible: win.ruled && win.rulerPlane === backend.plane && win.rulerSlice === backend.slice
                        rulerStart: win.rulerStart
                        rulerEnd: win.rulerEnd
                        rulerColor: theme.accent
                        rulerLabel: qsTr("%1 mm").arg(win.number(backend.distance(win.rulerStart.x, win.rulerStart.y, win.rulerEnd.x, win.rulerEnd.y), 1))
                    }

                    Label { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter; anchors.margins: 8; text: backend.leftEdge; color: "#d0d0d0"; font.bold: true; padding: 4; background: Rectangle { color: "#b0000000"; radius: Math.min(4, theme.radius) } }
                    Label { anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter; anchors.margins: 8; text: backend.rightEdge; color: "#d0d0d0"; font.bold: true; padding: 4; background: Rectangle { color: "#b0000000"; radius: Math.min(4, theme.radius) } }
                    Label { anchors.top: parent.top; anchors.horizontalCenter: parent.horizontalCenter; anchors.margins: 6; text: backend.topEdge; color: "#d0d0d0"; font.bold: true; padding: 4; background: Rectangle { color: "#b0000000"; radius: Math.min(4, theme.radius) } }
                    Label { anchors.bottom: parent.bottom; anchors.horizontalCenter: parent.horizontalCenter; anchors.margins: 6; text: backend.bottomEdge; color: "#d0d0d0"; font.bold: true; padding: 4; background: Rectangle { color: "#b0000000"; radius: Math.min(4, theme.radius) } }

                    // The wheel walks the slices, or zooms with Ctrl held. A
                    // drag changes how the intensities show, up for brighter
                    // and right for more contrast, as radiology viewers do;
                    // while measuring it draws the ruler. The right or middle
                    // button moves a zoomed slice about.
                    MouseArea {
                        id: pointer
                        objectName: "pointer"
                        anchors.fill: view
                        acceptedButtons: Qt.LeftButton | Qt.RightButton | Qt.MiddleButton
                        hoverEnabled: true
                        cursorShape: win.measuring ? Qt.CrossCursor : Qt.ArrowCursor
                        property point last
                        property bool drawing: false

                        function look(mouse) {
                            const at = view.toImage(mouse.x, mouse.y)
                            win.probed = backend.probe(at.x, at.y)
                        }
                        onPressed: mouse => {
                            last = Qt.point(mouse.x, mouse.y)
                            drawing = win.measuring && mouse.button === Qt.LeftButton
                            if (drawing) {
                                win.rulerStart = view.toImage(mouse.x, mouse.y)
                                win.rulerEnd = win.rulerStart
                                win.rulerPlane = backend.plane
                                win.rulerSlice = backend.slice
                                win.ruled = true
                            }
                        }
                        onPositionChanged: mouse => {
                            look(mouse)
                            if (!pressed)
                                return
                            if (drawing) {
                                win.rulerEnd = view.toImage(mouse.x, mouse.y)
                            } else if (pressedButtons & Qt.LeftButton) {
                                backend.brighten((last.y - mouse.y) / 400)
                                backend.sharpen(Math.pow(2, (mouse.x - last.x) / 200))
                            } else {
                                view.panBy(mouse.x - last.x, mouse.y - last.y)
                            }
                            last = Qt.point(mouse.x, mouse.y)
                        }
                        onReleased: drawing = false
                        onExited: win.probed = ({})
                        onWheel: wheel => {
                            if (wheel.modifiers & Qt.ControlModifier)
                                view.zoomBy(wheel.angleDelta.y > 0 ? 1.25 : 0.8, wheel.x, wheel.y)
                            else
                                backend.step(wheel.angleDelta.y > 0 ? 1 : -1)
                            look(wheel)
                        }
                    }
                }

                // What is open, in a corner of the picture, on a dark plate so it
                // reads over a zoomed slice. The alignment is
                // written out so that mirroring flips it with the corner.
                Rectangle {
                    visible: backend.loaded
                    anchors.left: parent.left
                    anchors.top: parent.top
                    anchors.margins: 8
                    width: Math.min(parent.width / 2 - 40, about.implicitWidth + 16)
                    height: about.implicitHeight + 12
                    radius: Math.min(4, theme.radius)
                    color: "#b0000000"

                    ColumnLayout {
                    id: about
                    anchors.fill: parent
                    anchors.leftMargin: 8
                    anchors.rightMargin: 8
                    anchors.topMargin: 6
                    anchors.bottomMargin: 6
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
                    Label {
                        objectName: "seriesLine"
                        Layout.fillWidth: true
                        visible: backend.series.length > 1
                        text: qsTr("Series %1 of %2 · S to choose").arg(win.number(backend.seriesIndex + 1, 0)).arg(win.number(backend.series.length, 0))
                        color: "#a0a0a0"
                        horizontalAlignment: Text.AlignLeft
                        elide: Text.ElideRight
                    }
                    Label {
                        objectName: "volumeLine"
                        Layout.fillWidth: true
                        visible: backend.volumeCount > 1
                        text: qsTr("Volume %1 of %2 · [ ] to step").arg(win.number(backend.volume + 1, 0)).arg(win.number(backend.volumeCount, 0))
                        color: "#a0a0a0"
                        horizontalAlignment: Text.AlignLeft
                        elide: Text.ElideRight
                    }
                }
                }

                // How it is shown, and what is under the pointer, in the
                // opposite corner.
                Rectangle {
                    visible: backend.loaded
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: 8
                    width: Math.min(parent.width / 2 - 40, showing.implicitWidth + 16)
                    height: showing.implicitHeight + 12
                    radius: Math.min(4, theme.radius)
                    color: "#b0000000"

                    ColumnLayout {
                    id: showing
                    anchors.fill: parent
                    anchors.leftMargin: 8
                    anchors.rightMargin: 8
                    anchors.topMargin: 6
                    anchors.bottomMargin: 6
                    spacing: 2

                    Label {
                        objectName: "window"
                        Layout.fillWidth: true
                        text: qsTr("Window %1 · Level %2").arg(win.number(backend.windowWidth, 0)).arg(win.number(backend.windowLevel, 0))
                        color: "#a0a0a0"
                        horizontalAlignment: Text.AlignRight
                        elide: Text.ElideLeft
                    }
                    Label {
                        objectName: "zoom"
                        Layout.fillWidth: true
                        visible: view.zoom > 1
                        text: qsTr("Zoom %1%").arg(win.number(view.zoom * 100, 0))
                        color: "#a0a0a0"
                        horizontalAlignment: Text.AlignRight
                    }
                    Label {
                        objectName: "probe"
                        Layout.fillWidth: true
                        visible: win.probed.value !== undefined
                        text: visible ? qsTr("Voxel %1, %2, %3 · Value %4").arg(win.number(win.probed.x + 1, 0)).arg(win.number(win.probed.y + 1, 0)).arg(win.number(win.probed.z + 1, 0)).arg(win.number(win.probed.value, Number.isInteger(win.probed.value) ? 0 : 2)) : ""
                        color: "#e0e0e0"
                        horizontalAlignment: Text.AlignRight
                        elide: Text.ElideLeft
                    }
                    Label {
                        objectName: "measuring"
                        Layout.fillWidth: true
                        visible: win.measuring
                        text: qsTr("Measuring: drag to draw a ruler")
                        color: theme.accent
                        font.bold: true
                        horizontalAlignment: Text.AlignRight
                        elide: Text.ElideLeft
                    }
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

                // Why the last open or save failed, or what was just saved, over
                // whatever is showing.
                Rectangle {
                    visible: errorLabel.text !== ""
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: 36
                    width: Math.min(parent.width - 64, errorLabel.implicitWidth + 32)
                    height: errorLabel.height + 20
                    radius: theme.radius
                    color: theme.background
                    border.color: backend.error !== "" ? (theme.colors.red || theme.accent) : theme.colors.selection

                    Label {
                        id: errorLabel
                        objectName: "error"
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.margins: 16
                        horizontalAlignment: Text.AlignHCenter
                        // The language is passed so the sentence is rebuilt on a switch.
                        text: backend.error !== "" ? win.errorText(backend.error, backend.errorDetail, translator.language) : win.notice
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
            spacing: 5
            // A popup is not an Item and doesn't inherit the window's
            // mirroring, so its content opts in.
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            Shortcut { sequence: "?"; enabled: help.opened; onActivated: help.close() }

            Repeater {
                model: [
                    { keys: "O", action: qsTr("Open a scan") },
                    { keys: "S", action: qsTr("Choose another series") },
                    { keys: "I", action: qsTr("Details of the scan: patient, study, acquisition") },
                    { keys: "1  2  3", action: qsTr("Axial, coronal, sagittal") },
                    { keys: "Tab", action: qsTr("Next plane") },
                    { keys: "↑  ↓", action: qsTr("Next or previous slice (also K, J, and the wheel)") },
                    { keys: "PgUp  PgDn", action: qsTr("Ten slices at a time") },
                    { keys: "Home  End", action: qsTr("First or last slice") },
                    { keys: "[  ]", action: qsTr("Previous or next volume of a time series") },
                    { keys: "Space", action: qsTr("Play through the slices, or pause") },
                    { keys: "B  Shift+B", action: qsTr("Brighter or darker (or drag up and down)") },
                    { keys: "C  Shift+C", action: qsTr("More or less contrast (or drag sideways)") },
                    { keys: "R", action: qsTr("Reset brightness and contrast") },
                    { keys: "+  −  0", action: qsTr("Zoom in, zoom out, fit (or Ctrl and the wheel)") },
                    { keys: "Shift+←↑↓→", action: qsTr("Move a zoomed slice (or drag with the right button)") },
                    { keys: "M", action: qsTr("Measure: drag a ruler, Esc to put it away") },
                    { keys: "E", action: qsTr("Save the slice as a picture") },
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

    // The series of the study, to open another. Its keys are shortcuts of
    // its own, which work while it is open and the window's don't.
    Popup {
        id: seriesList
        objectName: "seriesList"
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        padding: 16
        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection
            radius: theme.radius
        }
        onAboutToShow: seriesView.currentIndex = backend.seriesIndex

        ListView {
            id: seriesView
            objectName: "seriesView"
            implicitWidth: Math.min(win.width - 96, 460)
            implicitHeight: Math.min(win.height - 160, contentHeight)
            clip: true
            model: backend.series
            spacing: 2
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            Shortcut { sequences: ["Up", "K"]; enabled: seriesList.opened; onActivated: seriesView.decrementCurrentIndex() }
            Shortcut { sequences: ["Down", "J"]; enabled: seriesList.opened; onActivated: seriesView.incrementCurrentIndex() }
            Shortcut {
                sequences: ["Return", "Enter", "Space"]
                enabled: seriesList.opened
                onActivated: { backend.chooseSeries(seriesView.currentIndex); seriesList.close() }
            }
            Shortcut { sequence: "S"; enabled: seriesList.opened; onActivated: seriesList.close() }

            delegate: Rectangle {
                required property int index
                required property var modelData
                width: ListView.view.width
                height: 52
                radius: Math.min(4, theme.radius)
                color: ListView.isCurrentItem ? theme.colors.selection : "transparent"

                ColumnLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 12
                    anchors.rightMargin: 12
                    anchors.topMargin: 6
                    anchors.bottomMargin: 6
                    spacing: 0

                    Label {
                        Layout.fillWidth: true
                        text: win.seriesName(modelData)
                        font.bold: index === backend.seriesIndex
                        horizontalAlignment: Text.AlignLeft
                        elide: Text.ElideRight
                    }
                    Label {
                        Layout.fillWidth: true
                        text: qsTr("%Ln images", "", modelData.images) + " · " + qsTr("%1 × %2").arg(win.number(modelData.columns, 0)).arg(win.number(modelData.rows, 0))
                        opacity: 0.7
                        horizontalAlignment: Text.AlignLeft
                        elide: Text.ElideRight
                    }
                }
                MouseArea {
                    anchors.fill: parent
                    onClicked: { backend.chooseSeries(index); seriesList.close() }
                }
            }
        }
    }
    ScanDetails { id: details }
}
