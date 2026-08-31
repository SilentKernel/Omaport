import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// The transfer queue, docked under the file table.
//
// A panel rather than a separate window, because this is a tiling WM and a
// floating Transfers window would be one more thing to place. It takes no space
// at all until there is something in it, so a browsing session that never
// transfers anything looks exactly as it did before this phase.
Item {
    id: panel

    property var theme: backend.theme
    property var queue: backend.transfers

    // Collapsed to just the header strip. Aggregate progress stays visible
    // there, so collapsing never means losing sight of the transfer.
    property bool collapsed: false

    readonly property int headerHeight: 32
    readonly property int rowsHeight: Math.min(panel.queue.count * 52 + 4, 190)

    visible: panel.queue.count > 0
    implicitHeight: visible ? headerHeight + (collapsed ? 0 : rowsHeight) : 0

    Behavior on implicitHeight {
        NumberAnimation { duration: 140; easing.type: Easing.OutQuad }
    }

    // Asked once per batch, exactly as Cyberduck does it: the answer applies to
    // everything dropped or selected together.
    function askAbout(batch, name, waiting) {
        conflictDialog.batch = batch
        conflictDialog.itemName = name
        conflictDialog.waiting = waiting
        conflictDialog.open()
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        Rectangle {
            Layout.fillWidth: true
            implicitHeight: panel.headerHeight
            color: panel.theme.darkerBackground

            Rectangle {
                anchors.top: parent.top
                width: parent.width
                height: 1
                color: panel.theme.lighterBackground
            }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 10
                anchors.rightMargin: 6
                spacing: Math.round(8 * panel.theme.textScale)

                Glyph {
                    name: panel.collapsed ? "chevron-right" : "sort-down"
                    color: panel.theme.muted
                    width: Math.round(13 * panel.theme.textScale)
                    height: Math.round(13 * panel.theme.textScale)
                }

                Label {
                    text: qsTr("Transfers")
                    color: panel.theme.foreground
                    font.pixelSize: panel.theme.fontBody
                    font.bold: true
                }

                Label {
                    text: panel.queue.busy
                          ? qsTr("%1 of %2").arg(panel.queue.finishedCount + 1)
                                            .arg(panel.queue.count)
                          : panel.queue.failedCount > 0
                            ? qsTr("%1 failed").arg(panel.queue.failedCount)
                            : qsTr("all done")
                    color: panel.queue.failedCount > 0 ? panel.theme.red : panel.theme.muted
                    font.pixelSize: panel.theme.fontBodySmall
                }

                Label {
                    text: panel.queue.speedText
                    visible: text !== ""
                    color: panel.theme.accent
                    font.pixelSize: panel.theme.fontBodySmall
                }

                Item { Layout.fillWidth: true }

                ToolButton {
                    text: qsTr("Cancel all")
                    font.pixelSize: panel.theme.fontBodySmall
                    visible: panel.queue.busy
                    onClicked: panel.queue.cancelAll()
                }

                ToolButton {
                    text: qsTr("Clear finished")
                    font.pixelSize: panel.theme.fontBodySmall
                    enabled: panel.queue.finishedCount > 0
                    onClicked: panel.queue.clearFinished()
                }
            }

            // The whole strip toggles, not just the chevron — a 13-pixel target
            // is not a target.
            MouseArea {
                anchors.fill: parent
                anchors.rightMargin: 220
                cursorShape: Qt.PointingHandCursor
                onClicked: panel.collapsed = !panel.collapsed
            }
        }

        ListView {
            id: rows
            objectName: "transferRows"
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: !panel.collapsed
            clip: true
            model: panel.queue
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar {}

            // Every field comes off the model as a role rather than out of one
            // `queue.get(index)` call. A binding on a function call depends on
            // nothing: it is evaluated once, when the delegate is built, and
            // never again — so a progress bar would never move, and a row
            // created for a second batch would keep painting whatever the
            // first one said. Roles are what a view is told about when the
            // model changes.
            delegate: TransferRow {
                objectName: "transferRow"
                required property int index
                required property string name
                required property bool isDownload
                required property string stateText
                required property real progress
                required property string speedText
                required property string etaText
                required property string error
                required property bool running
                required property bool complete
                required property bool failed
                required property bool cancelled
                required property bool finished

                width: rows.width
                theme: panel.theme
                rowIndex: index
                transfer: ({
                    name: name,
                    isDownload: isDownload,
                    stateText: stateText,
                    progress: progress,
                    speedText: speedText,
                    etaText: etaText,
                    error: error,
                    running: running,
                    complete: complete,
                    failed: failed,
                    cancelled: cancelled,
                    finished: finished
                })
                onCancelRequested: panel.queue.cancel(index)
                onRetryRequested: panel.queue.retry(index)
            }
        }
    }

    Connections {
        target: panel.queue
        function onConflictDetected(batch, name, waiting) {
            panel.askAbout(batch, name, waiting)
        }
    }

    Dialog {
        id: conflictDialog
        parent: Overlay.overlay
        anchors.centerIn: parent
        modal: true
        width: Math.round(420 * panel.theme.textScale)
        title: qsTr("Already there")

        property string batch: ""
        property string itemName: ""
        property int waiting: 0

        // No standardButtons: the three answers are the three buttons, and none
        // of them is "OK".
        footer: DialogButtonBox {
            Button {
                text: qsTr("Skip")
                flat: true
                onClicked: {
                    panel.queue.resolveBatch(conflictDialog.batch, "skip")
                    conflictDialog.close()
                }
            }
            Button {
                text: qsTr("Rename")
                flat: true
                onClicked: {
                    panel.queue.resolveBatch(conflictDialog.batch, "rename")
                    conflictDialog.close()
                }
            }
            Button {
                text: qsTr("Overwrite")
                flat: true
                onClicked: {
                    panel.queue.resolveBatch(conflictDialog.batch, "overwrite")
                    conflictDialog.close()
                }
            }
        }

        // Closing it any other way — Escape, the window manager — cancels the
        // batch rather than silently guessing at an answer.
        onRejected: panel.queue.cancelAll()

        ColumnLayout {
            width: parent.width
            spacing: Math.round(8 * panel.theme.textScale)

            Label {
                Layout.fillWidth: true
                text: qsTr("\"%1\" already exists at the destination.")
                          .arg(conflictDialog.itemName)
                color: panel.theme.foreground
                wrapMode: Text.WordWrap
            }

            Label {
                Layout.fillWidth: true
                text: conflictDialog.waiting > 1
                      ? qsTr("Your choice applies to all %1 items in this transfer.")
                            .arg(conflictDialog.waiting)
                      : qsTr("Skip keeps what is there. Rename keeps both.")
                color: panel.theme.muted
                font.pixelSize: panel.theme.fontBody
                wrapMode: Text.WordWrap
            }
        }
    }
}
