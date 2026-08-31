import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// One transfer in the queue: which way it is going, how far it has got, and the
// one button that is useful right now — Cancel while it runs, Retry once it has
// not.
Rectangle {
    id: row

    property var theme
    // Deliberately not called `index`: a ListView delegate declares a required
    // `index` of its own, and two properties of that name on one object shadow
    // each other — which is how every row in the panel once ended up painting
    // row zero.
    property int rowIndex: 0
    // The row as TransferModel::get() returns it.
    property var transfer: ({})

    signal cancelRequested()
    signal retryRequested()

    // rclone's own error text, never rewritten, and only where there is room
    // for it.
    readonly property bool hasError: transfer.error !== undefined && transfer.error !== ""

    readonly property color stateColor: transfer.failed ? theme.red
                                      : transfer.complete ? theme.green
                                      : transfer.cancelled ? theme.muted
                                      : transfer.running ? theme.accent
                                      : theme.muted

    implicitHeight: hasError ? 62 : 46
    color: rowIndex % 2 ? theme.darkerBackground : "transparent"

    ColumnLayout {
        anchors.fill: parent
        anchors.leftMargin: 12
        anchors.rightMargin: 8
        anchors.topMargin: 6
        anchors.bottomMargin: 6
        spacing: Math.round(3 * row.theme.textScale)

        RowLayout {
            Layout.fillWidth: true
            spacing: Math.round(8 * row.theme.textScale)

            Glyph {
                name: row.transfer.isDownload ? "download" : "upload"
                color: row.stateColor
                width: Math.round(15 * row.theme.textScale)
                height: Math.round(15 * row.theme.textScale)
            }

            Label {
                Layout.fillWidth: true
                Layout.preferredWidth: 1
                text: row.transfer.name === undefined ? "" : row.transfer.name
                color: row.theme.foreground
                font.pixelSize: row.theme.fontSubtitle
                elide: Text.ElideMiddle
            }

            // Speed and ETA are empty rather than zero when there is nothing
            // honest to show — see transfers::humanSpeed.
            Label {
                text: row.transfer.speedText === undefined || row.transfer.speedText === ""
                      ? "" : row.transfer.speedText
                color: row.theme.muted
                font.pixelSize: row.theme.fontBodySmall
                visible: text !== ""
            }

            Label {
                text: row.transfer.etaText === undefined || row.transfer.etaText === ""
                      ? "" : qsTr("ETA %1").arg(row.transfer.etaText)
                color: row.theme.muted
                font.pixelSize: row.theme.fontBodySmall
                visible: text !== ""
            }

            Label {
                text: row.transfer.stateText === undefined ? "" : row.transfer.stateText
                color: row.stateColor
                font.pixelSize: row.theme.fontBodySmall
                visible: !row.transfer.running
            }

            ToolButton {
                implicitWidth: Math.round(26 * row.theme.textScale)
                implicitHeight: Math.round(26 * row.theme.textScale)
                visible: !row.transfer.finished
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Cancel")
                onClicked: row.cancelRequested()

                Glyph {
                    anchors.centerIn: parent
                    name: "close"
                    color: row.theme.muted
                    width: Math.round(13 * row.theme.textScale)
                    height: Math.round(13 * row.theme.textScale)
                }
            }

            ToolButton {
                implicitWidth: Math.round(26 * row.theme.textScale)
                implicitHeight: Math.round(26 * row.theme.textScale)
                // Cancelled counts too: stopping a transfer and changing your
                // mind is the commonest reason to want it back.
                visible: row.transfer.failed || row.transfer.cancelled
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Retry")
                onClicked: row.retryRequested()

                Glyph {
                    anchors.centerIn: parent
                    name: "refresh"
                    color: row.theme.muted
                    width: Math.round(13 * row.theme.textScale)
                    height: Math.round(13 * row.theme.textScale)
                }
            }
        }

        // The bar itself. A queued transfer has nothing to report yet, so it
        // draws an empty track rather than a bar pretending to be at zero.
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: Math.round(4 * row.theme.textScale)
            radius: 2
            color: row.theme.lighterBackground

            Rectangle {
                width: parent.width * (row.transfer.progress === undefined
                                       ? 0 : row.transfer.progress)
                height: parent.height
                radius: 2
                color: row.stateColor

                Behavior on width {
                    NumberAnimation { duration: 220; easing.type: Easing.OutQuad }
                }
            }
        }

        Label {
            Layout.fillWidth: true
            visible: row.hasError
            text: row.transfer.error === undefined ? "" : row.transfer.error
            color: row.theme.red
            font.pixelSize: row.theme.fontBodySmall
            elide: Text.ElideRight
        }
    }
}
