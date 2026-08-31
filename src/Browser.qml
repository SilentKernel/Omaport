import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Dialogs
import QtQuick.Layouts

// The screen people live in: a remote directory, and — on Ctrl+L — the local
// one beside it.
//
// Both panes are the same component (src/FilePane.qml) over the same kind of
// C++ table model, so everything about rows, selection and the keyboard is
// written once. What lives here is the part that is not symmetric: the
// remote's toolbar, the Info drawer, and the decision about which way bytes
// travel when something is dragged, double-clicked or transferred.
FocusScope {
    id: root

    property var theme: backend.theme
    property var nav: backend.navigator
    property var listing: backend.listing

    // Which pane a file operation belongs to: the one whose table has the
    // keyboard, and the remote whenever that question does not arise.
    readonly property var activePane: (backend.localPane.visible && localSide.filePane.tableFocused)
                                      ? localSide.filePane : remotePane

    // ── The two directions, in one place each ─────────────────────────────
    // With the local pane open, a download has somewhere better to go than the
    // download folder, and an upload has something better to send than
    // whatever a file chooser turns up. Closed, both behave exactly as they
    // did before there was a second pane.
    function downloadSelection() {
        if (backend.localPane.visible)
            backend.downloadRowsToLocal(remotePane.actionRows)
        else
            backend.downloadRows(remotePane.actionRows)
    }

    function uploadHere() {
        if (backend.localPane.visible)
            backend.uploadLocalRows(localSide.filePane.actionRows)
        else
            uploadPicker.open()
    }

    function toggleLocalPane() {
        backend.localPane.toggle()
        if (backend.localPane.visible)
            localSide.focusTable()
        else
            remotePane.focusTable()
    }

    // Tab, from either table: the other pane, when there is one.
    function focusOtherPane() {
        if (!backend.localPane.visible) {
            remotePane.focusTable()
            return
        }
        if (localSide.filePane.tableFocused)
            remotePane.focusTable()
        else
            localSide.focusTable()
    }

    // The Info drawer is the only thing that costs a request per selection, so
    // it is also the only thing that decides whether to make one: nothing is
    // fetched while it is closed. It describes the remote, and only the
    // remote — a local file is a file manager's business.
    function toggleInfo() {
        if (infoPanel.opened) {
            infoPanel.close()
            return
        }
        backend.showInfo(remotePane.currentRow)
        infoPanel.open()
    }

    function focusTable() { remotePane.focusTable() }

    // The keyboard map, in one place. Everything a menu item can do has a
    // shortcut, and everything a shortcut does is also on a menu.
    //
    // The file operations follow the pane you are in — Ctrl+D duplicates in
    // the local pane when that is where the cursor is — while the two
    // transfer keys are named for a direction and keep it.
    Shortcut { sequences: ["Ctrl+Shift+N"]; onActivated: root.activePane.newFolder() }
    Shortcut { sequences: ["F2"]; onActivated: root.activePane.renameCurrent() }
    Shortcut { sequences: ["Ctrl+D"]; onActivated: root.activePane.duplicateSelection() }
    Shortcut { sequences: ["Ctrl+R", "F5"]; onActivated: root.activePane.listing.refresh() }
    Shortcut { sequences: ["Ctrl+Down"]; onActivated: root.downloadSelection() }
    Shortcut { sequences: ["Ctrl+Up"]; onActivated: root.uploadHere() }
    Shortcut { sequences: ["Ctrl+L"]; onActivated: root.toggleLocalPane() }
    Shortcut { sequences: ["Ctrl+I"]; onActivated: root.toggleInfo() }
    Shortcut { sequences: ["Ctrl+E"]; onActivated: backend.editFile(remotePane.currentRow) }
    Shortcut { sequences: ["Ctrl+G"]; onActivated: pathBar.beginEditing() }
    Shortcut { sequences: ["Alt+Left"]; onActivated: root.activePane.nav.back() }
    Shortcut { sequences: ["Alt+Right"]; onActivated: root.activePane.nav.forward() }
    Shortcut { sequences: ["Alt+Up"]; onActivated: root.activePane.nav.up() }
    Shortcut { sequences: ["Alt+Home"]; onActivated: root.activePane.nav.goHome() }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // ── The panes ─────────────────────────────────────────────────────
        // The server on the left, right beside the bookmark list that opened
        // it, and your own disk on the right: the window reads left to right
        // as bookmarks, the machine you connected to, and this one. The split
        // is the user's to move, and the whole thing collapses back to one
        // pane the moment Ctrl+L says so.
        SplitView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            orientation: Qt.Horizontal

            ColumnLayout {
                id: remoteSide
                SplitView.fillWidth: true
                SplitView.minimumWidth: 300
                spacing: 0

                // ── Toolbar ───────────────────────────────────────────────────────
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: Math.round(48 * root.theme.textScale)
                    color: root.theme.darkBackground

                    RowLayout {
                        objectName: "browserToolbar"
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        anchors.rightMargin: 10
                        spacing: Math.round(4 * root.theme.textScale)

                        Repeater {
                            // `optional` marks the two that go first when the row runs
                            // out of room, on the same reasoning as the download and
                            // upload buttons below: both have a shortcut and a
                            // context-menu entry, and back/forward/up have neither
                            // anywhere else you can click.
                            // `optional` is what goes first when the row runs out
                            // of room, and the order is how little each is missed:
                            // every one of these has a shortcut, and back and
                            // forward have the mouse's side buttons as well.
                            model: [
                                {glyph: "arrow-left", tip: qsTr("Back    Alt+←"), action: "back",
                                 floor: 300},
                                {glyph: "arrow-right", tip: qsTr("Forward    Alt+→"),
                                 action: "forward", floor: 420},
                                {glyph: "arrow-up", tip: qsTr("Up    Alt+↑"), action: "up"},
                                {glyph: "home", tip: qsTr("Home    Alt+Home"), action: "home",
                                 floor: 600},
                                {glyph: "refresh", tip: qsTr("Refresh    Ctrl+R"),
                                 action: "refresh", floor: 600}
                            ]

                            ToolButton {
                                required property var modelData
                                implicitWidth: Math.round(34 * root.theme.textScale)
                                implicitHeight: Math.round(34 * root.theme.textScale)
                                visible: modelData.floor === undefined
                                         || remoteSide.width >= Math.round(modelData.floor
                                                                           * root.theme.textScale)
                                enabled: modelData.action === "back" ? root.nav.canGoBack
                                       : modelData.action === "forward" ? root.nav.canGoForward
                                       : modelData.action === "up" ? root.nav.canGoUp
                                       : root.nav.connected
                                ToolTip.visible: hovered
                                ToolTip.text: modelData.tip

                                onClicked: {
                                    switch (modelData.action) {
                                    case "back": root.nav.back(); break
                                    case "forward": root.nav.forward(); break
                                    case "up": root.nav.up(); break
                                    case "home": root.nav.goHome(); break
                                    case "refresh": root.listing.refresh(); break
                                    }
                                }

                                Glyph {
                                    anchors.centerIn: parent
                                    name: modelData.glyph
                                    color: parent.enabled ? root.theme.foreground : root.theme.muted
                                }
                            }
                        }

                        PathBar {
                            id: pathBar
                            Layout.fillWidth: true
                            // Where you are outranks what you are filtering for: in a
                            // narrow window the filter gives up its width first.
                            // Not scaled: a minimum that grew with the text would stop
                            // the row from compressing in a narrow window, and the
                            // toolbar would spill off the edge rather than tighten.
                            // Both this and the filter's minimum are what the row
                            // gives back at the top of omarchy's text-size range.
                            Layout.minimumWidth: 70
                            Layout.leftMargin: 6
                            Layout.rightMargin: 6
                            onPathEntered: function (path) {
                                root.nav.goTo(path)
                                root.focusTable()
                            }
                        }

                        TextField {
                            id: filterField
                            objectName: "listingFilterField"
                            // fillWidth with a maximum, rather than a plain preferred
                            // width: a row that has run out of space only takes it
                            // back from the items that offered to give it, and at a
                            // large text size this field is one of the two that can.
                            Layout.fillWidth: true
                            Layout.preferredWidth: Math.round(190 * root.theme.textScale)
                            Layout.maximumWidth: Math.round(190 * root.theme.textScale)
                            Layout.minimumWidth: 90
                            // "/" still reaches it, and Escape still clears it, so
                            // in a pane too narrow to hold it the field is the
                            // next thing to go after the arrows.
                            visible: remoteSide.width >= Math.round(480 * root.theme.textScale)
                            placeholderText: qsTr("Filter    /")
                            font.pixelSize: root.theme.fontSubtitle
                            enabled: root.nav.connected
                            onTextChanged: root.listing.filter = text
                            Keys.onEscapePressed: {
                                text = ""
                                root.focusTable()
                            }
                            Keys.onDownPressed: root.focusTable()
                            onAccepted: root.focusTable()

                            Glyph {
                                anchors.right: parent.right
                                anchors.rightMargin: 6
                                anchors.verticalCenter: parent.verticalCenter
                                name: "search"
                                color: root.theme.muted
                                width: Math.round(14 * root.theme.textScale)
                                height: Math.round(14 * root.theme.textScale)
                                visible: filterField.text === ""
                            }
                        }

                        ToolButton {
                            implicitWidth: Math.round(34 * root.theme.textScale)
                            implicitHeight: Math.round(34 * root.theme.textScale)
                            // The first chrome to go in a narrow window: every one of
                            // these three has a shortcut and a context-menu entry, and
                            // the path bar does not.
                            visible: remoteSide.width >= Math.round(700 * root.theme.textScale)
                            enabled: root.nav.connected && remotePane.actionRows.length > 0
                            onClicked: root.downloadSelection()
                            ToolTip.visible: hovered
                            ToolTip.text: remotePane.actionRows.length > 1
                                          ? qsTr("Download %1 items    Ctrl+↓")
                                            .arg(remotePane.actionRows.length)
                                          : qsTr("Download    Ctrl+↓")
                            Glyph {
                                anchors.centerIn: parent
                                name: "download"
                                color: parent.enabled ? root.theme.foreground : root.theme.muted
                            }
                        }

                        ToolButton {
                            implicitWidth: Math.round(34 * root.theme.textScale)
                            implicitHeight: Math.round(34 * root.theme.textScale)
                            visible: remoteSide.width >= Math.round(700 * root.theme.textScale)
                            enabled: root.nav.connected
                            onClicked: root.uploadHere()
                            ToolTip.visible: hovered
                            ToolTip.text: qsTr("Upload    Ctrl+↑")
                            Glyph {
                                anchors.centerIn: parent
                                name: "upload"
                                color: parent.enabled ? root.theme.foreground : root.theme.muted
                            }
                        }

                        ToolButton {
                            implicitWidth: Math.round(34 * root.theme.textScale)
                            implicitHeight: Math.round(34 * root.theme.textScale)
                            visible: remoteSide.width >= Math.round(700 * root.theme.textScale)
                            enabled: root.nav.connected
                            onClicked: remotePane.newFolder()
                            ToolTip.visible: hovered
                            ToolTip.text: qsTr("New folder    Ctrl+Shift+N")
                            Glyph {
                                anchors.centerIn: parent
                                name: "folder-plus"
                                color: parent.enabled ? root.theme.foreground : root.theme.muted
                            }
                        }

                        // The one control that is not about the remote at all:
                        // the second pane, which is what makes a drag out of the
                        // browser possible in the first place. Never optional —
                        // a mode you cannot find is a mode nobody uses.
                        ToolButton {
                            objectName: "localPaneButton"
                            implicitWidth: Math.round(34 * root.theme.textScale)
                            implicitHeight: Math.round(34 * root.theme.textScale)
                            checkable: true
                            checked: backend.localPane.visible
                            onClicked: root.toggleLocalPane()
                            ToolTip.visible: hovered
                            ToolTip.text: qsTr("Local files    Ctrl+L")
                            Glyph {
                                anchors.centerIn: parent
                                name: "panels"
                                color: backend.localPane.visible ? root.theme.accent
                                                                 : root.theme.foreground
                            }
                        }

                        ToolButton {
                            text: qsTr("View")
                            font.pixelSize: root.theme.fontBody
                            enabled: root.nav.connected
                            onClicked: viewMenu.open()

                            Menu {
                                id: viewMenu
                                y: parent.height

                                MenuItem {
                                    text: qsTr("Folders first")
                                    checkable: true
                                    checked: root.listing.directoriesFirst
                                    onTriggered: root.listing.directoriesFirst = checked
                                }
                                MenuItem {
                                    text: qsTr("Permissions column")
                                    checkable: true
                                    checked: root.listing.showPermissions
                                    // Remembered against the bookmark, so an SFTP host
                                    // keeps the column and an S3 bucket keeps its
                                    // cheap one-request listings.
                                    onTriggered: backend.setShowPermissions(checked)
                                }
                                MenuSeparator {}
                                MenuItem {
                                    text: qsTr("Disconnect")
                                    onTriggered: backend.disconnectRemote()
                                }
                            }
                        }
                    }
                }

                FilePane {
                    id: remotePane
                    objectName: "remoteFilePane"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    focus: true

                    nav: root.nav
                    listing: root.listing
                    namePrefix: "listing"

                    dragKey: "omaport/remote-rows"
                    acceptKey: "omaport/local-rows"
                    dropLabel: qsTr("Upload to %1").arg(root.nav.path === "" ? "/"
                                                                            : "/" + root.nav.path)

                    // Enter on a file, a double click, or the menu: down to
                    // the local pane when it is open, into the download
                    // folder when it is not.
                    onTransferRequested: function (rows) {
                        if (backend.localPane.visible)
                            backend.downloadRowsToLocal(rows)
                        else
                            backend.downloadRows(rows)
                    }
                    // A drag in from the local pane is an upload; a drag in
                    // from a file manager always was.
                    onRowsDropped: function (rows) { backend.uploadLocalRows(rows) }
                    onUrlsDropped: function (urls) { backend.upload(urls) }

                    onInfoRequested: function (row) {
                        backend.showInfo(row)
                        infoPanel.open()
                    }
                    onEditRequested: function (row) { backend.editFile(row) }
                    onUploadRequested: root.uploadHere()

                    onFilterFocused: {
                        filterField.forceActiveFocus()
                        filterField.selectAll()
                    }
                    onFilterCleared: filterField.text = ""
                    onTabPressed: root.focusOtherPane()
                }
            }
            LocalPane {
                id: localSide
                objectName: "localPane"
                visible: backend.localPane.visible
                SplitView.preferredWidth: Math.round(parent.width * 0.45)
                // Literal, like every other pane minimum here: squeezing is
                // the right answer when the text no longer fits.
                SplitView.minimumWidth: 240
                onTabPressed: root.focusOtherPane()
            }
        }

        TransferPanel {
            objectName: "transferPanel"
            Layout.fillWidth: true
        }
    }

    // Cyberduck's Info window, over the right edge rather than floating above
    // the browser it describes.
    InfoPanel {
        id: infoPanel
        objectName: "infoPanel"
        parent: Overlay.overlay
    }

    // Following the selection, but only while anyone is looking: an open
    // drawer re-inspects on every arrow key, a closed one never does.
    Connections {
        target: remotePane
        function onCurrentRowChanged() {
            if (infoPanel.opened)
                backend.showInfo(remotePane.currentRow)
        }
    }

    // A saved edit changes what the drawer is showing, so it re-reads.
    Connections {
        target: backend.fileEditor
        function onUploadFinished(ok, error) {
            if (ok && infoPanel.opened)
                backend.showInfo(remotePane.currentRow)
        }
    }

    // The platform file chooser, which under Omarchy is the desktop portal —
    // the same one "Download to…" opens from the C++ side. Only reached with
    // the local pane closed: with it open there is a better answer on screen.
    FileDialog {
        id: uploadPicker
        title: qsTr("Upload to %1").arg(root.nav.path === "" ? "/" : "/" + root.nav.path)
        fileMode: FileDialog.OpenFiles
        onAccepted: backend.upload(selectedFiles)
    }
}
