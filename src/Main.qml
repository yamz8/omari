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
    // Whether the three planes draw the crosshair through the shared point.
    property bool crosshair: true
    // The pane the keys act on: the single one, or the active plane's in the
    // grid.
    readonly property PlanePane activePane: backend.layout === 1 && panes.count === 3 ? panes.itemAt(backend.plane) as PlanePane : single
    // What the ruler says, in the patient's millimeters.
    readonly property string rulerLabel: qsTr("%1 mm").arg(win.number(backend.distance(win.rulerPlane, win.rulerStart.x, win.rulerStart.y, win.rulerEnd.x, win.rulerEnd.y), 1))

    // A ruler drawn in a pane belongs to that plane and its slice.
    function rule(plane, start, end) {
        win.rulerPlane = plane
        win.rulerSlice = backend.planes[plane].slice
        win.rulerStart = start
        win.rulerEnd = end
        win.ruled = true
    }

    // Says something for a few seconds, in the place a save is announced.
    function tell(text) {
        win.notice = text
        noticeTimer.restart()
    }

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
        case "apart": return qsTr("These scans don't overlap: the second lies wholly outside the first.")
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
            single.resetZoom()
            second.resetZoom()
            for (let i = 0; i < panes.count; ++i)
                (panes.itemAt(i) as PlanePane).resetZoom()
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
    Shortcut { sequence: "+"; enabled: win.viewing; onActivated: win.activePane.zoomBy(1.25) }
    // The same key without Shift, on most layouts.
    Shortcut { sequence: "="; enabled: win.viewing; onActivated: win.activePane.zoomBy(1.25) }
    Shortcut { sequence: "-"; enabled: win.viewing; onActivated: win.activePane.zoomBy(0.8) }
    Shortcut { sequence: "0"; enabled: win.viewing; onActivated: win.activePane.resetZoom() }
    Shortcut { sequence: "Shift+Left"; enabled: win.viewing; onActivated: win.activePane.panBy(60, 0) }
    Shortcut { sequence: "Shift+Right"; enabled: win.viewing; onActivated: win.activePane.panBy(-60, 0) }
    Shortcut { sequence: "Shift+Up"; enabled: win.viewing; onActivated: win.activePane.panBy(0, 60) }
    Shortcut { sequence: "Shift+Down"; enabled: win.viewing; onActivated: win.activePane.panBy(0, -60) }
    Shortcut { sequence: "V"; enabled: win.viewing; onActivated: backend.layout = backend.layout === 1 ? 0 : 1 }
    Shortcut { sequence: "X"; enabled: win.viewing && backend.layout === 1; onActivated: win.crosshair = !win.crosshair }
    // A second scan, to compare with the first: opened, shown in one of four
    // ways, overlaid more or less strongly, and windowed on its own.
    Shortcut { sequence: "Shift+O"; enabled: win.viewing; onActivated: backend.chooseSecondScan() }
    Shortcut {
        sequence: "Shift+S"
        enabled: win.viewing && backend.series.length > 1
        onActivated: { seriesList.forSecond = true; seriesList.open() }
    }
    Shortcut { sequence: "Shift+D"; enabled: win.viewing && (backend.secondLoaded || backend.secondLoading); onActivated: backend.closeSecond() }
    Shortcut {
        sequence: "D"
        enabled: win.viewing
        onActivated: backend.secondLoaded ? backend.cycleCompare() : win.tell(qsTr("Shift+O opens a second scan to compare with this one"))
    }
    Shortcut { sequence: ","; enabled: win.viewing && backend.secondLoaded; onActivated: backend.overlayOpacity = backend.overlayOpacity - 10 }
    Shortcut { sequence: "."; enabled: win.viewing && backend.secondLoaded; onActivated: backend.overlayOpacity = backend.overlayOpacity + 10 }
    Shortcut { sequence: "Shift+H"; enabled: win.viewing && backend.secondLoaded; onActivated: backend.overlayColored = !backend.overlayColored }
    Shortcut { sequence: "Alt+B"; enabled: win.viewing && backend.secondLoaded; onActivated: backend.brighten(0.05, 1) }
    Shortcut { sequence: "Alt+Shift+B"; enabled: win.viewing && backend.secondLoaded; onActivated: backend.brighten(-0.05, 1) }
    Shortcut { sequence: "Alt+C"; enabled: win.viewing && backend.secondLoaded; onActivated: backend.sharpen(1.1, 1) }
    Shortcut { sequence: "Alt+Shift+C"; enabled: win.viewing && backend.secondLoaded; onActivated: backend.sharpen(1 / 1.1, 1) }
    Shortcut { sequence: "Alt+R"; enabled: win.viewing && backend.secondLoaded; onActivated: backend.resetWindow(1) }
    Shortcut { sequence: "["; enabled: win.viewing && backend.volumeCount > 1; onActivated: backend.volume = backend.volume - 1 }
    Shortcut { sequence: "]"; enabled: win.viewing && backend.volumeCount > 1; onActivated: backend.volume = backend.volume + 1 }
    Shortcut { sequence: "M"; enabled: win.viewing; onActivated: win.measuring = !win.measuring }
    Shortcut { sequence: "E"; enabled: win.viewing; onActivated: backend.exportSlice() }
    Shortcut { sequence: "S"; enabled: win.viewing && backend.series.length > 1; onActivated: seriesList.open() }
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

                // The active plane alone, or the three planes in a grid,
                // as backend.layout says.
                StackLayout {
                    anchors.fill: parent
                    visible: backend.loaded
                    currentIndex: backend.layout

                    // StackLayout sizes its pages and ignores their margins,
                    // so each page is a plain Item.
                    Item {
                        id: page
                        // With a second scan side by side, the first's pane
                        // takes the left half and the second's the right, at
                        // one size, so that a zoom and a pan carry over
                        // exactly. Which is which is part of how they are
                        // read, so they are placed by x and never mirror.
                        readonly property bool sideBySide: backend.secondLoaded && backend.compareMode === 0
                        readonly property real gap: 2
                        readonly property real paneWidth: sideBySide ? (width - gap) / 2 : width

                        // The two panes show the same part of the slice.
                        function share(from, to) {
                            if (page.sideBySide)
                                to.follow(from)
                        }
                        onSideBySideChanged: page.share(single, second)

                        // What the pointer is over in either pane. Moving
                        // straight from one pane to the other, the one left
                        // may say so after the other has read its voxel, so
                        // leaving only clears what that pane itself read.
                        function probe(voxel, scan) {
                            if (voxel.x !== undefined)
                                backend.hoveredScan = scan
                            else if (page.sideBySide && backend.hoveredScan !== scan)
                                return
                            win.probed = voxel
                        }

                        PlanePane {
                            id: single
                            x: 0
                            width: page.paneWidth
                            height: page.height
                            planeView: backend.planes[backend.plane]
                            title: win.planes[backend.plane]
                            measuring: win.measuring
                            rulerVisible: win.ruled && win.rulerPlane === single.plane && win.rulerSlice === backend.slice
                            rulerStart: win.rulerStart
                            rulerEnd: win.rulerEnd
                            rulerLabel: win.rulerLabel
                            markerShown: page.sideBySide && backend.hoveredScan === 1 && win.probed.column !== undefined
                            marker: win.probed.column !== undefined ? Qt.point(win.probed.column, win.probed.row) : Qt.point(0, 0)
                            onRuling: (start, end) => win.rule(single.plane, start, end)
                            onProbed: voxel => page.probe(voxel, 0)
                            onZoomChanged: page.share(single, second)
                            onOffsetChanged: page.share(single, second)
                        }

                        Rectangle { x: page.paneWidth; width: page.gap; height: page.height; color: "#2a2a2a"; visible: page.sideBySide }

                        // The second scan alone, titled with its name.
                        PlanePane {
                            id: second
                            objectName: "second"
                            prefix: "second."
                            visible: page.sideBySide
                            x: page.paneWidth + page.gap
                            width: page.paneWidth
                            height: page.height
                            planeView: backend.planes[backend.plane]
                            showsSecond: true
                            captioned: true
                            title: backend.secondName
                            measuring: win.measuring
                            markerShown: page.sideBySide && backend.hoveredScan === 0 && win.probed.column !== undefined
                            marker: win.probed.column !== undefined ? Qt.point(win.probed.column, win.probed.row) : Qt.point(0, 0)
                            onProbed: voxel => page.probe(voxel, 1)
                            onZoomChanged: page.share(second, single)
                            onOffsetChanged: page.share(second, single)
                        }

                        // What is open, in a corner of the picture, on a dark
                        // plate so it reads over a zoomed slice. The alignment
                        // is written out so that mirroring flips it with the
                        // corner, which stays over the first scan's pane.
                        Rectangle {
                            anchors.left: single.left
                            anchors.top: parent.top
                            anchors.margins: 8
                            width: Math.min(single.width / 2 - 40, about.implicitWidth + 16)
                            height: about.implicitHeight + 12
                            radius: Math.min(4, theme.radius)
                            color: "#b0000000"

                            ScanLines {
                                id: about
                                anchors.fill: parent
                                anchors.leftMargin: 8
                                anchors.rightMargin: 8
                                anchors.topMargin: 6
                                anchors.bottomMargin: 6
                                alignment: Text.AlignLeft
                            }
                        }

                        // How it is shown, and what is under the pointer, in
                        // the opposite corner. Side by side it stays over the
                        // second scan's pane, which never mirrors, so that
                        // each pane carries one plate in any language.
                        Rectangle {
                            LayoutMirroring.enabled: win.rightToLeft && !page.sideBySide
                            LayoutMirroring.childrenInherit: true
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.margins: 8
                            width: Math.min(single.width / 2 - 40, showing.implicitWidth + 16)
                            height: showing.implicitHeight + 12
                            radius: Math.min(4, theme.radius)
                            color: "#b0000000"

                            ViewLines {
                                id: showing
                                anchors.fill: parent
                                anchors.leftMargin: 8
                                anchors.rightMargin: 8
                                anchors.topMargin: 6
                                anchors.bottomMargin: 6
                                alignment: Text.AlignRight
                                zoom: single.zoom
                                probed: win.probed
                                measuring: win.measuring
                            }
                        }
                    }

                    // The three planes, linked through one point: axial top
                    // left, sagittal top right, coronal below it, and what
                    // the plates say in the fourth cell, so that the pictures
                    // stay uncovered. Where each plane sits is part of how it
                    // is read, so the grid never mirrors; the panel does.
                    Item {
                        id: grid
                        LayoutMirroring.enabled: false
                        LayoutMirroring.childrenInherit: true
                        readonly property real gap: 2
                        readonly property real cellWidth: (width - gap) / 2
                        readonly property real cellHeight: (height - gap) / 2

                        Rectangle { x: grid.cellWidth; width: grid.gap; height: grid.height; color: "#2a2a2a" }
                        Rectangle { y: grid.cellHeight; width: grid.width; height: grid.gap; color: "#2a2a2a" }

                        // Indexed by plane, so that itemAt(backend.plane) is
                        // the active pane.
                        Repeater {
                            id: panes
                            model: 3
                            delegate: PlanePane {
                                required property int index
                                objectName: "pane" + index
                                prefix: "pane" + index + "."
                                x: index === 2 ? grid.cellWidth + grid.gap : 0
                                y: index === 1 ? grid.cellHeight + grid.gap : 0
                                width: grid.cellWidth
                                height: grid.cellHeight
                                margin: 28
                                planeView: backend.planes[index]
                                title: win.planes[index]
                                linked: true
                                active: backend.plane === index
                                crosshairShown: win.crosshair
                                measuring: win.measuring
                                rulerVisible: win.ruled && win.rulerPlane === index && win.rulerSlice === planeView.slice
                                rulerStart: win.rulerStart
                                rulerEnd: win.rulerEnd
                                rulerLabel: win.rulerLabel
                                onRuling: (start, end) => win.rule(index, start, end)
                                onProbed: voxel => win.probed = voxel
                            }
                        }

                        // What is open and how it shows, as a quiet panel
                        // that reads in the language's direction.
                        Item {
                            objectName: "panel"
                            x: grid.cellWidth + grid.gap
                            y: grid.cellHeight + grid.gap
                            width: grid.cellWidth
                            height: grid.cellHeight
                            clip: true
                            LayoutMirroring.enabled: win.rightToLeft
                            LayoutMirroring.childrenInherit: true

                            ColumnLayout {
                                anchors.fill: parent
                                anchors.margins: 24
                                spacing: 14

                                ScanLines {
                                    Layout.fillWidth: true
                                    prefix: "panel."
                                    alignment: Text.AlignLeft
                                }
                                ViewLines {
                                    Layout.fillWidth: true
                                    prefix: "panel."
                                    alignment: Text.AlignLeft
                                    zoom: win.activePane.zoom
                                    probed: win.probed
                                    measuring: win.measuring
                                }
                                Item { Layout.fillHeight: true }
                                Label {
                                    objectName: "panel.hint"
                                    Layout.fillWidth: true
                                    text: qsTr("Click to move the crosshair, Shift and drag for brightness and contrast")
                                    color: "#808080"
                                    horizontalAlignment: Text.AlignLeft
                                    wrapMode: Text.Wrap
                                }
                            }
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
                    running: backend.loading || backend.secondLoading
                    visible: running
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
                    { keys: "1  2  3", action: qsTr("Axial, coronal, sagittal") },
                    { keys: "Tab", action: qsTr("Next plane") },
                    { keys: "V", action: qsTr("One plane, or all three linked by a crosshair") },
                    { keys: "X", action: qsTr("Hide or show the crosshair") },
                    { keys: "Shift+O", action: qsTr("Open a second scan to compare") },
                    { keys: "Shift+S", action: qsTr("Compare with another series of the study") },
                    { keys: "D", action: qsTr("Side by side, overlaid, or either scan alone") },
                    { keys: ",  .", action: qsTr("Fainter or stronger overlay") },
                    { keys: "Shift+H", action: qsTr("Overlay in color or in gray") },
                    { keys: "Alt+B/C/R", action: qsTr("Brightness and contrast of the second scan") },
                    { keys: "Shift+D", action: qsTr("Close the second scan") },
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

    // The series of the study, to open another, or to compare one with the
    // open one. Its keys are shortcuts of its own, which work while it is
    // open and the window's don't.
    Popup {
        id: seriesList
        objectName: "seriesList"
        // Whether the series chosen opens as the second scan.
        property bool forSecond: false
        readonly property int chosen: forSecond ? backend.secondSeriesIndex : backend.seriesIndex
        function choose(index) {
            if (seriesList.forSecond)
                backend.chooseSecondSeries(index)
            else
                backend.chooseSeries(index)
            seriesList.close()
        }
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        padding: 16
        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection
            radius: theme.radius
        }
        // For a second scan, a series other than the first's to start on.
        onAboutToShow: seriesView.currentIndex = seriesList.chosen >= 0 ? seriesList.chosen : (backend.seriesIndex === 0 ? 1 : 0)
        onClosed: forSecond = false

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

            header: Label {
                objectName: "seriesHeading"
                width: ListView.view.width
                visible: seriesList.forSecond
                height: visible ? implicitHeight : 0
                bottomPadding: 8
                leftPadding: 12
                rightPadding: 12
                text: qsTr("Compare with")
                font.bold: true
                horizontalAlignment: Text.AlignLeft
            }

            Shortcut { sequences: ["Up", "K"]; enabled: seriesList.opened; onActivated: seriesView.decrementCurrentIndex() }
            Shortcut { sequences: ["Down", "J"]; enabled: seriesList.opened; onActivated: seriesView.incrementCurrentIndex() }
            Shortcut {
                sequences: ["Return", "Enter", "Space"]
                enabled: seriesList.opened
                onActivated: seriesList.choose(seriesView.currentIndex)
            }
            Shortcut { sequences: ["S", "Shift+S"]; enabled: seriesList.opened; onActivated: seriesList.close() }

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
                        font.bold: index === seriesList.chosen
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
                    onClicked: seriesList.choose(index)
                }
            }
        }
    }
}
