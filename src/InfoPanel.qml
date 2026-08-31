import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Cyberduck's Info window, as a drawer.
//
// A drawer rather than a window because this is a tiling WM: a floating Info
// window would be one more thing for the compositor to place, and it would
// cover the very listing it describes. It slides in over the right edge of the
// browser and closes with Escape.
//
// Nothing here costs anything until it is open — `backend.showInfo()` is only
// called while it is — and the checksum costs nothing even then, because
// hashing reads the whole object and is therefore a button, never a side
// effect of selecting a row.
Drawer {
    id: panel

    property var theme: backend.theme
    property var info: backend.fileInfo

    edge: Qt.RightEdge
    width: Math.min(400, parent ? parent.width * 0.9 : 400)
    height: parent ? parent.height : 0
    dim: false
    interactive: true

    background: Rectangle {
        color: panel.theme.darkBackground
        Rectangle {
            anchors.left: parent.left
            width: 1
            height: parent.height
            color: panel.theme.lighterBackground
        }
    }

    // A section heading: the only visual structure in here, so the three
    // sections read as three sections without boxes round them.
    component Section: ColumnLayout {
        property string title
        Layout.fillWidth: true
        Layout.topMargin: 14
        spacing: Math.round(6 * panel.theme.textScale)

        Label {
            text: parent.title
            color: panel.theme.accent
            font.pixelSize: panel.theme.fontBodySmall
            font.bold: true
            font.capitalization: Font.AllUppercase
        }
        Rectangle {
            Layout.fillWidth: true
            height: 1
            color: panel.theme.lighterBackground
        }
    }

    // One label-and-value line. Values are selectable, because a full remote
    // path and a checksum exist to be copied.
    component Field: RowLayout {
        property string label
        property string value
        property bool monospace: false
        visible: value !== ""
        Layout.fillWidth: true
        spacing: Math.round(8 * panel.theme.textScale)

        Label {
            text: parent.label
            color: panel.theme.muted
            font.pixelSize: panel.theme.fontBody
            Layout.preferredWidth: Math.round(92 * panel.theme.textScale)
            Layout.alignment: Qt.AlignTop
        }
        TextEdit {
            text: parent.value
            color: panel.theme.foreground
            font.pixelSize: panel.theme.fontBody
            font.family: parent.monospace ? "monospace" : Qt.application.font.family
            readOnly: true
            selectByMouse: true
            wrapMode: Text.Wrap
            Layout.fillWidth: true
        }
    }

    ScrollView {
        anchors.fill: parent
        anchors.margins: 14
        clip: true
        contentWidth: availableWidth

        ColumnLayout {
            width: parent.width
            spacing: 0

            RowLayout {
                Layout.fillWidth: true
                spacing: Math.round(8 * panel.theme.textScale)

                Glyph {
                    name: panel.info.isDir ? "folder" : "file"
                    color: panel.theme.accent
                    width: Math.round(17 * panel.theme.textScale)
                    height: Math.round(17 * panel.theme.textScale)
                }
                Label {
                    objectName: "infoName"
                    text: panel.info.name === "" ? qsTr("Nothing selected") : panel.info.name
                    color: panel.theme.brightForeground
                    font.pixelSize: panel.theme.fontTitle
                    font.bold: true
                    elide: Text.ElideMiddle
                    Layout.fillWidth: true
                }
                ToolButton {
                    text: "✕"
                    flat: true
                    onClicked: panel.close()
                }
            }

            Label {
                text: panel.info.error
                visible: panel.info.error !== ""
                color: panel.theme.red
                font.pixelSize: panel.theme.fontBodySmall
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
                Layout.topMargin: 6
            }

            // ── General ──────────────────────────────────────────────────
            Section { title: qsTr("General") }

            Field {
                label: qsTr("Where")
                value: panel.info.displayPath
                monospace: true
            }
            Field {
                label: qsTr("Kind")
                value: panel.info.isDir ? qsTr("Folder") : panel.info.mimeType
            }
            Field {
                objectName: "infoSize"
                label: qsTr("Size")
                // Both renderings: the one you read, and the one you check.
                value: panel.info.humanSize === ""
                       ? "" : qsTr("%1 (%2)").arg(panel.info.humanSize)
                                             .arg(panel.info.exactSize)
            }
            Field {
                label: qsTr("Modified")
                value: panel.info.modifiedText
            }

            RowLayout {
                Layout.fillWidth: true
                Layout.topMargin: 6
                spacing: Math.round(8 * panel.theme.textScale)
                visible: panel.info.canHash

                Button {
                    objectName: "checksumButton"
                    text: panel.info.hashing
                          ? qsTr("Hashing…")
                          : qsTr("Compute %1").arg(panel.info.hashType.toUpperCase())
                    enabled: !panel.info.hashing
                    flat: true
                    font.pixelSize: panel.theme.fontBody
                    // Never automatic: on a large object over a slow link this
                    // reads every byte of it.
                    onClicked: panel.info.fetchChecksum()
                }
                Item { Layout.fillWidth: true }
            }

            Field {
                label: panel.info.hashType.toUpperCase()
                value: panel.info.checksum
                monospace: true
            }

            // ── Permissions ──────────────────────────────────────────────
            Section { title: qsTr("Permissions") }

            PermissionsEditor {
                objectName: "permissionsEditor"
                theme: panel.theme
                info: panel.info
                Layout.fillWidth: true
                Layout.topMargin: 2
            }

            // ── Metadata ─────────────────────────────────────────────────
            Section {
                title: qsTr("Metadata")
                visible: panel.info.metadata.length > 0
            }

            Repeater {
                model: panel.info.metadata
                delegate: Field {
                    required property var modelData
                    label: modelData.key
                    value: modelData.value
                    monospace: true
                }
            }

            Item { Layout.fillHeight: true; Layout.preferredHeight: 12 }
        }
    }
}
