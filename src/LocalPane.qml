import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// The local half of the two-sided browser: your own disk, in the same table
// the remote is shown in.
//
// It exists so files can go *out* of Omaport as well as in. A Wayland drag out
// of the remote pane would have to hand over a URI for a file that has not
// been downloaded yet, so instead the destination comes to the application:
// drag a row across, press Ctrl+↑ or Ctrl+↓, or use the buttons.
//
// The listing underneath is rclone's `:local:` backend — the same engine, the
// same endpoints and the same model the remote side uses, which is why
// nothing in FilePane has to know which side it is drawing.
FocusScope {
    id: root

    property var theme: backend.theme
    property var nav: backend.localPane.navigator
    property var listing: backend.localPane.listing

    // The table itself, so the host can hand it the keyboard and read what is
    // selected in it.
    readonly property alias filePane: files

    signal tabPressed()

    function focusTable() { files.focusTable() }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // ── Toolbar ───────────────────────────────────────────────────────
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: Math.round(48 * root.theme.textScale)
            color: root.theme.darkBackground

            RowLayout {
                objectName: "localToolbar"
                anchors.fill: parent
                anchors.leftMargin: 10
                anchors.rightMargin: 10
                spacing: Math.round(4 * root.theme.textScale)

                Repeater {
                    // The same five as the browser's, in the same order and
                    // with the same two marked `optional`: this pane is
                    // narrower than that one, and these are the first to go.
                    model: [
                        {glyph: "arrow-left", tip: qsTr("Back    Alt+←"), action: "back",
                         floor: 300},
                        {glyph: "arrow-right", tip: qsTr("Forward    Alt+→"),
                         action: "forward", floor: 420},
                        {glyph: "arrow-up", tip: qsTr("Up    Alt+↑"), action: "up"},
                        {glyph: "home", tip: qsTr("Home    Alt+Home"), action: "home",
                         floor: 520},
                        {glyph: "refresh", tip: qsTr("Refresh    Ctrl+R"), action: "refresh",
                         floor: 600}
                    ]

                    ToolButton {
                        required property var modelData
                        implicitWidth: Math.round(34 * root.theme.textScale)
                        implicitHeight: Math.round(34 * root.theme.textScale)
                        visible: modelData.floor === undefined
                                 || root.width >= Math.round(modelData.floor
                                                             * root.theme.textScale)
                        enabled: modelData.action === "back" ? root.nav.canGoBack
                               : modelData.action === "forward" ? root.nav.canGoForward
                               : modelData.action === "up" ? root.nav.canGoUp
                               : true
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
                    id: localPathBar
                    objectName: "localPathBar"
                    Layout.fillWidth: true
                    // Not scaled, for the same reason the browser's is not: a
                    // minimum that grew with the text would stop the row from
                    // compressing and spill it past the pane's edge.
                    Layout.minimumWidth: 70
                    Layout.leftMargin: 6
                    Layout.rightMargin: 6
                    navigator: root.nav
                    onPathEntered: function (path) {
                        root.nav.goTo(path)
                        root.focusTable()
                    }
                }

                TextField {
                    id: localFilterField
                    objectName: "localFilterField"
                    Layout.fillWidth: true
                    Layout.preferredWidth: Math.round(150 * root.theme.textScale)
                    Layout.maximumWidth: Math.round(150 * root.theme.textScale)
                    Layout.minimumWidth: 70
                    visible: root.width >= Math.round(480 * root.theme.textScale)
                    placeholderText: qsTr("Filter    /")
                    font.pixelSize: root.theme.fontSubtitle
                    onTextChanged: root.listing.filter = text
                    Keys.onEscapePressed: {
                        text = ""
                        root.focusTable()
                    }
                    Keys.onDownPressed: root.focusTable()
                    onAccepted: root.focusTable()
                }

                ToolButton {
                    objectName: "localFolderButton"
                    implicitWidth: Math.round(34 * root.theme.textScale)
                    implicitHeight: Math.round(34 * root.theme.textScale)
                    visible: root.width >= Math.round(520 * root.theme.textScale)
                    onClicked: backend.chooseLocalFolder()
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Open another folder…")
                    Glyph {
                        anchors.centerIn: parent
                        name: "folder"
                        color: root.theme.foreground
                    }
                }

                ToolButton {
                    objectName: "localUploadButton"
                    implicitWidth: Math.round(34 * root.theme.textScale)
                    implicitHeight: Math.round(34 * root.theme.textScale)
                    enabled: backend.navigator.connected && files.actionRows.length > 0
                    onClicked: backend.uploadLocalRows(files.actionRows)
                    ToolTip.visible: hovered
                    ToolTip.text: files.actionRows.length > 1
                                  ? qsTr("Upload %1 items    Ctrl+↑").arg(files.actionRows.length)
                                  : qsTr("Upload    Ctrl+↑")
                    Glyph {
                        anchors.centerIn: parent
                        name: "upload"
                        color: parent.enabled ? root.theme.accent : root.theme.muted
                    }
                }
            }
        }

        FilePane {
            id: files
            objectName: "localFilePane"
            Layout.fillWidth: true
            Layout.fillHeight: true

            nav: root.nav
            listing: root.listing
            namePrefix: "local"
            isLocal: true

            // What this pane's drags carry, and what it takes from the other
            // one. A row dragged in from the remote is a download.
            dragKey: "omaport/local-rows"
            acceptKey: "omaport/remote-rows"
            dropLabel: qsTr("Download to %1").arg(backend.localPane.directory)
            transferLabel: qsTr("Upload")
            transferLabelMany: qsTr("Upload %1 items")

            // Every direction, one call each: this pane's rows go up, the
            // remote's rows come down, and a file manager's URIs are copied
            // in beside them.
            onTransferRequested: function (rows) { backend.uploadLocalRows(rows) }
            onRowsDropped: function (rows) { backend.downloadRowsToLocal(rows) }
            onUrlsDropped: function (urls) { backend.copyIntoLocal(urls) }

            onFilterFocused: {
                localFilterField.forceActiveFocus()
                localFilterField.selectAll()
            }
            onFilterCleared: localFilterField.text = ""
            onTabPressed: root.tabPressed()
        }
    }
}
