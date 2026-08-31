import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Where you are, and a way to type where you want to be.
//
// Breadcrumbs by default — every ancestor one click away — flipping to an
// editable field on Ctrl+G or a click on the empty space to the right, the way
// a location bar behaves everywhere else.
FocusScope {
    id: root

    property var theme: backend.theme
    property var navigator: backend.navigator
    property bool editing: false

    signal pathEntered(string path)

    implicitHeight: Math.round(32 * root.theme.textScale)

    function beginEditing() {
        field.text = root.navigator.path
        root.editing = true
        field.forceActiveFocus()
        field.selectAll()
    }

    function endEditing() {
        root.editing = false
    }

    Rectangle {
        anchors.fill: parent
        radius: 5
        color: root.theme.darkBackground
        border.width: 1
        border.color: root.editing ? root.theme.accent : root.theme.lighterBackground

        // Breadcrumbs.
        Flickable {
            anchors.fill: parent
            anchors.leftMargin: 8
            anchors.rightMargin: 8
            visible: !root.editing
            contentWidth: crumbs.width
            flickableDirection: Flickable.HorizontalFlick
            clip: true
            // Deep paths scroll to the end, because the directory you are in
            // matters more than the ones you passed through.
            contentX: Math.max(0, crumbs.width - width)

            Row {
                id: crumbs
                height: parent.height
                spacing: 0

                Repeater {
                    model: root.navigator.breadcrumbs

                    Row {
                        required property var modelData
                        required property int index
                        height: crumbs.height
                        spacing: 0

                        Glyph {
                            name: "chevron-right"
                            color: root.theme.muted
                            width: Math.round(13 * root.theme.textScale)
                            height: Math.round(13 * root.theme.textScale)
                            visible: index > 0
                            anchors.verticalCenter: parent.verticalCenter
                        }

                        Label {
                            anchors.verticalCenter: parent.verticalCenter
                            leftPadding: 4
                            rightPadding: 4
                            text: modelData.name
                            elide: Text.ElideMiddle
                            font.pixelSize: root.theme.fontSubtitle
                            font.bold: index === root.navigator.breadcrumbs.length - 1
                            color: crumbArea.containsMouse
                                   ? root.theme.accent
                                   : index === root.navigator.breadcrumbs.length - 1
                                     ? root.theme.brightForeground
                                     : root.theme.foreground

                            MouseArea {
                                id: crumbArea
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: root.navigator.goTo(modelData.path)
                            }
                        }
                    }
                }
            }
        }

        // Clicking the empty stretch is the same gesture as Ctrl+G.
        MouseArea {
            anchors.fill: parent
            visible: !root.editing
            acceptedButtons: Qt.LeftButton
            z: -1
            onClicked: root.beginEditing()
        }

        TextField {
            id: field
            anchors.fill: parent
            anchors.leftMargin: 4
            anchors.rightMargin: 4
            visible: root.editing
            font.pixelSize: root.theme.fontSubtitle
            font.family: "monospace"
            placeholderText: qsTr("Path within this connection")
            background: null

            onAccepted: {
                root.pathEntered(text)
                root.endEditing()
            }
            Keys.onEscapePressed: root.endEditing()
            onActiveFocusChanged: {
                if (!activeFocus)
                    root.endEditing()
            }
        }
    }
}
