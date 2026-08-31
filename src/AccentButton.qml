import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material

// A button filled with the theme's accent, whose label is whatever colour the
// theme can actually be read in on that fill.
//
// The Material style's own `highlighted: true` is not usable here: its label is
// hardcoded to `Material.primaryHighlightedTextColor` — white under a dark
// theme — and it ignores `Material.foreground` entirely. Under Lumon that is
// white on pale blue, which is the bug this component exists to fix. Setting
// the fill through `Material.background` on an ordinary button gets the same
// look *and* leaves the label ours to choose.
//
// The choice itself is Theme::textOn(): the palette's own surface colour with
// the most contrast against the fill, so Lumon's accent gets Lumon's near-black
// blue rather than a flat black patch.
Button {
    id: control

    property var theme: backend.theme

    // Exposed rather than left inline because it is what the UI test asserts
    // on: Material attached properties cannot be read back from C++.
    readonly property color textColor: control.theme.accentForeground

    Material.background: control.theme.accent
    Material.foreground: control.textColor
}
