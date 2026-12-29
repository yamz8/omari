import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// Asks the user's own agent about the scan: a question, what the agent will
// get, and the way to it. Return asks and Shift+Return starts a new line.
// What was typed stays when this is closed without asking, and until the
// agent has opened, so that nothing has to be typed twice.
Popup {
    id: ask
    objectName: "ask"
    // The window, which saves the measurements.
    property var host
    readonly property bool unsaved: backend.measurements.unsaved
    readonly property bool ready: question.text.trim() !== ""

    anchors.centerIn: Overlay.overlay
    width: Math.min((parent ? parent.width : 720) - 64, 520)
    modal: true
    // Material dims what is behind with a light wash on a dark theme, which
    // turns a dark scan pale; a dark scrim keeps it dark on either.
    Overlay.modal: Rectangle { color: theme.light ? "#59000000" : "#a6000000" }
    focus: true
    padding: 24
    background: Rectangle {
        color: theme.background
        border.color: theme.colors.selection
        radius: theme.radius
    }

    function sent() { question.text = "" }
    // Asks, once the measurements are saved if `saving`: a save that fails
    // says why, and nothing is asked.
    function send(saving) {
        if (!ask.ready)
            return
        const words = question.text
        ask.close()
        if (saving)
            ask.host.saveMeasurements(() => backend.askAgent(words))
        else
            backend.askAgent(words)
    }

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft

    contentItem: ColumnLayout {
        // A popup doesn't inherit the window's mirroring, so its content opts in.
        LayoutMirroring.enabled: ask.rightToLeft
        LayoutMirroring.childrenInherit: true
        spacing: 12

        Label {
            Layout.fillWidth: true
            text: qsTr("Ask agent")
            font.bold: true
            font.pixelSize: 18
            wrapMode: Text.Wrap
            horizontalAlignment: Text.AlignLeft
        }
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(140, Math.max(question.implicitHeight, hint.implicitHeight)) + 20
            radius: Math.min(4, theme.radius)
            color: "transparent"
            border.color: question.activeFocus ? theme.accent : theme.colors.selection

            Flickable {
                id: view
                anchors.fill: parent
                anchors.margins: 10
                contentWidth: width
                contentHeight: question.implicitHeight
                clip: true
                interactive: contentHeight > height
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: QuietScrollBar {}

                TextEdit {
                    id: question
                    objectName: "askQuestion"
                    width: view.width
                    focus: true
                    font: ask.font
                    color: theme.foreground
                    selectionColor: theme.colors.selection
                    selectedTextColor: theme.foreground
                    selectByMouse: true
                    textFormat: TextEdit.PlainText
                    wrapMode: TextEdit.Wrap
                    horizontalAlignment: TextEdit.AlignLeft
                    // The line being typed stays in view.
                    onCursorRectangleChanged: {
                        const r = cursorRectangle
                        if (r.y < view.contentY)
                            view.contentY = r.y
                        else if (r.y + r.height > view.contentY + view.height)
                            view.contentY = r.y + r.height - view.height
                    }
                    Keys.onPressed: event => {
                        if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter) && !(event.modifiers & Qt.ShiftModifier)) {
                            ask.send(ask.unsaved)
                            event.accepted = true
                        }
                    }
                }
            }
            Label {
                id: hint
                anchors.left: view.left
                anchors.right: view.right
                anchors.top: view.top
                visible: question.text === ""
                text: qsTr("What do you want to know about this scan?")
                opacity: 0.5
                wrapMode: Text.Wrap
                horizontalAlignment: Text.AlignLeft
            }
        }
        Label {
            objectName: "askPrivacy"
            Layout.fillWidth: true
            text: qsTr("Your agent gets the scan's path and what you are looking at. Unless it runs on this computer, whatever it reads goes to its provider, and the files can name the patient.")
            opacity: 0.8
            wrapMode: Text.Wrap
            horizontalAlignment: Text.AlignLeft
        }
        Label {
            objectName: "askUnsaved"
            Layout.fillWidth: true
            visible: ask.unsaved
            text: qsTr("It only sees measurements that are saved.")
            wrapMode: Text.Wrap
            horizontalAlignment: Text.AlignLeft
        }
        // The first answer at the end the eye finishes at; mirroring flips
        // the row. Long captions go under each other rather than be cut.
        Flow {
            Layout.fillWidth: true
            Layout.topMargin: 8
            layoutDirection: ask.rightToLeft ? Qt.LeftToRight : Qt.RightToLeft
            LayoutMirroring.enabled: false
            spacing: 8

            Button {
                id: accept
                objectName: "askAccept"
                height: cancel.implicitHeight
                enabled: ask.ready
                opacity: enabled ? 1 : 0.5
                text: ask.unsaved ? qsTr("Save and ask") : qsTr("Ask agent")
                highlighted: true
                Material.roundedScale: theme.radius
                focusPolicy: Qt.NoFocus
                onClicked: ask.send(ask.unsaved)
                // Drawn flat, like the planes' buttons: Material's own fill
                // needs a shader, and is missing where there is none.
                background: Rectangle {
                    implicitWidth: 64
                    implicitHeight: 36
                    radius: theme.radius
                    color: accept.down ? Qt.darker(theme.accent, 1.15) : accept.hovered ? Qt.lighter(theme.accent, 1.08) : theme.accent
                }
                // A highlighted button colors its caption by Material's own
                // rule, which can't read on every accent.
                contentItem: Label {
                    text: accept.text
                    font: accept.font
                    color: theme.accentForeground
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
            }
            Button {
                objectName: "askUnsavedAnyway"
                visible: ask.unsaved
                enabled: ask.ready
                text: qsTr("Ask without saving")
                flat: true
                Material.roundedScale: theme.radius
                focusPolicy: Qt.NoFocus
                onClicked: ask.send(false)
            }
            Button {
                id: cancel
                objectName: "askCancel"
                text: qsTr("Cancel")
                flat: true
                Material.roundedScale: theme.radius
                focusPolicy: Qt.NoFocus
                onClicked: ask.close()
            }
        }
    }
}
