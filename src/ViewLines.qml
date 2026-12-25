import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "stage.js" as Stage

// What only shows while there is something to say: the second scan and how
// the pair shows, the selected measurement's numbers, the tool a drag draws
// with, and a hint for a few seconds. In the opposite corner of the picture
// from what is open, and gone when there is nothing.
ColumnLayout {
    id: lines

    // Text.AlignLeft or Text.AlignRight, by the corner the lines sit in.
    // Mirroring flips it along with the corner.
    property int alignment: Text.AlignRight
    // Put before each line's objectName, so that lines can be told apart.
    property string prefix: ""
    // The widest a line can be, in pixels, where that is known.
    property real room: 0
    // Text whose items keep apart in a right-to-left line needs to know.
    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    // Whether the second scan's name and window are said here: its own
    // pane, beside the first's, says them itself.
    property bool named: true
    // What a drag draws ("ruler", "angle", "region", "volume", or "" for nothing), and
    // whether an angle waits for its second arm.
    property string tool: ""
    property bool unfinished: false
    // How to use what was just chosen, for as long as it is worth saying.
    property string hint: ""
    // The measurements on other slices, briefly, and the selected one's
    // numbers that its label doesn't give, a line each.
    property string measured: ""
    property var selection: []
    // Why the saved measurements couldn't be read, if they couldn't.
    property string fileProblem: ""
    // How the scan shows in 3D when that isn't as it opens, and whether to
    // say that only the first of two scans is drawn there.
    property string solid: ""
    property bool firstOnly: false
    // Whether any line shows: the plate the lines are on goes when none does.
    readonly property bool said: (backend.secondLoaded && (named || backend.fitted || backend.fitting || backend.linedUpByCenters)) || tool !== "" || hint !== ""
                                 || measured !== "" || selection.length > 0 || fileProblem !== "" || solid !== "" || firstOnly

    spacing: 2

    // How wide a line of text is, for breaking one at its dots.
    Label { id: sample; visible: false }
    FontMetrics { id: metrics; font: sample.font }
    function wide(text) { return metrics.advanceWidth(text) }

    function number(value, decimals) {
        // Read so that whatever shows the number follows a switch of language.
        void translator.language
        return Number(value).toLocaleString(Qt.locale(), 'f', decimals)
    }
    // How the pair shows, with the strength of an overlay.
    function compareText(mode, opacity, colored) {
        switch (mode) {
        case 0: return qsTr("Side by side")
        case 1: return colored ? qsTr("Overlay %1%").arg(lines.number(opacity, 0)) : qsTr("Overlay %1% in gray").arg(lines.number(opacity, 0))
        case 2: return qsTr("Second scan alone")
        default: return qsTr("First scan alone")
        }
    }

    Label {
        objectName: lines.prefix + "secondName"
        Layout.fillWidth: true
        visible: backend.secondLoaded && lines.named
        text: backend.secondName
        color: "#e0e0e0"
        horizontalAlignment: lines.alignment
        // Often one long word, which wraps anywhere rather than lose its end.
        wrapMode: Text.WrapAtWordBoundaryOrAnywhere
        maximumLineCount: 2
        elide: Text.ElideRight
    }
    // Two panes side by side say so themselves.
    Label {
        objectName: lines.prefix + "compare"
        Layout.fillWidth: true
        visible: backend.secondLoaded && backend.compareMode !== 0
        text: lines.compareText(backend.compareMode, backend.overlayOpacity, backend.overlayColored)
        color: "#e0e0e0"
        font.features: { "tnum": 1 }
        horizontalAlignment: lines.alignment
        wrapMode: Text.Wrap
    }
    Label {
        objectName: lines.prefix + "secondWindow"
        Layout.fillWidth: true
        visible: backend.secondLoaded && lines.named
        text: Stage.line(qsTr("Window %1 · Level %2").arg(lines.number(backend.secondWindowWidth, 0)).arg(lines.number(backend.secondWindowLevel, 0)), lines.rightToLeft, lines.room, lines.wide)
        color: backend.windowScan === 1 ? "#e0e0e0" : "#a0a0a0"
        font.features: { "tnum": 1 }
        horizontalAlignment: lines.alignment
        wrapMode: Text.Wrap
    }
    // Scans that don't say where they lie may not be lined up at all, which
    // is worth knowing before reading anything into the pair.
    Label {
        objectName: lines.prefix + "linedUp"
        Layout.fillWidth: true
        visible: backend.linedUpByCenters
        text: qsTr("Lined up by their centers: these scans don't say where they lie")
        color: "#a0a0a0"
        horizontalAlignment: lines.alignment
        wrapMode: Text.Wrap
    }
    // Whether the second was moved by a fit, and how far, so that a picture
    // moved from where the files place it never passes for one that wasn't.
    // That it is where the files place it goes without saying.
    Label {
        objectName: lines.prefix + "fit"
        Layout.fillWidth: true
        visible: backend.secondLoaded && (backend.fitted || backend.fitting)
        readonly property string said: backend.fitting ? qsTr("Fitting to the first by the pictures")
            : qsTr("Fitted by the pictures: moved %1 mm, turned %2°").arg(lines.number(backend.fitShift, 1)).arg(lines.number(backend.fitAngle, 1))
        text: lines.room > 0 ? Stage.line(said, lines.rightToLeft, lines.room, lines.wide) : said
        color: "#e0e0e0"
        horizontalAlignment: lines.alignment
        wrapMode: Text.Wrap
    }
    Label {
        objectName: lines.prefix + "solidStyle"
        Layout.fillWidth: true
        visible: text !== ""
        text: lines.solid
        color: "#e0e0e0"
        horizontalAlignment: lines.alignment
        wrapMode: Text.Wrap
    }
    // The planes beside it show the pair; the surface is the first's alone.
    Label {
        objectName: lines.prefix + "firstOnly"
        Layout.fillWidth: true
        visible: lines.firstOnly
        text: qsTr("The 3D view shows the first scan")
        color: "#a0a0a0"
        horizontalAlignment: lines.alignment
        wrapMode: Text.Wrap
    }
    Repeater {
        model: lines.selection
        delegate: Label {
            required property int index
            required property string modelData
            objectName: lines.prefix + "selection" + index
            Layout.fillWidth: true
            text: Stage.line(modelData, lines.rightToLeft, lines.room, lines.wide)
            color: "#e0e0e0"
            font.features: { "tnum": 1 }
            horizontalAlignment: lines.alignment
            // Numbers, wrapped rather than cut short, like the probe's.
            wrapMode: Text.Wrap
        }
    }
    Label {
        objectName: lines.prefix + "measured"
        Layout.fillWidth: true
        visible: text !== ""
        text: lines.measured
        color: "#a0a0a0"
        horizontalAlignment: lines.alignment
        wrapMode: Text.Wrap
    }
    Label {
        objectName: lines.prefix + "fileProblem"
        Layout.fillWidth: true
        visible: text !== ""
        text: lines.fileProblem
        color: Stage.lifted(theme.colors.red || theme.accent)
        horizontalAlignment: lines.alignment
        wrapMode: Text.Wrap
    }
    // The tool a drag draws with, for as long as it is chosen.
    Label {
        objectName: lines.prefix + "measuring"
        Layout.fillWidth: true
        visible: lines.tool !== ""
        text: lines.tool === "ruler" ? qsTr("Ruler") : lines.tool === "region" ? qsTr("Region") : lines.tool === "volume" ? qsTr("Volume") : qsTr("Angle")
        color: Stage.lifted(theme.accent)
        font.bold: true
        horizontalAlignment: lines.alignment
        wrapMode: Text.Wrap
    }
    // An angle half drawn says what finishes it for as long as it waits.
    Label {
        objectName: lines.prefix + "hint"
        Layout.fillWidth: true
        readonly property string said: lines.unfinished ? qsTr("Angle: click to place the second arm, Esc to drop it") : lines.hint
        visible: said !== ""
        text: lines.room > 0 ? Stage.line(said, lines.rightToLeft, lines.room, lines.wide) : said
        color: "#a0a0a0"
        horizontalAlignment: lines.alignment
        wrapMode: Text.Wrap
    }
}
