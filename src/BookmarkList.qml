import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// The launch surface: recents on top, every bookmark below. Keyboard-first,
// Omarchy-style — Ctrl+N new, / filter, Enter connect, Delete remove.
FocusScope {
    id: root

    property var theme: backend.theme
    property string filter: ""

    signal connectRequested(string bookmarkId)
    signal editRequested(string bookmarkId)
    signal newRequested()
    // An empty id means "offer the whole list"; a real one pre-ticks that
    // bookmark, which is what the row's own Export… means.
    signal exportRequested(string bookmarkId)
    signal importRequested()

    Shortcut {
        sequences: ["Ctrl+N"]
        onActivated: root.newRequested()
    }

    Shortcut {
        sequences: ["/"]
        onActivated: filterField.forceActiveFocus()
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            Layout.margins: 12
            spacing: Math.round(8 * root.theme.textScale)

            TextField {
                id: filterField
                Layout.fillWidth: true
                // Without a floor the field keeps its implicit width and pushes
                // the list menu off the end of a narrow sidebar.
                Layout.minimumWidth: 90
                placeholderText: qsTr("Filter bookmarks    /")
                text: root.filter
                onTextChanged: root.filter = text
                Keys.onEscapePressed: {
                    text = ""
                    list.forceActiveFocus()
                }
                Keys.onDownPressed: list.forceActiveFocus()
            }

            AccentButton {
                objectName: "newBookmarkButton"
                text: qsTr("New")
                onClicked: root.newRequested()
                ToolTip.visible: hovered
                ToolTip.text: qsTr("New bookmark    Ctrl+N")
            }

            // Everything that acts on the list rather than on one bookmark.
            ToolButton {
                objectName: "bookmarkListMenuButton"
                implicitWidth: Math.round(32 * root.theme.textScale)
                text: "\u22ef"
                onClicked: listMenu.popup()
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Export and import bookmarks")

                Menu {
                    id: listMenu

                    MenuItem {
                        text: qsTr("Export…")
                        enabled: backend.bookmarks.count > 0
                        // No id: the dialog opens on the whole list with
                        // everything ticked.
                        onTriggered: root.exportRequested("")
                    }

                    MenuItem {
                        text: qsTr("Import…")
                        onTriggered: root.importRequested()
                    }
                }
            }
        }

        // Recents. Hidden entirely until something has actually been used, so
        // a fresh install is not half empty chrome.
        ColumnLayout {
            id: recents
            Layout.fillWidth: true
            Layout.leftMargin: 12
            Layout.rightMargin: 12
            Layout.bottomMargin: 8
            spacing: Math.round(6 * root.theme.textScale)

            property var items: []
            visible: items.length > 0

            function refresh() { items = backend.bookmarks.recent(5) }

            Label {
                text: qsTr("Recent")
                color: root.theme.muted
                font.pixelSize: root.theme.fontBodySmall
                font.capitalization: Font.AllUppercase
            }

            Flow {
                Layout.fillWidth: true
                spacing: Math.round(6 * root.theme.textScale)

                Repeater {
                    model: recents.items

                    delegate: Button {
                        required property var modelData
                        text: modelData.displayName
                        flat: true
                        onClicked: root.connectRequested(modelData.id)
                    }
                }
            }
        }

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            ListView {
                id: list
                anchors.fill: parent
                focus: true
                clip: true
                model: backend.bookmarks
                currentIndex: 0
                ScrollBar.vertical: ScrollBar {}

                Keys.onReturnPressed: list.activateCurrent()
                Keys.onEnterPressed: list.activateCurrent()
                Keys.onDeletePressed: list.confirmDelete()

                function activateCurrent() {
                    if (currentItem)
                        root.connectRequested(currentItem.bookmarkId)
                }

                function confirmDelete() {
                    if (!currentItem)
                        return
                    deleteDialog.bookmarkId = currentItem.bookmarkId
                    deleteDialog.bookmarkName = currentItem.displayName
                    deleteDialog.open()
                }

                delegate: ItemDelegate {
                    id: row
                    required property int index
                    required property string bookmarkId
                    required property string displayName
                    required property string subtitle
                    required property string protocolName
                    required property bool connectable

                    width: ListView.view.width
                    highlighted: ListView.isCurrentItem

                    // The filter hides rows rather than rebuilding the model, so
                    // the selection and scroll position survive typing.
                    visible: root.filter === ""
                             || displayName.toLowerCase().indexOf(root.filter.toLowerCase()) >= 0
                             || subtitle.toLowerCase().indexOf(root.filter.toLowerCase()) >= 0
                    height: visible ? 58 : 0

                    onClicked: {
                        list.currentIndex = index
                        row.forceActiveFocus()
                    }
                    onDoubleClicked: root.connectRequested(bookmarkId)

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 14
                        anchors.rightMargin: 14
                        spacing: Math.round(12 * root.theme.textScale)

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 1

                            Label {
                                Layout.fillWidth: true
                                text: row.displayName
                                color: root.theme.brightForeground
                                elide: Text.ElideRight
                                font.pixelSize: root.theme.fontTitle
                            }

                            Label {
                                Layout.fillWidth: true
                                text: row.subtitle
                                color: root.theme.darkForeground
                                elide: Text.ElideMiddle
                                font.pixelSize: root.theme.fontBody
                            }
                        }

                        Label {
                            text: row.protocolName
                            color: row.connectable ? root.theme.muted : root.theme.yellow
                            font.pixelSize: root.theme.fontBodySmall
                        }
                    }

                    TapHandler {
                        acceptedButtons: Qt.RightButton
                        onTapped: {
                            list.currentIndex = row.index
                            contextMenu.popup()
                        }
                    }

                    Menu {
                        id: contextMenu
                        MenuItem {
                            // Dead without an engine to connect through, and
                            // the browser says why in so many words.
                            text: qsTr("Connect")
                            enabled: row.connectable && backend.rcloneAvailable
                            onTriggered: root.connectRequested(row.bookmarkId)
                        }
                        MenuItem {
                            text: qsTr("Edit…")
                            onTriggered: root.editRequested(row.bookmarkId)
                        }
                        MenuItem {
                            text: qsTr("Duplicate")
                            onTriggered: backend.bookmarks.duplicate(row.bookmarkId)
                        }
                        MenuItem {
                            text: qsTr("Export…")
                            onTriggered: root.exportRequested(row.bookmarkId)
                        }
                        MenuSeparator {}
                        MenuItem {
                            text: qsTr("Delete")
                            onTriggered: list.confirmDelete()
                        }
                    }
                }
            }

            Label {
                anchors.centerIn: parent
                width: parent.width - 32
                visible: backend.bookmarks.count === 0 && !backend.bookmarks.loadFailed
                // Telling someone to make a bookmark while rclone is missing
                // sends them round a loop they cannot leave.
                text: backend.rcloneAvailable
                      ? qsTr("No bookmarks yet.\nPress Ctrl+N to add one.")
                      : qsTr("rclone is not installed.\nInstall it, then press Ctrl+N to "
                             + "add your first bookmark.")
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                color: root.theme.darkForeground
                font.pixelSize: root.theme.fontTitle
            }
        }

        // The store failing to load is loud, names the file, and says it was
        // left exactly as it was found. Retry re-reads it, which is what you
        // want after fixing the file in an editor.
        ErrorBar {
            objectName: "bookmarkErrorBar"
            Layout.fillWidth: true
            message: backend.bookmarks.error
            onRetried: backend.bookmarks.load()
            onDismissed: backend.bookmarks.load()
        }
    }

    Dialog {
        id: deleteDialog
        property string bookmarkId: ""
        property string bookmarkName: ""

        title: qsTr("Delete bookmark")
        modal: true
        anchors.centerIn: Overlay.overlay
        // A width of its own. Without one the dialog sizes itself to a label
        // that wraps to whatever width it is given, and the two chase each
        // other — which Qt reports as a binding loop the moment anything
        // (a theme switch, a text-size change) forces a re-layout.
        width: Math.round(380 * root.theme.textScale)
        standardButtons: Dialog.Cancel | Dialog.Ok

        Material.accent: root.theme.red
        Material.background: root.theme.lighterBackground

        Label {
            text: qsTr("Delete “%1”? Its saved password is removed too.")
                    .arg(deleteDialog.bookmarkName)
            color: root.theme.foreground
            wrapMode: Text.WordWrap
        }

        onAccepted: {
            backend.savePassword(deleteDialog.bookmarkId, "", "")
            backend.bookmarks.remove(deleteDialog.bookmarkId)
            recents.refresh()
        }
    }

    Component.onCompleted: recents.refresh()

    Connections {
        target: backend.bookmarks
        function onCountChanged() { recents.refresh() }
    }
}
