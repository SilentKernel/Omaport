import QtQuick
import QtQuick.Shapes

// Every icon in the browser, drawn rather than loaded.
//
// The omasnap rule: no icon-theme dependency, so nothing here reaches for a
// named system icon that may or may not exist. These are stroked vector paths
// on a 24×24 grid, and because the stroke colour is a plain property they
// follow the Omarchy palette the instant it changes — which a recoloured
// bitmap could not.
Item {
    id: root

    // Only for the default size below: an icon that follows the omarchy text
    // size the way the label beside it does. Callers that set width/height
    // themselves scale it there instead.
    property var theme: backend.theme

    property string name: "file"
    property color color: "#ffffff"
    property real thickness: 1.7

    implicitWidth: Math.round(18 * root.theme.textScale)
    implicitHeight: Math.round(18 * root.theme.textScale)

    // One entry per icon, as a single SVG path. Several subpaths in one string
    // rather than several ShapePaths, because they all share one stroke — and
    // because a Repeater cannot deliver a non-Item delegate.
    readonly property var paths: ({
        "folder": "M22 19a2 2 0 0 1-2 2H4a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2h5l2 3h9a2 2 0 0 1 2 2z",
        "file": "M13 2H6a2 2 0 0 0-2 2v16a2 2 0 0 0 2 2h12a2 2 0 0 0 2-2V9z M13 2v7h7",
        "file-text": "M13 2H6a2 2 0 0 0-2 2v16a2 2 0 0 0 2 2h12a2 2 0 0 0 2-2V9z M13 2v7h7 M8 13h7 M8 17h7",
        "file-image": "M13 2H6a2 2 0 0 0-2 2v16a2 2 0 0 0 2 2h12a2 2 0 0 0 2-2V9z M13 2v7h7 M9 14.5a1.2 1.2 0 1 0 0-2.4 1.2 1.2 0 0 0 0 2.4z M19 19l-4.5-4.5L8 21",
        "file-media": "M13 2H6a2 2 0 0 0-2 2v16a2 2 0 0 0 2 2h12a2 2 0 0 0 2-2V9z M13 2v7h7 M10 12.5v5l4.5-2.5z",
        "file-archive": "M13 2H6a2 2 0 0 0-2 2v16a2 2 0 0 0 2 2h12a2 2 0 0 0 2-2V9z M13 2v7h7 M10 6h1 M10 9h1 M10 12h1 M10 15h1",
        "arrow-left": "M19 12H5 M12 19l-7-7 7-7",
        "arrow-right": "M5 12h14 M12 5l7 7-7 7",
        "arrow-up": "M12 20V5 M5 12l7-7 7 7",
        "home": "M3 9.5L12 2l9 7.5V20a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2z M9.5 22v-8h5v8",
        "refresh": "M21 4v6h-6 M3 20v-6h6 M18.5 8.5A8 8 0 0 0 5.2 6.2L3 8.5 M5.5 15.5a8 8 0 0 0 13.3 2.3L21 15.5",
        "folder-plus": "M22 19a2 2 0 0 1-2 2H4a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2h5l2 3h9a2 2 0 0 1 2 2z M12 11.5v6 M9 14.5h6",
        "trash": "M3.5 6h17 M18.5 6v14a2 2 0 0 1-2 2h-9a2 2 0 0 1-2-2V6 M9 6V4a2 2 0 0 1 2-2h2a2 2 0 0 1 2 2v2 M10 11v6 M14 11v6",
        "copy": "M9 9h10a1 1 0 0 1 1 1v10a1 1 0 0 1-1 1H9a1 1 0 0 1-1-1V10a1 1 0 0 1 1-1z M5 15H4a1 1 0 0 1-1-1V4a1 1 0 0 1 1-1h10a1 1 0 0 1 1 1v1",
        "pencil": "M4 20h4L20 8a2.5 2.5 0 0 0-4-4L4 16z M14.5 5.5l4 4",
        "search": "M11 19a8 8 0 1 0 0-16 8 8 0 0 0 0 16z M21 21l-4.4-4.4",
        "close": "M18 6L6 18 M6 6l12 12",
        "alert": "M10.3 3.9L1.8 18a2 2 0 0 0 1.7 3h17a2 2 0 0 0 1.7-3L13.7 3.9a2 2 0 0 0-3.4 0z M12 9.5v4 M12 17.2h.01",
        "lock": "M5 11h14a1 1 0 0 1 1 1v8a1 1 0 0 1-1 1H5a1 1 0 0 1-1-1v-8a1 1 0 0 1 1-1z M8 11V7.5a4 4 0 0 1 8 0V11",
        "unplugged": "M12 22a10 10 0 1 0 0-20 10 10 0 0 0 0 20z M15.5 8.5l-7 7 M8.5 8.5l7 7",
        "chevron-right": "M9 5l7 7-7 7",
        "download": "M12 3v12 M7.5 10.5L12 15l4.5-4.5 M4 18.5V20a1 1 0 0 0 1 1h14a1 1 0 0 0 1-1v-1.5",
        "upload": "M12 21V9 M7.5 13.5L12 9l4.5 4.5 M4 5.5V4a1 1 0 0 1 1-1h14a1 1 0 0 1 1 1v1.5",
        "panels": "M3 4.5h18a1 1 0 0 1 1 1v13a1 1 0 0 1-1 1H3a1 1 0 0 1-1-1v-13a1 1 0 0 1 1-1z M10 4.5v15",
        "sort-up": "M12 18V6 M7.5 10.5L12 6l4.5 4.5",
        "sort-down": "M12 6v12 M7.5 13.5L12 18l4.5-4.5"
    })

    // Fixed at the authoring grid so the layer below rasterises the whole
    // icon, with the scaling applied to the finished texture rather than to
    // the geometry going into it.
    Item {
        width: 24
        height: 24
        transformOrigin: Item.TopLeft
        scale: Math.min(root.width, root.height) / 24
        x: (root.width - 24 * scale) / 2
        y: (root.height - 24 * scale) / 2

        Shape {
            anchors.fill: parent
            // A Shape is not clipped by an ancestor's `clip: true` the way a
            // Text or a Rectangle is, so an icon in a table's partly scrolled
            // last row would paint straight over the status line below it.
            // Rendering into a layer makes it an ordinary texture node, and
            // texture nodes clip.
            layer.enabled: true
            layer.smooth: true

            ShapePath {
                strokeColor: root.color
                strokeWidth: root.thickness
                fillColor: "transparent"
                capStyle: ShapePath.RoundCap
                joinStyle: ShapePath.RoundJoin
                // An unknown name draws the generic file rather than nothing
                // at all: a missing icon should never leave a blank cell.
                PathSvg {
                    path: root.paths[root.name] !== undefined ? root.paths[root.name]
                                                              : root.paths["file"]
                }
            }
        }
    }
}
