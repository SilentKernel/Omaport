import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: win
    width: 1080
    height: 720
    // Deliberately not scaled with the text size. Under a tiling compositor
    // the window gets the size the layout gives it and no more, so a minimum
    // that grew past the tile would not widen the window — it would lay the
    // content out past the edge of it. The panes inside compress instead.
    minimumWidth: 820
    minimumHeight: 520
    visible: true
    title: backend.currentTitle === "" ? "omaport"
                                       : backend.currentTitle + " — omaport"

    readonly property var theme: backend.theme

    Material.theme: win.theme.isDark ? Material.Dark : Material.Light
    Material.accent: win.theme.accent
    Material.background: win.theme.background
    Material.foreground: win.theme.foreground

    color: win.theme.background

    // The omarchy text size, handed to every Control that does not set its
    // own: ApplicationWindow's font propagates down the item tree, so the
    // whole window re-flows when `omarchy display text size` moves.
    font.pixelSize: win.theme.fontBody

    // A connection that never got off the ground: no bookmark, no keyring, no
    // rclone. A listing that fails once connected belongs in the browser's own
    // error bar instead, next to the path it failed on.
    property string connectionError: ""

    // The whole keyboard map, and the only window-level bindings there are.
    // ApplicationShortcut so they answer wherever focus happens to be — the
    // filter field, the table, a drawer.
    Shortcut {
        sequences: ["?"]
        context: Qt.ApplicationShortcut
        onActivated: helpSheet.opened ? helpSheet.close() : helpSheet.open()
    }

    Shortcut {
        sequences: ["F1"]
        context: Qt.ApplicationShortcut
        onActivated: helpSheet.opened ? helpSheet.close() : helpSheet.open()
    }

    Shortcut {
        sequences: ["Ctrl+,"]
        context: Qt.ApplicationShortcut
        onActivated: preferencesDialog.open()
    }

    // The pointer's half of that map: the two side buttons on a mouse, which
    // every browser spells "back" and "forward". A window-level handler for
    // the same reason the shortcuts above are application-level — a thumb
    // press answers over the file table, the toolbar and the bookmark list
    // alike, where a handler inside the browser pane would miss the last.
    //
    // An open Popup — the Info drawer, the help sheet, a dialog — does eat the
    // press, because a Popup grabs the pointer inside itself. That is the same
    // bargain every application makes with a dialog, and Escape is right there.
    //
    // Only the side buttons are accepted, so left-click, double-click and the
    // context menu are untouched.
    TapHandler {
        objectName: "historyMouseButtons"
        acceptedButtons: Qt.BackButton | Qt.ForwardButton
        enabled: backend.navigator.connected
        // `tapped`, not `singleTapped`: the latter fires only on a tap that
        // stands alone, so two quick thumb-presses — the ordinary way to go
        // back two folders — would count as one gesture and move one step.
        // Every press is its own step here.
        //
        // back() and forward() are already no-ops at the ends of the history,
        // so a press past the first folder does nothing rather than erroring.
        onTapped: function (point, button) {
            if (button === Qt.BackButton)
                backend.navigator.back()
            else
                backend.navigator.forward()
        }
    }

    HelpSheet { id: helpSheet }

    PreferencesDialog { id: preferencesDialog }

    ExportDialog { id: exportDialog }

    ConnectionDialog {
        id: connectionDialog
        objectName: "connectionDialog"
        onConnectRequested: function (bookmarkId) { backend.connector.resolve(bookmarkId) }
    }

    Connections {
        target: backend
        function onConnectionFailed(message) { win.connectionError = message }
        function onConnectionChanged() { win.connectionError = "" }
        // A transfer that could not even be queued — nothing selected, no
        // folder chooser — has no row of its own to complain in.
        function onTransferMessage(message) { win.connectionError = message }
    }

    SplitView {
        anchors.fill: parent
        orientation: Qt.Horizontal

        BookmarkList {
            objectName: "bookmarkList"
            SplitView.preferredWidth: Math.round(320 * win.theme.textScale)
            // Minimums stay literal for the same reason the window's do: they
            // are the width the panes may be squeezed to, and squeezing is the
            // right answer when the text no longer fits.
            SplitView.minimumWidth: 250
            focus: true

            onNewRequested: connectionDialog.edit("")
            onExportRequested: function (bookmarkId) { exportDialog.openExport(bookmarkId) }
            onImportRequested: exportDialog.openImport()
            onEditRequested: function (bookmarkId) { connectionDialog.edit(bookmarkId) }
            onConnectRequested: function (bookmarkId) {
                backend.connector.resolve(bookmarkId)
            }
        }

        ColumnLayout {
            SplitView.fillWidth: true
            // This one does scale: the browser's chrome is what grows with the
            // text, and the split has to hand it the room rather than let the
            // toolbar spill past the pane. Capped so that this minimum plus
            // the bookmark list's still fits the window's own minimum width.
            SplitView.minimumWidth: Math.min(Math.round(420 * win.theme.textScale), 570)
            spacing: 0

            ErrorBar {
                Layout.fillWidth: true
                message: win.connectionError
                onDismissed: win.connectionError = ""
                onRetried: {
                    win.connectionError = ""
                    if (backend.currentBookmarkId !== "")
                        backend.connector.resolve(backend.currentBookmarkId)
                }
            }

            Browser {
                id: browser
                objectName: "browser"
                Layout.fillWidth: true
                Layout.fillHeight: true
            }
        }
    }

    // The rclone engine, as a state the user can see. rclone is a runtime
    // dependency we do not ship, so "not installed" is a first-class state
    // here rather than a crash somewhere further down.
    footer: Rectangle {
        implicitHeight: Math.round(34 * win.theme.textScale)
        color: win.theme.darkBackground

        readonly property color statusColor: backend.rcloneReady ? win.theme.green
                                           : !backend.rcloneAvailable ? win.theme.red
                                           : win.theme.yellow

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 14
            anchors.rightMargin: 14
            spacing: Math.round(9 * win.theme.textScale)

            Rectangle {
                implicitWidth: Math.round(8 * win.theme.textScale)
                implicitHeight: Math.round(8 * win.theme.textScale)
                radius: 4
                color: parent.parent.statusColor
            }

            Label {
                Layout.fillWidth: true
                elide: Text.ElideRight
                text: backend.rcloneReady
                      ? "rclone engine ready"
                      : backend.rcloneMessage !== ""
                        ? backend.rcloneMessage
                        : "Starting the rclone engine..."
                color: parent.parent.statusColor
                font.pixelSize: win.theme.fontBody
            }

            Label {
                visible: !backend.keychainAvailable
                text: qsTr("no keyring — passwords are session-only")
                color: win.theme.yellow
                font.pixelSize: win.theme.fontBody
            }

            // The one piece of chrome that teaches the keyboard map, in the
            // corner omacut puts it in.
            ToolButton {
                objectName: "helpButton"
                implicitWidth: Math.round(26 * win.theme.textScale)
                implicitHeight: Math.round(26 * win.theme.textScale)
                onClicked: helpSheet.open()
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Keyboard shortcuts    ?")

                Label {
                    anchors.centerIn: parent
                    text: "?"
                    color: parent.hovered ? win.theme.brightForeground : win.theme.muted
                    font.pixelSize: win.theme.fontSubtitle
                    font.weight: Font.DemiBold
                }
            }
        }
    }
}
