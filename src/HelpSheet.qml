import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Every keybinding in Omaport, on one screen.
//
// A wrong help sheet is worse than none, so this list is not maintained by
// hand alone: each row that corresponds to a real `Shortcut` carries that
// shortcut's key sequence, and a test walks the loaded QML tree collecting
// every declared sequence and fails if one of them is missing here. Rows for
// things that are not Shortcuts — the arrow keys, type-ahead, double-click —
// carry an empty `sequence` and are simply documentation.
Popup {
    id: sheet
    objectName: "helpSheet"

    property var theme: backend.theme

    // The groups, in the order someone meets them: pick a bookmark, move
    // around, act on a file, watch the queue.
    readonly property var groups: [
        {
            title: qsTr("Bookmarks"),
            items: [
                {keys: "Ctrl N", action: qsTr("New bookmark"), sequence: "Ctrl+N"},
                {keys: "/", action: qsTr("Filter the bookmark list"), sequence: "/"},
                {keys: "Enter", action: qsTr("Connect to the selected bookmark"), sequence: ""},
                {keys: "Delete", action: qsTr("Remove the selected bookmark"), sequence: ""}
            ]
        },
        {
            title: qsTr("Navigating"),
            items: [
                {keys: "↑ ↓", action: qsTr("Move through the listing"), sequence: ""},
                {keys: "Enter", action: qsTr("Open a folder, download a file"), sequence: ""},
                {keys: "Backspace", action: qsTr("Up one level"), sequence: ""},
                {keys: "Alt ←", action: qsTr("Back"), sequence: "Alt+Left"},
                {keys: "Alt →", action: qsTr("Forward"), sequence: "Alt+Right"},
                {keys: "Mouse ←", action: qsTr("Back"), sequence: ""},
                {keys: "Mouse →", action: qsTr("Forward"), sequence: ""},
                {keys: "Alt ↑", action: qsTr("Up one level"), sequence: "Alt+Up"},
                {keys: "Alt Home", action: qsTr("Back to the bookmark's own folder"),
                 sequence: "Alt+Home"},
                {keys: "Ctrl G", action: qsTr("Type a path"), sequence: "Ctrl+G"},
                {keys: "/", action: qsTr("Filter this directory, Escape clears it"),
                 sequence: ""},
                {keys: "a–z", action: qsTr("Type-ahead: jump to the matching row"),
                 sequence: ""},
                {keys: "Home End", action: qsTr("First and last row"), sequence: ""},
                {keys: "Ctrl R", action: qsTr("Refresh"), sequence: "Ctrl+R"},
                {keys: "F5", action: qsTr("Refresh"), sequence: "F5"}
            ]
        },
        {
            title: qsTr("Selecting"),
            items: [
                {keys: "Ctrl click", action: qsTr("Add a row to the selection, or take it out"),
                 sequence: ""},
                {keys: "Shift click", action: qsTr("Select everything up to here"), sequence: ""},
                {keys: "Shift ↑ ↓", action: qsTr("Grow or shrink the selection"), sequence: ""},
                {keys: "Ctrl A", action: qsTr("Select everything in the folder"), sequence: ""}
            ]
        },
        {
            title: qsTr("Files"),
            items: [
                {keys: "Ctrl ↓", action: qsTr("Download the selection"),
                 sequence: "Ctrl+Down"},
                {keys: "Ctrl ↑", action: qsTr("Upload files here"), sequence: "Ctrl+Up"},
                {keys: "Ctrl L", action: qsTr("Show or hide the local file pane"),
                 sequence: "Ctrl+L"},
                {keys: "Tab", action: qsTr("Move between the local and remote panes"),
                 sequence: ""},
                {keys: "Ctrl Shift N", action: qsTr("New folder"), sequence: "Ctrl+Shift+N"},
                {keys: "F2", action: qsTr("Rename"), sequence: "F2"},
                {keys: "Ctrl D", action: qsTr("Duplicate"), sequence: "Ctrl+D"},
                {keys: "Delete", action: qsTr("Delete"), sequence: ""},
                {keys: "Ctrl I", action: qsTr("Info drawer for the selected item"),
                 sequence: "Ctrl+I"},
                {keys: "Ctrl E", action: qsTr("Edit the selected file in $EDITOR"),
                 sequence: "Ctrl+E"}
            ]
        },
        {
            title: qsTr("Application"),
            items: [
                {keys: "Ctrl ,", action: qsTr("Preferences"), sequence: "Ctrl+,"},
                {keys: "?", action: qsTr("Show these shortcuts"), sequence: "?"},
                {keys: "F1", action: qsTr("Show these shortcuts"), sequence: "F1"},
                {keys: "Escape", action: qsTr("Close this sheet"), sequence: ""}
            ]
        }
    ]

    // Every sequence this sheet claims to document, flattened. The
    // completeness test reads exactly this.
    readonly property var sequences: {
        let all = []
        for (const group of groups) {
            for (const item of group.items) {
                if (item.sequence !== "")
                    all.push(item.sequence)
            }
        }
        return all
    }

    modal: true
    dim: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    padding: 0

    parent: Overlay.overlay
    anchors.centerIn: Overlay.overlay
    width: Math.min(parent ? parent.width - 80 : 720, 760)
    height: Math.min(parent ? parent.height - 80 : 620, content.implicitHeight + 92)

    background: Rectangle {
        color: sheet.theme.darkBackground
        radius: 12
        border.width: 1
        border.color: sheet.theme.lighterBackground
    }

    contentItem: ColumnLayout {
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            Layout.margins: 20
            Layout.bottomMargin: 6

            Label {
                Layout.fillWidth: true
                text: qsTr("Keyboard shortcuts")
                color: sheet.theme.brightForeground
                font.pixelSize: Math.round(17 * sheet.theme.textScale)
                font.weight: Font.DemiBold
            }

            Label {
                text: qsTr("Escape to close")
                color: sheet.theme.muted
                font.pixelSize: sheet.theme.fontBody
            }
        }

        Flickable {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.leftMargin: 20
            Layout.rightMargin: 12
            Layout.bottomMargin: 20
            clip: true
            contentHeight: content.implicitHeight
            boundsBehavior: Flickable.StopAtBounds

            ScrollBar.vertical: ScrollBar {}

            // Two columns of groups, so the whole map fits without scrolling
            // on any window worth calling a window.
            GridLayout {
                id: content
                width: parent.width - 14
                columns: 2
                columnSpacing: 34
                rowSpacing: 4

                Repeater {
                    model: sheet.groups

                    ColumnLayout {
                        required property var modelData
                        Layout.alignment: Qt.AlignTop
                        Layout.fillWidth: true
                        Layout.bottomMargin: 14
                        spacing: Math.round(3 * sheet.theme.textScale)

                        Label {
                            text: modelData.title
                            color: sheet.theme.accent
                            font.pixelSize: sheet.theme.fontBody
                            font.weight: Font.DemiBold
                            bottomPadding: 4
                        }

                        Repeater {
                            model: modelData.items

                            RowLayout {
                                required property var modelData
                                Layout.fillWidth: true
                                spacing: Math.round(14 * sheet.theme.textScale)

                                Label {
                                    Layout.preferredWidth: Math.round(108 * sheet.theme.textScale)
                                    horizontalAlignment: Text.AlignRight
                                    text: modelData.keys
                                    color: sheet.theme.brightForeground
                                    font.pixelSize: sheet.theme.fontBody
                                    font.family: "monospace"
                                }

                                Label {
                                    Layout.fillWidth: true
                                    text: modelData.action
                                    color: sheet.theme.darkForeground
                                    font.pixelSize: sheet.theme.fontBody
                                    elide: Text.ElideRight
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
