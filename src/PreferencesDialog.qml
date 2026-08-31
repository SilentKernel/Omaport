import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Four preferences. No Apply button: each control writes settings.json the
// moment it changes, so closing this dialog can never lose anything.
Dialog {
    id: root
    objectName: "preferencesDialog"

    property var theme: backend.theme
    property var settings: backend.settings

    parent: Overlay.overlay
    anchors.centerIn: parent
    modal: true
    title: qsTr("Preferences")
    standardButtons: Dialog.Close
    width: Math.round(520 * root.theme.textScale)

    ColumnLayout {
        width: parent.width
        spacing: Math.round(16 * root.theme.textScale)

        ColumnLayout {
            Layout.fillWidth: true
            spacing: Math.round(4 * root.theme.textScale)

            Label {
                text: qsTr("Default download folder")
                color: root.theme.brightForeground
                font.pixelSize: root.theme.fontSubtitle
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: Math.round(8 * root.theme.textScale)

                TextField {
                    id: folderField
                    Layout.fillWidth: true
                    // Empty means the XDG Downloads folder, which is what the
                    // transfer queue falls back to on its own.
                    text: root.settings.downloadFolder
                    placeholderText: backend.transfers.downloadFolder
                    font.pixelSize: root.theme.fontSubtitle
                    onEditingFinished: root.settings.downloadFolder = text
                }

                Button {
                    text: qsTr("Browse…")
                    onClicked: backend.chooseDownloadFolder()
                }
            }

            Label {
                text: qsTr("“Download to…” still asks per transfer, and does not change this.")
                color: root.theme.muted
                font.pixelSize: root.theme.fontBodySmall
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: Math.round(12 * root.theme.textScale)

            ColumnLayout {
                Layout.fillWidth: true
                spacing: Math.round(2 * root.theme.textScale)

                Label {
                    text: qsTr("Transfers at once")
                    color: root.theme.brightForeground
                    font.pixelSize: root.theme.fontSubtitle
                }

                Label {
                    text: qsTr("More is not always faster — one slow server stays slow.")
                    color: root.theme.muted
                    font.pixelSize: root.theme.fontBodySmall
                }
            }

            SpinBox {
                id: concurrencySpin
                from: 1
                to: 8
                value: root.settings.concurrentTransfers
                onValueModified: root.settings.concurrentTransfers = value
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: Math.round(2 * root.theme.textScale)

            CheckBox {
                objectName: "showHiddenCheck"
                text: qsTr("Show hidden files")
                checked: root.settings.showHidden
                onToggled: root.settings.showHidden = checked
            }

            Label {
                Layout.leftMargin: 12
                text: qsTr("Dotfiles are usually a remote's plumbing, so they stay out of "
                           + "the way until you ask for them.")
                color: root.theme.muted
                font.pixelSize: root.theme.fontBodySmall
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: Math.round(2 * root.theme.textScale)

            CheckBox {
                objectName: "confirmDeleteCheck"
                text: qsTr("Ask before deleting")
                checked: root.settings.confirmOnDelete
                onToggled: root.settings.confirmOnDelete = checked
            }

            Label {
                Layout.leftMargin: 12
                text: qsTr("Deleting a folder on a remote cannot be undone, and there is no "
                           + "trash to fish it out of.")
                color: root.theme.muted
                font.pixelSize: root.theme.fontBodySmall
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
        }

        Label {
            Layout.fillWidth: true
            visible: root.settings.error !== ""
            text: root.settings.error
            color: root.theme.red
            font.pixelSize: root.theme.fontBodySmall
            wrapMode: Text.WordWrap
        }
    }
}
