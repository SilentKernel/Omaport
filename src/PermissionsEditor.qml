import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// The POSIX mode, as the rwx grid everyone recognises and as the octal
// everyone actually types.
//
// Read-only, and not as a shortcut: rclone v1.75 exposes no chmod endpoint at
// all, and its sftp backend reports no mode to begin with. Rather than offer a
// control that would silently do nothing — or rewrite the whole object to move
// one bit — the grid shows what the backend reports and says, underneath, why
// it cannot be changed. Every control binds `enabled` to
// `info.permissionsWritable`, so the day rclone grows that endpoint this file
// does not have to.
ColumnLayout {
    id: editor

    property var theme: backend.theme
    property var info: backend.fileInfo

    readonly property bool hasMode: editor.info.permissions !== ""

    // "-rw-r--r--" -> one cell. `scope` is 0/1/2 for owner/group/others and
    // `kind` 0/1/2 for r/w/x. A backend that reported no mode leaves every box
    // unchecked rather than guessing at one.
    function bit(scope, kind) {
        const text = editor.info.permissions
        if (!text || text.length < 10)
            return false
        return text.charAt(1 + scope * 3 + kind) !== "-"
    }

    spacing: Math.round(4 * editor.theme.textScale)

    RowLayout {
        Layout.fillWidth: true
        spacing: Math.round(14 * editor.theme.textScale)
        visible: editor.hasMode

        Item { Layout.preferredWidth: 56 }
        Repeater {
            model: [qsTr("Read"), qsTr("Write"), qsTr("Execute")]
            delegate: Label {
                required property string modelData
                text: modelData
                color: editor.theme.muted
                font.pixelSize: editor.theme.fontBodySmall
                Layout.preferredWidth: Math.round(64 * editor.theme.textScale)
            }
        }
        Item { Layout.fillWidth: true }
    }

    Repeater {
        model: [qsTr("Owner"), qsTr("Group"), qsTr("Others")]

        delegate: RowLayout {
            id: scopeRow
            required property int index
            required property string modelData

            visible: editor.hasMode
            Layout.fillWidth: true
            spacing: Math.round(14 * editor.theme.textScale)

            Label {
                text: scopeRow.modelData
                color: editor.theme.foreground
                font.pixelSize: editor.theme.fontBody
                Layout.preferredWidth: Math.round(56 * editor.theme.textScale)
            }

            Repeater {
                model: 3
                delegate: CheckBox {
                    required property int index
                    objectName: "permissionBox"
                    checked: editor.bit(scopeRow.index, index)
                    // The one binding that would change if rclone ever grew a
                    // chmod endpoint. Until then it is honestly false.
                    enabled: editor.info.permissionsWritable
                    padding: 0
                    Layout.preferredWidth: Math.round(64 * editor.theme.textScale)
                }
            }

            Item { Layout.fillWidth: true }
        }
    }

    RowLayout {
        Layout.fillWidth: true
        Layout.topMargin: 4
        spacing: Math.round(8 * editor.theme.textScale)
        visible: editor.info.mode !== ""

        Label {
            text: qsTr("Octal")
            color: editor.theme.muted
            font.pixelSize: editor.theme.fontBody
            Layout.preferredWidth: Math.round(56 * editor.theme.textScale)
        }
        TextField {
            objectName: "modeField"
            text: editor.info.mode
            readOnly: !editor.info.permissionsWritable
            enabled: editor.info.permissionsWritable
            font.family: "monospace"
            font.pixelSize: editor.theme.fontBody
            implicitWidth: Math.round(84 * editor.theme.textScale)
        }
        Label {
            text: editor.info.permissions
            color: editor.theme.muted
            font.family: "monospace"
            font.pixelSize: editor.theme.fontBody
        }
        Item { Layout.fillWidth: true }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: Math.round(8 * editor.theme.textScale)
        visible: editor.info.owner !== "" || editor.info.group !== ""

        Label {
            text: qsTr("Owner")
            color: editor.theme.muted
            font.pixelSize: editor.theme.fontBody
            Layout.preferredWidth: Math.round(56 * editor.theme.textScale)
        }
        Label {
            // uid and gid: rclone reports the numbers, and inventing names for
            // them would mean resolving a remote machine's passwd file.
            text: editor.info.group === ""
                  ? editor.info.owner
                  : qsTr("%1 : %2").arg(editor.info.owner).arg(editor.info.group)
            color: editor.theme.foreground
            font.family: "monospace"
            font.pixelSize: editor.theme.fontBody
        }
        Item { Layout.fillWidth: true }
    }

    // Why the controls above are dead. A dead control with no explanation is
    // exactly what this panel exists to avoid.
    Label {
        objectName: "permissionsReason"
        text: editor.info.permissionsReason
        visible: text !== ""
        color: editor.theme.muted
        font.pixelSize: editor.theme.fontBodySmall
        wrapMode: Text.WordWrap
        Layout.fillWidth: true
        Layout.topMargin: 4
    }
}
