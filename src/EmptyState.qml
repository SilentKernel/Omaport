import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// A designed state for every case where the table has nothing to show.
//
// An empty directory, a folder you cannot read, and a window with no connection
// are three different situations, and a blank table says the same nothing about
// all three. Each gets an icon, a sentence naming what happened, and — where
// there is one — the thing to do next.
ColumnLayout {
    id: root

    property var theme: backend.theme
    property string glyph: "folder"
    property string title: ""
    property string detail: ""

    spacing: Math.round(10 * root.theme.textScale)

    Glyph {
        Layout.alignment: Qt.AlignHCenter
        name: root.glyph
        color: root.theme.muted
        width: Math.round(44 * root.theme.textScale)
        height: Math.round(44 * root.theme.textScale)
        thickness: 1.4
    }

    Label {
        Layout.fillWidth: true
        text: root.title
        color: root.theme.brightForeground
        font.pixelSize: Math.round(15 * root.theme.textScale)
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.WordWrap
    }

    Label {
        Layout.fillWidth: true
        visible: root.detail !== ""
        text: root.detail
        color: root.theme.muted
        font.pixelSize: root.theme.fontBody
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.WordWrap
    }
}
