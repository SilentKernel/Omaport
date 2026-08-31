import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// A failed listing or a refused file operation, inline and dismissible.
//
// Never a modal. A modal alert on a directory listing steals focus, throws away
// what you were doing, and has to be dismissed before you can even read the
// path that failed — so the message lands here instead, above the table it
// belongs to, in rclone's own words.
Rectangle {
    id: root

    property var theme: backend.theme
    property string message: ""

    signal dismissed()
    signal retried()

    visible: message !== ""
    implicitHeight: visible ? Math.max(38, layout.implicitHeight + 16) : 0
    Behavior on implicitHeight { NumberAnimation { duration: 90 } }

    color: Qt.rgba(Qt.color(root.theme.red).r, Qt.color(root.theme.red).g,
                   Qt.color(root.theme.red).b, 0.14)

    Rectangle {
        anchors.left: parent.left
        width: 3
        height: parent.height
        color: root.theme.red
    }

    RowLayout {
        id: layout
        anchors.fill: parent
        anchors.leftMargin: 14
        anchors.rightMargin: 6
        anchors.topMargin: 8
        anchors.bottomMargin: 8
        spacing: Math.round(10 * root.theme.textScale)

        Glyph {
            name: "alert"
            color: root.theme.red
            Layout.alignment: Qt.AlignTop
        }

        Label {
            Layout.fillWidth: true
            // rclone's message verbatim: it names the path and the reason, and
            // rewriting it would only lose detail.
            text: root.message
            color: root.theme.brightForeground
            wrapMode: Text.WordWrap
            font.pixelSize: root.theme.fontSubtitle
        }

        ToolButton {
            text: qsTr("Retry")
            font.pixelSize: root.theme.fontBody
            onClicked: root.retried()
        }

        ToolButton {
            implicitWidth: Math.round(30 * root.theme.textScale)
            implicitHeight: Math.round(30 * root.theme.textScale)
            onClicked: root.dismissed()
            ToolTip.visible: hovered
            ToolTip.text: qsTr("Dismiss")

            Glyph {
                anchors.centerIn: parent
                name: "close"
                color: root.theme.foreground
                width: Math.round(15 * root.theme.textScale)
                height: Math.round(15 * root.theme.textScale)
            }
        }
    }
}
