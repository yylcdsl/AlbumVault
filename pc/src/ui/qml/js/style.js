.pragma library

// 统一色板与尺寸。QML 侧 import "js/style.js" as Style 后用 Style.bg 等。
var bg            = "#0e1014"
var surface       = "#171a21"
var surfaceAlt    = "#1e222b"
var surfaceHover  = "#252a35"
var border        = "#2b303c"
var text          = "#e9ebef"
var textDim       = "#98a0ae"
var textFaint     = "#6b7382"
var accent        = "#4c8dff"
var accentDim     = "#2b4f8f"
var danger        = "#ff5f56"
var warning       = "#f2b441"
var success       = "#43c07d"

var radius        = 12
var radiusSmall   = 8
var pagePadding   = 20
var gridCell      = 168
var gridGap       = 12
var thumbSide     = 256

function typeColor(t) {
    if (t === 2) return "#7b68ee"
    if (t === 3) return "#3fa9a0"
    return "#4c8dff"
}

function typeGlyph(t) {
    if (t === 2) return "▶"
    if (t === 3) return "▤"
    return "▣"
}

function durationText(seconds) {
    if (!seconds || seconds <= 0) return ""
    var m = Math.floor(seconds / 60)
    var s = Math.floor(seconds % 60)
    return (m < 10 ? "0" + m : m) + ":" + (s < 10 ? "0" + s : s)
}
