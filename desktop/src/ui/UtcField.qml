import QtQuick

KitField {
    id: field
    readonly property string utc: normalize(text)
    readonly property string orderKey: utc ? utc.slice(0, 19) + "." + utc.slice(19, -1).slice(1).padEnd(6, "0") : ""
    placeholderText: "YYYY-MM-DD HH:MM:SS"
    function display(stamp) {
        return stamp.replace("T", " ").replace(/Z$/, "").replace(/(\.\d*?[1-9])0+$/, "$1").replace(/\.0+$/, "")
    }
    function normalize(input) {
        const m = /^(\d{4}-\d\d-\d\d)[ T](\d\d:\d\d)(?:(:\d\d)(?:\.(\d{1,6}))?)?(Z|[+-]\d\d:\d\d)?$/i.exec(input.trim())
        if (!m) return ""
        const local = m[1] + "T" + m[2] + (m[3] || ":00")
        const wall = new Date(local + "Z")
        if (!Number.isFinite(wall.getTime()) || wall.toISOString().slice(0, 19) !== local) return ""
        const absolute = new Date(local + (m[5] || "Z"))
        if (!Number.isFinite(absolute.getTime())) return ""
        return absolute.toISOString().slice(0, 19) + (m[4] ? "." + m[4] : "") + "Z"
    }
}
