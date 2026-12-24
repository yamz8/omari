import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// Asks before something would be lost: what it is about, the answer that
// goes ahead, perhaps another, and Cancel. Escape, a click outside, and
// Cancel all leave everything as it is; Return gives the first answer.
// What was asked for waits in `action` until an answer allows it.
Popup {
    id: question
    property string heading: ""
    property string body: ""
    property string acceptText: ""
    // A second way to go ahead, such as without saving; none when empty.
    property string otherText: ""
    property var action: null
    // 1 for the first answer, 2 for the other, with what was asked for.
    signal answered(int which, var then)

    anchors.centerIn: Overlay.overlay
    width: Math.min((parent ? parent.width : 720) - 64, 480)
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

    function answer(which) {
        const then = question.action
        question.action = null
        question.close()
        question.answered(which, then)
    }

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft

    contentItem: ColumnLayout {
        // A popup doesn't inherit the window's mirroring, so its content opts in.
        LayoutMirroring.enabled: question.rightToLeft
        LayoutMirroring.childrenInherit: true
        spacing: 12

        Shortcut { sequences: ["Return", "Enter"]; enabled: question.opened; onActivated: question.answer(1) }

        Label {
            objectName: "questionHeading"
            Layout.fillWidth: true
            text: question.heading
            font.bold: true
            font.pixelSize: 18
            wrapMode: Text.Wrap
            horizontalAlignment: Text.AlignLeft
        }
        Label {
            objectName: "questionBody"
            Layout.fillWidth: true
            text: question.body
            opacity: 0.8
            wrapMode: Text.Wrap
            horizontalAlignment: Text.AlignLeft
        }
        // The first answer at the end the eye finishes at; mirroring flips
        // the row.
        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: 8
            spacing: 8

            Item { Layout.fillWidth: true }
            Button {
                objectName: "questionCancel"
                text: qsTr("Cancel")
                flat: true
                Material.roundedScale: theme.radius
                focusPolicy: Qt.NoFocus
                onClicked: { question.action = null; question.close() }
            }
            Button {
                objectName: "questionOther"
                visible: question.otherText !== ""
                text: question.otherText
                flat: true
                Material.roundedScale: theme.radius
                focusPolicy: Qt.NoFocus
                onClicked: question.answer(2)
            }
            Button {
                id: accept
                objectName: "questionAccept"
                text: question.acceptText
                highlighted: true
                Material.roundedScale: theme.radius
                focusPolicy: Qt.NoFocus
                onClicked: question.answer(1)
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
        }
    }
}
