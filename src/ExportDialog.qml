import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Dialogs
import QtQuick.Layouts

// Bookmarks out of this machine and into another one: tick one, two, or all of
// them, give the file a password, and the file that lands carries the saved
// passwords too. Import is the same dialog with the arrow turned round.
//
// One dialog rather than two because the two halves share everything that
// matters — the password field, the warning, the result line — and differ only
// in whether there is a list to tick.
Dialog {
    id: dialog
    objectName: "exportDialog"

    property var theme: backend.theme
    // "export" or "import". Set through openExport()/openImport(), never bound.
    property string mode: "export"
    // Every bookmark, each with a `checked` flag the list edits in place.
    property var entries: []
    property string status: ""
    property bool failed: false

    title: mode === "export" ? qsTr("Export bookmarks") : qsTr("Import bookmarks")
    modal: true
    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.round(460 * dialog.theme.textScale)
    closePolicy: Popup.CloseOnEscape

    Material.background: dialog.theme.lighterBackground
    Material.foreground: dialog.theme.foreground
    Material.accent: dialog.theme.accent

    // Opens on the whole list, or with one bookmark already ticked — which is
    // what the row context menu's "Export…" wants.
    function openExport(preselectedId) {
        dialog.mode = "export"
        dialog.entries = dialog.collect(preselectedId)
        dialog.clearFields()
        dialog.open()
    }

    function openImport() {
        dialog.mode = "import"
        dialog.entries = []
        dialog.clearFields()
        dialog.open()
    }

    // The bookmark list as plain objects the Repeater can tick, from the model's
    // own map-shaped accessor — nothing here has to know about roles.
    function collect(preselectedId) {
        var all = backend.bookmarks.list()
        var list = []
        for (var i = 0; i < all.length; ++i) {
            list.push({
                id: all[i].id,
                displayName: all[i].displayName,
                subtitle: all[i].subtitle,
                // Nothing preselected means everything: exporting the lot is
                // the common case, and unticking is quicker than ticking.
                checked: preselectedId === undefined || preselectedId === ""
                         || preselectedId === all[i].id
            })
        }
        return list
    }

    function clearFields() {
        dialog.status = ""
        dialog.failed = false
        passwordField.text = ""
        confirmField.text = ""
    }

    readonly property var checkedIds: {
        var ids = []
        for (var i = 0; i < entries.length; ++i)
            if (entries[i].checked)
                ids.push(entries[i].id)
        return ids
    }

    readonly property bool ready: dialog.mode === "export"
        ? checkedIds.length > 0 && passwordField.text !== ""
          && passwordField.text === confirmField.text
        : passwordField.text !== ""

    ColumnLayout {
        width: parent.width
        spacing: Math.round(12 * dialog.theme.textScale)

        Label {
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            color: dialog.theme.darkForeground
            font.pixelSize: dialog.theme.fontBody
            text: dialog.mode === "export"
                  ? qsTr("The file carries the saved passwords of everything you tick. "
                         + "It is encrypted with the password below and readable with "
                         + "nothing else — including by you, if you lose it.")
                  : qsTr("Imported bookmarks are added alongside the ones you have. "
                         + "Nothing already here is replaced.")
        }

        // The pick list, export only.
        ColumnLayout {
            Layout.fillWidth: true
            visible: dialog.mode === "export"
            spacing: Math.round(4 * dialog.theme.textScale)

            RowLayout {
                Layout.fillWidth: true
                spacing: Math.round(8 * dialog.theme.textScale)

                Label {
                    Layout.fillWidth: true
                    text: qsTr("%1 of %2 selected").arg(dialog.checkedIds.length)
                                                   .arg(dialog.entries.length)
                    color: dialog.theme.muted
                    font.pixelSize: dialog.theme.fontBodySmall
                }

                Button {
                    objectName: "selectAllButton"
                    text: qsTr("All")
                    flat: true
                    onClicked: dialog.setAllChecked(true)
                }

                Button {
                    text: qsTr("None")
                    flat: true
                    onClicked: dialog.setAllChecked(false)
                }
            }

            Frame {
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(220, Math.max(60, dialog.entries.length * 44))

                ScrollView {
                    anchors.fill: parent
                    clip: true

                    ColumnLayout {
                        width: parent.width
                        spacing: 0

                        Repeater {
                            model: dialog.entries

                            delegate: CheckBox {
                                required property int index
                                required property var modelData

                                Layout.fillWidth: true
                                checked: modelData.checked
                                text: modelData.displayName + "   " + modelData.subtitle
                                onToggled: dialog.setChecked(index, checked)
                            }
                        }
                    }
                }
            }
        }

        TextField {
            id: passwordField
            objectName: "exportPasswordField"
            Layout.fillWidth: true
            echoMode: TextInput.Password
            placeholderText: qsTr("Password")
        }

        TextField {
            id: confirmField
            objectName: "exportConfirmField"
            Layout.fillWidth: true
            visible: dialog.mode === "export"
            echoMode: TextInput.Password
            placeholderText: qsTr("Password again")
        }

        Label {
            Layout.fillWidth: true
            visible: dialog.mode === "export" && confirmField.text !== ""
                     && confirmField.text !== passwordField.text
            text: qsTr("The two passwords are not the same.")
            color: dialog.theme.yellow
            font.pixelSize: dialog.theme.fontBody
        }

        Label {
            objectName: "exportStatusLabel"
            Layout.fillWidth: true
            visible: dialog.status !== ""
            wrapMode: Text.WordWrap
            text: dialog.status
            color: dialog.failed ? dialog.theme.red : dialog.theme.green
            font.pixelSize: dialog.theme.fontBody
        }
    }

    function setChecked(index, checked) {
        var copy = dialog.entries.slice()
        copy[index] = {
            id: copy[index].id,
            displayName: copy[index].displayName,
            subtitle: copy[index].subtitle,
            checked: checked
        }
        dialog.entries = copy
    }

    function setAllChecked(checked) {
        var copy = []
        for (var i = 0; i < dialog.entries.length; ++i)
            copy.push({
                id: dialog.entries[i].id,
                displayName: dialog.entries[i].displayName,
                subtitle: dialog.entries[i].subtitle,
                checked: checked
            })
        dialog.entries = copy
    }

    footer: DialogButtonBox {
        Button {
            text: qsTr("Cancel")
            flat: true
            DialogButtonBox.buttonRole: DialogButtonBox.RejectRole
            onClicked: dialog.close()
        }

        AccentButton {
            objectName: "exportConfirmButton"
            text: dialog.mode === "export" ? qsTr("Choose file…") : qsTr("Open file…")
            enabled: dialog.ready && !backend.bookmarkExport.busy
            DialogButtonBox.buttonRole: DialogButtonBox.AcceptRole
            onClicked: dialog.mode === "export" ? saveDialog.open() : openFileDialog.open()
        }
    }

    // The platform chooser, which under Omarchy is the desktop portal.
    FileDialog {
        id: saveDialog
        title: qsTr("Export bookmarks to")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "omaport"
        currentFile: "file://" + qsTr("omaport-bookmarks.omaport")
        nameFilters: [qsTr("Omaport exports (*.omaport)"), qsTr("All files (*)")]
        onAccepted: backend.bookmarkExport.exportBookmarks(
                        dialog.checkedIds, selectedFile.toString(), passwordField.text)
    }

    FileDialog {
        id: openFileDialog
        title: qsTr("Import bookmarks from")
        fileMode: FileDialog.OpenFile
        nameFilters: [qsTr("Omaport exports (*.omaport)"), qsTr("All files (*)")]
        onAccepted: backend.bookmarkExport.importFile(selectedFile.toString(),
                                                      passwordField.text)
    }

    Connections {
        target: backend.bookmarkExport

        // A finished export closes the dialog; a failed one stays open with the
        // reason showing, because the password is usually the thing to fix and
        // retyping the whole selection to do it would be rude.
        function onExportFinished(ok, message, count) {
            dialog.failed = !ok
            dialog.status = message
            if (ok)
                dialog.close()
        }

        function onImportFinished(ok, message, count) {
            dialog.failed = !ok
            dialog.status = message
            if (ok)
                dialog.close()
        }
    }
}
