import QtQuick
import QtQuick.Controls

// A thin bar in the theme's own foreground, there only while there is more
// to see than fits. Material's own is a wide gray bar, which stands out on a
// dark theme more than what it scrolls.
ScrollBar {
    id: bar
    policy: bar.size < 1 ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff
    padding: 3
    contentItem: Rectangle {
        implicitWidth: 4
        implicitHeight: 4
        radius: width / 2
        color: theme.foreground
        opacity: bar.pressed ? 0.5 : 0.25
    }
    background: Item {}
}
