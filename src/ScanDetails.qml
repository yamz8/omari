import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// What the file says about the scan that is open: the patient, the study,
// the acquisition, the grid itself and the scanner, each value written for
// people in the user's language. Its keys are shortcuts of its own, which
// work while it is open and the window's don't.
Popup {
    id: panel
    objectName: "details"
    anchors.centerIn: Overlay.overlay
    modal: true
    // Material dims what is behind with a light wash on a dark theme, which
    // turns a dark scan pale; a dark scrim keeps it dark on either.
    Overlay.modal: Rectangle { color: theme.light ? "#59000000" : "#a6000000" }
    focus: true
    padding: 0
    background: Rectangle {
        color: theme.background
        border.color: theme.colors.selection
        radius: theme.radius
    }
    onAboutToShow: flick.contentY = 0

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    // Numbers and dates follow the language, and every value is written
    // again when it changes.
    // The language's own way with numbers and dates, as Omarchy has it, read
    // again on a switch.
    readonly property var formats: { void translator.language; return Qt.locale() }
    readonly property var sections: build(translator.language)

    // Which section each key of volume.h belongs in, in the order it is
    // shown there. A key not listed here is shown under Scan.
    readonly property var groups: [
        { id: "patient", keys: ["patient-name", "patient-id", "patient-sex", "patient-age", "patient-birth-date"] },
        { id: "study", keys: ["study-date", "study-time", "study-description", "series-description", "description",
                              "protocol", "modality", "body-part", "patient-position", "contrast-agent"] },
        { id: "acquisition", keys: ["sequence", "tr", "te", "ti", "flip-angle", "echo-train", "averages",
                                    "pixel-bandwidth", "slice-thickness", "slice-gap", "field-strength", "coil"] },
        { id: "scan", keys: ["data-type", "space", "intent", "aux-file", "left-out"] },
        { id: "scanner", keys: ["manufacturer", "model", "institution"] }
    ]

    // A number with at most `most` decimals, and only as many as it needs.
    function number(value, most) {
        const scale = Math.pow(10, most)
        let rounded = Math.round(value * scale) / scale
        // Rounding a small negative number leaves -0, which would show its sign.
        if (rounded === 0)
            rounded = 0
        let decimals = 0
        while (decimals < most && Math.abs(rounded * Math.pow(10, decimals) - Math.round(rounded * Math.pow(10, decimals))) > 1e-6)
            ++decimals
        return rounded.toLocaleString(panel.formats, 'f', decimals)
    }

    // A value of one or more numbers, as the file writes them (C locale,
    // separated by " / "), each in the user's language and put in the
    // pattern that gives its unit. Anything that isn't a number is shown as
    // it is rather than lost.
    function numbers(text, pattern, most) {
        const out = []
        for (const part of text.split(" / ")) {
            const trimmed = part.trim()
            const value = Number(trimmed)
            if (trimmed === "" || !isFinite(value))
                return text
            out.push(pattern === "" ? number(value, most) : pattern.arg(number(value, most)))
        }
        return out.join(" / ")
    }

    // yyyy-MM-dd in the locale's short format, though always with the whole
    // year: a birth date in two digits could be in either century.
    function date(text) {
        const parts = /^(\d{4})-(\d{2})-(\d{2})$/.exec(text)
        if (!parts)
            return text
        const month = Number(parts[2]) - 1
        // Noon, so that no time zone's offset moves it to another day.
        const day = new Date(2000, 0, 1, 12)
        day.setFullYear(Number(parts[1]), month, Number(parts[3]))
        if (day.getMonth() !== month)
            return text
        let format = panel.formats.dateFormat(Locale.ShortFormat)
        if (format.indexOf("yyyy") < 0)
            format = format.replace("yy", "yyyy")
        return day.toLocaleDateString(panel.formats, format)
    }

    // HH:mm:ss in the locale's short format.
    function time(text) {
        const parts = /^(\d{2}):(\d{2})(?::(\d{2}))?$/.exec(text)
        if (!parts || Number(parts[1]) > 23 || Number(parts[2]) > 59)
            return text
        const moment = new Date(2000, 0, 1, Number(parts[1]), Number(parts[2]), Number(parts[3] || 0))
        return moment.toLocaleTimeString(panel.formats, Locale.ShortFormat)
    }

    // DICOM's age, a number and a unit letter ("045Y"), in words.
    function age(text) {
        const parts = /^(\d+)([DWMY])$/.exec(text)
        if (!parts)
            return text
        const count = Number(parts[1])
        switch (parts[2]) {
        case "D": return qsTr("%Ln days", "", count)
        case "W": return qsTr("%Ln weeks", "", count)
        case "M": return qsTr("%Ln months", "", count)
        default: return qsTr("%Ln years", "", count)
        }
    }

    function sex(code) {
        switch (code) {
        case "M": return qsTr("Male")
        case "F": return qsTr("Female")
        case "O": return qsTr("Other")
        default: return code
        }
    }

    // DICOM's codes for how the patient lay, as the scanner saw them.
    function position(code) {
        switch (code) {
        case "HFS": return qsTr("Head first, supine")
        case "HFP": return qsTr("Head first, prone")
        case "HFDR": return qsTr("Head first, on the right side")
        case "HFDL": return qsTr("Head first, on the left side")
        case "FFS": return qsTr("Feet first, supine")
        case "FFP": return qsTr("Feet first, prone")
        case "FFDR": return qsTr("Feet first, on the right side")
        case "FFDL": return qsTr("Feet first, on the left side")
        default: return code
        }
    }

    function modality(code) {
        switch (code) {
        case "MR": return qsTr("Magnetic resonance (MR)")
        case "CT": return qsTr("Computed tomography (CT)")
        case "PT": return qsTr("Positron emission tomography (PET)")
        default: return code
        }
    }

    // What NIfTI coordinates are relative to. Talairach and MNI are the
    // names of atlases, the same in every language.
    function space(code) {
        switch (code) {
        case "scanner": return qsTr("The scanner")
        case "aligned": return qsTr("Aligned to another scan")
        case "talairach": return "Talairach"
        case "mni": return "MNI"
        case "template": return qsTr("A template")
        default: return code
        }
    }

    // The label of a key, and its value written for people. A key this
    // doesn't know keeps its own name and its value as it is.
    function label(key) {
        switch (key) {
        case "patient-name": return qsTr("Name")
        case "patient-id": return qsTr("ID")
        case "patient-sex": return qsTr("Sex")
        case "patient-age": return qsTr("Age")
        case "patient-birth-date": return qsTr("Date of birth")
        case "study-date": return qsTr("Date")
        case "study-time": return qsTr("Time")
        case "study-description": return qsTr("Study")
        case "series-description": return qsTr("Series")
        case "description": return qsTr("Description")
        case "protocol": return qsTr("Protocol")
        case "modality": return qsTr("Modality")
        case "body-part": return qsTr("Body part")
        case "patient-position": return qsTr("Patient position")
        case "contrast-agent": return qsTr("Contrast agent")
        case "sequence": return qsTr("Sequence")
        case "tr": return qsTr("Repetition time (TR)")
        case "te": return qsTr("Echo time (TE)")
        case "ti": return qsTr("Inversion time (TI)")
        case "flip-angle": return qsTr("Flip angle")
        case "echo-train": return qsTr("Echo train length")
        case "averages": return qsTr("Averages")
        case "pixel-bandwidth": return qsTr("Pixel bandwidth")
        case "slice-thickness": return qsTr("Slice thickness")
        case "slice-gap": return qsTr("Gap between slices")
        case "field-strength": return qsTr("Field strength")
        case "coil": return qsTr("Coil")
        case "data-type": return qsTr("Stored as")
        case "space": return qsTr("Coordinates relative to")
        case "intent": return qsTr("Values mean")
        case "aux-file": return qsTr("Companion file")
        case "left-out": return qsTr("Images left out")
        case "manufacturer": return qsTr("Manufacturer")
        case "model": return qsTr("Model")
        case "institution": return qsTr("Institution")
        default: return key
        }
    }

    function value(key, text) {
        switch (key) {
        case "patient-sex": return sex(text)
        case "patient-age": return age(text)
        case "patient-birth-date":
        case "study-date": return date(text)
        case "study-time": return time(text)
        case "modality": return modality(text)
        case "patient-position": return position(text)
        case "space": return space(text)
        case "tr":
        case "te":
        case "ti": return numbers(text, qsTr("%1 ms"), 2)
        case "flip-angle": return numbers(text, qsTr("%1°"), 1)
        case "field-strength": return numbers(text, qsTr("%1 T"), 2)
        case "slice-thickness":
        case "slice-gap": return numbers(text, qsTr("%1 mm"), 2)
        case "pixel-bandwidth": return numbers(text, qsTr("%1 Hz/px"), 1)
        case "echo-train":
        case "averages": return numbers(text, "", 2)
        default: return text
        }
    }

    function sectionTitle(id) {
        switch (id) {
        case "patient": return qsTr("Patient")
        case "study": return qsTr("Study")
        case "acquisition": return qsTr("Acquisition")
        case "scan": return qsTr("Scan")
        default: return qsTr("Scanner")
        }
    }

    // A distance along one of the patient's axes, by the way it goes rather
    // than by its sign: the scanner's -12 mm on the left-right axis is 12 mm
    // to the right.
    function along(mm, positive, negative) {
        return (Math.round(mm * 10) < 0 ? negative : positive).arg(number(Math.abs(mm), 1))
    }

    // The grid itself, from what the backend knows of it rather than from
    // the file's details.
    function scanRows() {
        const rows = []
        if (backend.fileName !== "")
            rows.push({ key: "file", label: qsTr("File"), value: backend.fileName })
        rows.push({ key: "size", label: qsTr("Size"),
                    value: qsTr("%1 × %2 × %3 voxels").arg(number(backend.columns, 0)).arg(number(backend.rows, 0)).arg(number(backend.depth, 0)) })
        // Along an axis the file gives no size for, there is none to show.
        const size = (axis, mm, decimals) => backend.sized[axis] ? number(mm, decimals) : "?"
        const sized = backend.sized.indexOf(true) >= 0
        rows.push({ key: "voxel-size", label: qsTr("Voxel size"),
                    value: sized ? qsTr("%1 × %2 × %3 mm").arg(size(0, backend.spacingX, 3)).arg(size(1, backend.spacingY, 3)).arg(size(2, backend.spacingZ, 3))
                                 : qsTr("Not in the file") })
        if (sized)
            rows.push({ key: "field-of-view", label: qsTr("Field of view"),
                        value: qsTr("%1 × %2 × %3 mm").arg(size(0, backend.columns * backend.spacingX, 1))
                                                      .arg(size(1, backend.rows * backend.spacingY, 1))
                                                      .arg(size(2, backend.depth * backend.spacingZ, 1)) })
        if (backend.volumeCount > 1)
            rows.push({ key: "volumes", label: qsTr("Volumes"), value: number(backend.volumeCount, 0) })
        rows.push({ key: "values", label: qsTr("Values"),
                    value: qsTr("%1 to %2").arg(number(backend.valueMin, 2)).arg(number(backend.valueMax, 2)) })
        if (backend.located) {
            const origin = backend.origin
            rows.push({ key: "first-voxel", label: qsTr("First voxel at"),
                        value: qsTr("%1, %2, %3").arg(along(origin[0], qsTr("%1 mm left"), qsTr("%1 mm right")))
                                                 .arg(along(origin[1], qsTr("%1 mm posterior"), qsTr("%1 mm anterior")))
                                                 .arg(along(origin[2], qsTr("%1 mm superior"), qsTr("%1 mm inferior"))) })
        }
        return rows
    }

    // The sections that have something to show, each a title and its rows.
    // The language is passed so that every label and value is written again
    // on a switch.
    function build(language) {
        if (!backend.loaded)
            return []
        const found = {}
        const unknown = []
        for (const detail of backend.details) {
            if (String(detail.value).trim() === "")
                continue
            found[detail.key] = detail.value
            if (!groups.some(group => group.keys.indexOf(detail.key) >= 0))
                unknown.push(detail.key)
        }
        const result = []
        for (const group of groups) {
            const rows = group.id === "scan" ? scanRows() : []
            for (const key of group.keys.concat(group.id === "scan" ? unknown : []))
                if (found[key] !== undefined)
                    rows.push({ key: key, label: label(key), value: value(key, found[key]) })
            if (rows.length > 0)
                result.push({ id: group.id, title: sectionTitle(group.id), rows: rows })
        }
        return result
    }

    // Moves the view, as far as there is to see.
    function scroll(by) {
        flick.contentY = Math.max(0, Math.min(flick.contentHeight - flick.height, flick.contentY + by))
    }

    ColumnLayout {
        spacing: 0
        // A popup is not an Item and doesn't inherit the window's
        // mirroring, so its content opts in.
        LayoutMirroring.enabled: panel.rightToLeft
        LayoutMirroring.childrenInherit: true

        Shortcut { sequence: "I"; enabled: panel.opened; onActivated: panel.close() }
        Shortcut { sequences: ["Up", "K"]; enabled: panel.opened; onActivated: panel.scroll(-40) }
        Shortcut { sequences: ["Down", "J"]; enabled: panel.opened; onActivated: panel.scroll(40) }
        Shortcut { sequence: "PgUp"; enabled: panel.opened; onActivated: panel.scroll(-flick.height * 0.9) }
        Shortcut { sequence: "PgDown"; enabled: panel.opened; onActivated: panel.scroll(flick.height * 0.9) }
        Shortcut { sequence: "Home"; enabled: panel.opened; onActivated: flick.contentY = 0 }
        Shortcut { sequence: "End"; enabled: panel.opened; onActivated: panel.scroll(flick.contentHeight) }

        Label {
            id: title
            Layout.fillWidth: true
            leftPadding: 24
            rightPadding: 24
            topPadding: 20
            bottomPadding: 8
            text: qsTr("Scan details")
            font.pixelSize: Math.round(20 * panel.font.pixelSize / 14)
            horizontalAlignment: Text.AlignLeft
            elide: Text.ElideRight
        }

        Flickable {
            id: flick
            objectName: "detailsView"
            // The window is at least 720 by 600, and the panel scrolls when
            // what it holds is taller than the room it has.
            Layout.preferredWidth: Math.min((panel.parent ? panel.parent.width : 640) - 96, Math.round(640 * panel.font.pixelSize / 14))
            Layout.preferredHeight: Math.min((panel.parent ? panel.parent.height : 480) - 108 - title.height, contentHeight)
            Layout.fillHeight: true
            contentWidth: width
            contentHeight: body.implicitHeight + 8
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: QuietScrollBar {}

            ColumnLayout {
                id: body
                x: 24
                width: flick.width - 48
                spacing: 4

                Repeater {
                    model: panel.sections
                    delegate: ColumnLayout {
                        id: section
                        required property var modelData
                        required property int index
                        objectName: "section-" + modelData.id
                        Layout.fillWidth: true
                        spacing: 4

                        // Quiet: the rows are what matter.
                        Label {
                            Layout.fillWidth: true
                            topPadding: section.index === 0 ? 4 : 16
                            bottomPadding: 2
                            text: section.modelData.title
                            opacity: 0.6
                            font.bold: true
                            font.pixelSize: Math.round(12 * panel.font.pixelSize / 14)
                            font.capitalization: Font.AllUppercase
                            font.letterSpacing: 0.6
                            horizontalAlignment: Text.AlignLeft
                        }

                        Repeater {
                            model: section.modelData.rows
                            delegate: RowLayout {
                                id: row
                                required property var modelData
                                Layout.fillWidth: true
                                spacing: 16

                                Label {
                                    objectName: "detail-" + row.modelData.key + "-label"
                                    Layout.preferredWidth: Math.min(Math.round(200 * panel.font.pixelSize / 14), body.width * 0.4)
                                    Layout.alignment: Qt.AlignBaseline
                                    text: row.modelData.label
                                    opacity: 0.7
                                    wrapMode: Text.Wrap
                                    horizontalAlignment: Text.AlignLeft
                                }
                                Label {
                                    objectName: "detail-" + row.modelData.key
                                    Layout.fillWidth: true
                                    Layout.preferredWidth: 1
                                    Layout.alignment: Qt.AlignBaseline
                                    text: row.modelData.value
                                    // A long name or code with no spaces still wraps.
                                    wrapMode: Text.WrapAtWordBoundaryOrAnywhere
                                    horizontalAlignment: Text.AlignRight
                                }
                            }
                        }
                    }
                }
            }
        }

        // Room below the last row, so that a row scrolled half out of
        // view is cut by the panel's content rather than by its edge.
        Item { Layout.preferredHeight: 16 }
    }
}
