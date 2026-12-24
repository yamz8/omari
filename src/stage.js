.pragma library

// What the text and lines over the stage share. The stage, where the slices
// are, is black whatever the theme.

// How much light a color gives, as WCAG counts it.
function luminance(c) {
    const linear = v => v <= 0.04045 ? v / 12.92 : Math.pow((v + 0.055) / 1.055, 2.4)
    return 0.2126 * linear(c.r) + 0.7152 * linear(c.g) + 0.0722 * linear(c.b)
}

// A color of the theme as it can be read on black: most are as they are, and
// a light theme's dark ones keep their hue and are lifted until they are six
// times as bright as the stage. A gray has no hue to tell it from the slice,
// so it is lifted until it is lighter than most of one.
function lifted(color) {
    const enough = color.hslSaturation < 0.15 ? 0.6 : 0.25
    let c = color
    for (let light = color.hslLightness; luminance(c) < enough && light < 1; light += 0.02)
        c = Qt.hsla(Math.max(0, color.hslHue), color.hslSaturation, light, 1)
    return c
}

const digit = "[0-9\u0660-\u0669\u06f0-\u06f9\u0966-\u096f\u09e6-\u09ef]"
const beforeNumber = new RegExp(" (?=" + digit + ")", "g")
const afterNumber = new RegExp("(" + digit + ") (?=[^ ]+$)")

// One item of a line, such as "72.9 mm" or "Mean 203", so that the line
// breaks beside it and never between a number and what it counts. In a
// right-to-left line it is isolated too: without that the unit of one
// number ends up beside the next one. An item breaks nowhere where a line has
// `room` for it, in pixels, and one longer than that only between its words.
function item(text, rightToLeft, room) {
    const kept = text.length <= Math.max(18, (room || 0) / 8) ? text.replace(/ /g, "\u00a0")
                                   : text.replace(beforeNumber, "\u00a0").replace(afterNumber, "$1\u00a0")
    return rightToLeft ? "\u2068" + kept + "\u2069" : kept
}

// A line of items with dots between them. Isolated items don't say which way
// their line runs, so a right-to-left one starts with a mark that does. Where
// `width` tells how wide a text is and the line has more than its `room`, it
// breaks at its dots and drops them there, so that none is left hanging at
// the end of a row.
function line(text, rightToLeft, room, width) {
    const items = text.split(" · ").map(part => item(part, rightToLeft, room))
    const mark = rightToLeft && text !== "" ? "\u200f" : ""
    if (!(room > 0) || !width || items.length < 2)
        return mark + items.join(" · ")
    const rows = [items[0]]
    for (const next of items.slice(1)) {
        const longer = rows[rows.length - 1] + " · " + next
        if (width(mark + longer) <= room)
            rows[rows.length - 1] = longer
        else
            rows.push(next)
    }
    return rows.map(row => mark + row).join("\n")
}
