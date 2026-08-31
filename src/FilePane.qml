import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import QtQml.Models

// One directory as a table, whichever side of the connection it is on.
//
// This is the whole of the browser except its chrome: the rows, the selection,
// the keyboard, the file operations and the two directions a drop can come
// from. Both panes are this component — the remote one pointed at
// `backend.listing`, the local one at `backend.localPane.listing` — because a
// selection rule that behaved differently on the left and on the right would
// be a bug waiting to be found by a user rather than by a test.
//
// What it deliberately does *not* own is anything only one side has: the
// toolbar, the Info drawer, the connection string, and the decision about
// which way bytes travel. Those are the host's, and reach this component as
// signals it emits rather than as calls it makes.
FocusScope {
    id: root

    property var theme: backend.theme
    // The two objects a pane is made of. The remote pane is handed
    // backend.navigator and backend.listing; the local pane is handed the
    // pair LocalPane owns.
    property var nav
    property var listing
    // Every objectName in here is built from this, so the two panes never
    // answer to the same name — a test asking for "listingTable" means the
    // remote one, and always will.
    property string namePrefix: "listing"
    // What the pane is looking at. Only ever consulted for the things that
    // genuinely differ: the empty states that belong to a connection, and the
    // menu items that belong to a remote.
    property bool isLocal: false

    // Internal drag and drop, as two keys: what this pane's own drags carry,
    // and what it will take from someone else. Empty accepts nothing.
    property string dragKey: ""
    property string acceptKey: ""
    // What the drop outline says. The host words it, because it is the host
    // that knows whether this is an upload or a download.
    property string dropLabel: ""
    // The verb for this pane's transfer action, in the context menu.
    property string transferLabel: qsTr("Download")
    property string transferLabelMany: qsTr("Download %1 items")

    // Rows the user asked to move to the other side: Enter, a double click,
    // or the menu. The host decides which way that is.
    signal transferRequested(var rows)
    signal infoRequested(int row)
    signal editRequested(int row)
    // The remote pane's "Upload…", which reaches for a file chooser rather
    // than for a pane.
    signal uploadRequested()
    // A drop landed here. Rows come from the other pane, urls from a file
    // manager.
    signal rowsDropped(var rows)
    signal urlsDropped(var urls)
    // The filter field lives in the host's toolbar, so "/" and Escape have to
    // ask for it rather than reach for it.
    signal filterFocused()
    signal filterCleared()
    // Tab, pressed on the table: the host is the only one that knows there is
    // another pane to move to.
    signal tabPressed()

    // Whether the table itself has the keyboard. The host reads it to know
    // which pane a file operation belongs to.
    readonly property bool tableFocused: table.activeFocus



    readonly property int currentRow: selection.currentIndex.valid
                                      ? selection.currentIndex.row : -1
    // Every lit row, in view order. Derived once here rather than in each of
    // the four cell delegates: Ctrl+A on a 50k-object bucket would otherwise
    // rebuild this list once per visible cell.
    readonly property var selectedRows: {
        const rows = []
        const indexes = selection.selectedIndexes
        for (let i = 0; i < indexes.length; ++i) {
            if (indexes[i].column === 0)
                rows.push(indexes[i].row)
        }
        rows.sort(function (a, b) { return a - b })
        return rows
    }
    // What an action acts on. The selection when there is one, the row under
    // the cursor otherwise, so no menu item has to know the difference.
    readonly property var actionRows: root.selectedRows.length > 0
                                      ? root.selectedRows
                                      : (root.currentRow >= 0 ? [root.currentRow] : [])
    // Where a Shift-extended range is measured from: the last row clicked or
    // arrowed to without Shift. -1 before anything has been picked.
    property int anchorRow: -1
    // Type-ahead state: letters typed in quick succession are one prefix.
    property string typeAhead: ""
    // The row the pointer is over, or -1. A row is four sibling cell
    // delegates, so no one of them can know the pointer is on the row rather
    // than on itself: they all report here, and all four read the answer.
    property int hoveredRow: -1

    // The selection is ours, not TableView's: its own pointer and key
    // navigation both *clear* the selection on the way to moving the current
    // index, which is why `pointerNavigationEnabled` and `keyNavigationEnabled`
    // are off below and why every one of these sets the current index itself.
    function selectRow(row) {
        if (row < 0 || row >= root.listing.count)
            return
        root.anchorRow = row
        selection.setCurrentIndex(root.listing.index(row, 0),
                                  ItemSelectionModel.ClearAndSelect | ItemSelectionModel.Rows)
        table.positionViewAtRow(row, TableView.Contain)
    }

    // Ctrl-click: add this row to the selection, or take it back out.
    function toggleRow(row) {
        if (row < 0 || row >= root.listing.count)
            return
        root.anchorRow = row
        selection.select(root.listing.index(row, 0),
                         ItemSelectionModel.Toggle | ItemSelectionModel.Rows)
        // NoUpdate: the cursor moves, the selection this just made stands.
        selection.setCurrentIndex(root.listing.index(row, 0), ItemSelectionModel.NoUpdate)
        table.positionViewAtRow(row, TableView.Contain)
    }

    // Shift-click, Shift+arrow: everything between the anchor and here. The
    // anchor deliberately does not move, so shrinking a range back down is the
    // same gesture as growing it.
    function extendTo(row) {
        if (row < 0 || row >= root.listing.count)
            return
        if (root.anchorRow < 0 || root.anchorRow >= root.listing.count) {
            selectRow(row)
            return
        }
        const lo = Math.min(root.anchorRow, row)
        const hi = Math.max(root.anchorRow, row)
        selection.clearSelection()
        for (let r = lo; r <= hi; ++r) {
            selection.select(root.listing.index(r, 0),
                             ItemSelectionModel.Select | ItemSelectionModel.Rows)
        }
        selection.setCurrentIndex(root.listing.index(row, 0), ItemSelectionModel.NoUpdate)
        table.positionViewAtRow(row, TableView.Contain)
    }

    function selectAllRows() {
        if (root.listing.count === 0)
            return
        for (let r = 0; r < root.listing.count; ++r) {
            selection.select(root.listing.index(r, 0),
                             ItemSelectionModel.Select | ItemSelectionModel.Rows)
        }
        if (root.currentRow < 0)
            selection.setCurrentIndex(root.listing.index(0, 0), ItemSelectionModel.NoUpdate)
    }

    // Where an arrow key lands, and whether it drags the selection with it.
    function moveTo(row, extend) {
        if (extend)
            root.extendTo(row)
        else
            root.selectRow(row)
    }

    // Enter, or a double click. A folder is opened; a file is handed to the
    // host, which is the only side that knows which way the bytes should go —
    // down from the remote pane, up from the local one.
    function activateRow(row) {
        if (row < 0 || row >= root.listing.count)
            return
        const entry = root.listing.get(row)
        if (entry.isDir)
            root.nav.descend(entry.name)
        else
            root.transferRequested([row])
    }

    function focusTable() {
        table.forceActiveFocus()
        if (root.currentRow < 0 && root.listing.count > 0)
            selectRow(0)
    }

    // ── Drop targets, as plain functions ──────────────────────────────────
    // Both of these are what a DropArea calls, and both are what a test
    // calls: a synthetic drag gesture cannot be delivered headlessly, but the
    // code it would run can be.
    function acceptRows(rows) {
        if (rows && rows.length > 0)
            root.rowsDropped(rows)
    }

    function acceptUrls(urls) {
        if (urls && urls.length > 0)
            root.urlsDropped(urls)
    }

    // ── The file operations, for the host's shortcuts and toolbar ─────────
    function newFolder() { newFolderDialog.open() }
    function renameCurrent() { renameDialog.begin(root.currentRow) }
    function duplicateSelection() { root.listing.duplicateMany(root.actionRows) }
    function deleteSelection() { deleteDialog.begin(root.actionRows) }

    // ── Dragging out of this pane ─────────────────────────────────────────
    // The dragged thing is one small proxy item rather than the row itself: a
    // TableView recycles its delegates, and an item that is reparented out
    // from under it mid-drag takes the row with it.
    function beginDrag(row, scenePoint) {
        const rows = root.selectedRows.indexOf(row) >= 0 ? root.selectedRows : [row]
        dragProxy.rows = rows
        root.moveDrag(scenePoint)
        dragProxy.Drag.active = true
    }

    function moveDrag(scenePoint) {
        const local = root.mapFromItem(null, scenePoint.x, scenePoint.y)
        dragProxy.x = local.x
        dragProxy.y = local.y
    }

    function endDrag() {
        if (!dragProxy.Drag.active)
            return
        dragProxy.Drag.drop()
        dragProxy.Drag.active = false
        dragProxy.rows = []
    }

    Item {
        id: dragProxy
        objectName: root.namePrefix + "DragProxy"
        width: 1
        height: 1
        // Read by the other pane's DropArea through `drop.source`.
        property var rows: []
        Drag.active: false
        Drag.keys: [root.dragKey]
        Drag.source: dragProxy
        Drag.hotSpot.x: 0
        Drag.hotSpot.y: 0
    }


    Timer {
        id: typeAheadReset
        interval: 900
        onTriggered: root.typeAhead = ""
    }

    ItemSelectionModel {
        id: selection
        model: root.listing
    }

    Connections {
        target: root.listing
        // A fresh directory starts at the top rather than wherever the last
        // one happened to leave the cursor.
        function onLoaded(path) {
            root.typeAhead = ""
            if (root.listing.count > 0)
                root.selectRow(0)
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        ErrorBar {
            objectName: root.namePrefix + "ErrorBar"
            Layout.fillWidth: true
            // rclone's words, except where Omaport has better ones — its
            // ssh-agent complaint names a variable and no remedy.
            message: backend.explainError(root.listing.error)
            onDismissed: root.listing.clearError()
            onRetried: root.listing.refresh()
        }

        // ── The table ─────────────────────────────────────────────────────
        Rectangle {
            id: tableArea
            Layout.fillWidth: true
            Layout.fillHeight: true
            color: root.theme.background

            readonly property int sizeWidth: 92
            readonly property int modifiedWidth: 138
            readonly property int permissionsWidth: root.listing.showPermissions ? 108 : 0

            ColumnLayout {
                anchors.fill: parent
                spacing: 0
                visible: root.nav.connected && root.listing.count > 0

                HorizontalHeaderView {
                    id: header
                    Layout.fillWidth: true
                    syncView: table
                    clip: true
                    implicitHeight: Math.round(30 * root.theme.textScale)

                    delegate: Rectangle {
                        required property int index
                        implicitHeight: Math.round(30 * root.theme.textScale)
                        color: root.theme.darkerBackground

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: index === 0 ? 34 : 10
                            anchors.rightMargin: 10
                            spacing: Math.round(4 * root.theme.textScale)

                            Label {
                                Layout.fillWidth: true
                                text: root.listing.headerData(index, Qt.Horizontal,
                                                              Qt.DisplayRole)
                                color: root.listing.sortColumn === index
                                       ? root.theme.accent : root.theme.foreground
                                font.pixelSize: root.theme.fontBody
                                font.bold: root.listing.sortColumn === index
                                elide: Text.ElideRight
                                horizontalAlignment: index === 1 ? Text.AlignRight
                                                                 : Text.AlignLeft
                            }

                            Glyph {
                                visible: root.listing.sortColumn === index
                                name: root.listing.sortAscending ? "sort-up" : "sort-down"
                                color: root.theme.accent
                                width: Math.round(13 * root.theme.textScale)
                                height: Math.round(13 * root.theme.textScale)
                            }
                        }

                        Rectangle {
                            anchors.bottom: parent.bottom
                            width: parent.width
                            height: 1
                            color: root.theme.lighterBackground
                        }

                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: root.listing.sortBy(index)
                        }
                    }
                }

                TableView {
                    id: table
                    objectName: root.namePrefix + "Table"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    focus: true
                    model: root.listing
                    // An ItemSelectionModel is what turns on TableView's own
                    // arrow-key navigation; everything else here builds on the
                    // current index it maintains.
                    selectionModel: selection
                    selectionBehavior: TableView.SelectRows
                    // Both of TableView's own navigations clear the selection
                    // on their way to moving the current index — a tap and an
                    // arrow key each leave the table with a cursor and nothing
                    // lit. The browser drives both itself instead: the
                    // delegate's TapHandler for the pointer, Keys.onPressed
                    // below for the keyboard.
                    keyNavigationEnabled: false
                    pointerNavigationEnabled: false
                    rowSpacing: 0
                    columnSpacing: 0
                    boundsBehavior: Flickable.StopAtBounds

                    ScrollBar.vertical: ScrollBar {}

                    // A cell clears the hovered row when the pointer leaves
                    // it, but not when the pointer leaves the table in one
                    // jump — a row would stay lit with nothing over it. This
                    // is the sweep behind that.
                    HoverHandler {
                        onHoveredChanged: if (!hovered) root.hoveredRow = -1
                    }

                    columnWidthProvider: function (column) {
                        switch (column) {
                        case 1: return tableArea.sizeWidth
                        case 2: return tableArea.modifiedWidth
                        // Zero-width rather than a separate model: the column
                        // exists, it is simply not shown.
                        case 3: return tableArea.permissionsWidth
                        default:
                            return Math.max(220, table.width - tableArea.sizeWidth
                                            - tableArea.modifiedWidth
                                            - tableArea.permissionsWidth)
                        }
                    }
                    rowHeightProvider: function (row) { return Math.round(28 * root.theme.textScale) }

                    onWidthChanged: Qt.callLater(forceLayout)

                    // The Permissions column appearing or vanishing changes
                    // every other column's width, so the layout is redone
                    // rather than left stale.
                    Connections {
                        target: root.listing
                        function onShowPermissionsChanged() { table.forceLayout() }
                    }

                    Keys.onPressed: function (event) {
                        // Moving through the listing, and dragging the
                        // selection along when Shift is down. Held here rather
                        // than in TableView because its own key navigation
                        // clears the selection on every keystroke.
                        const extend = (event.modifiers & Qt.ShiftModifier) !== 0
                        const last = root.listing.count - 1
                        const here = root.currentRow
                        // A full screen of rows, so PageDown moves by what is
                        // on screen rather than by a number picked out of a hat.
                        const page = Math.max(1, Math.floor(table.height / Math.round(
                                                  28 * root.theme.textScale)) - 1)

                        switch (event.key) {
                        case Qt.Key_Down:
                            root.moveTo(here < 0 ? 0 : Math.min(here + 1, last), extend)
                            event.accepted = true
                            return
                        case Qt.Key_Up:
                            root.moveTo(here < 0 ? 0 : Math.max(here - 1, 0), extend)
                            event.accepted = true
                            return
                        case Qt.Key_Home:
                            root.moveTo(0, extend)
                            event.accepted = true
                            return
                        case Qt.Key_End:
                            root.moveTo(last, extend)
                            event.accepted = true
                            return
                        case Qt.Key_PageDown:
                            root.moveTo(here < 0 ? 0 : Math.min(here + page, last), extend)
                            event.accepted = true
                            return
                        case Qt.Key_PageUp:
                            root.moveTo(here < 0 ? 0 : Math.max(here - page, 0), extend)
                            event.accepted = true
                            return
                        }

                        // Ctrl+A lives here rather than in a window-level
                        // Shortcut so it stays out of the way of the filter
                        // field and every other text input.
                        if (event.key === Qt.Key_A && (event.modifiers & Qt.ControlModifier)) {
                            root.selectAllRows()
                            event.accepted = true
                            return
                        }

                        // Tab moves to the other pane, the way it does in
                        // every two-panel file manager. Held here rather than
                        // in a window-level Shortcut so it only means this
                        // while the table has the keyboard — in the filter
                        // field and in every dialog, Tab is still Tab.
                        if (event.key === Qt.Key_Tab || event.key === Qt.Key_Backtab) {
                            root.tabPressed()
                            event.accepted = true
                            return
                        }

                        switch (event.key) {
                        case Qt.Key_Return:
                        case Qt.Key_Enter:
                            root.activateRow(root.currentRow)
                            event.accepted = true
                            return
                        case Qt.Key_Backspace:
                            root.nav.up()
                            event.accepted = true
                            return
                        case Qt.Key_Delete:
                            deleteDialog.begin(root.actionRows)
                            event.accepted = true
                            return
                        case Qt.Key_Escape:
                            root.filterCleared()
                            event.accepted = true
                            return
                        }

                        if (event.text === "/") {
                            root.filterFocused()
                            event.accepted = true
                            return
                        }

                        // Type-ahead: letters jump to the first matching row,
                        // and keep narrowing while you keep typing.
                        if (event.text.length === 1 && event.text >= " "
                                && !(event.modifiers & (Qt.ControlModifier | Qt.AltModifier))) {
                            root.typeAhead += event.text
                            typeAheadReset.restart()
                            const hit = root.listing.findByPrefix(root.typeAhead, 0)
                            if (hit >= 0)
                                root.selectRow(hit)
                            event.accepted = true
                        }
                    }

                    delegate: Rectangle {
                        id: cell
                        objectName: root.namePrefix + "Cell"
                        required property int row
                        required property int column
                        required property bool selected
                        required property string display
                        required property bool isDir
                        required property string iconName

                        // The row the pointer is on, which is not the same as
                        // "this cell is hovered": all four cells of a row light
                        // together or the highlight looks like a bug.
                        readonly property bool onHoveredRow: root.hoveredRow === cell.row
                        // A selection you can see from across the room, dimmed
                        // — not dropped — when the table is not what has focus,
                        // so it stops competing with the filter field you are
                        // typing in.
                        //
                        // Exposed rather than left inline on `color` because it
                        // is what the UI test asserts on, and because the icon
                        // and the label both have to know what they are sitting
                        // on before they can pick a colour.
                        readonly property color fillColor: {
                            const accent = Qt.color(root.theme.accent)
                            if (cell.selected)
                                return table.activeFocus
                                       ? accent
                                       : Qt.rgba(accent.r, accent.g, accent.b, 0.40)
                            if (cell.onHoveredRow)
                                return root.theme.lighterBackground
                            return cell.row % 2 ? root.theme.darkerBackground : "transparent"
                        }
                        // Filled with the accent, a row asks the theme what
                        // colour it can be read in — the rule AccentButton
                        // exists to enforce, applied to a table row. Anything
                        // less than a solid fill leaves the ordinary colours
                        // legible, so they stay.
                        readonly property bool onAccent: cell.selected && table.activeFocus
                        readonly property color labelColor: cell.onAccent
                            ? root.theme.accentForeground
                            : cell.column === 0
                              ? (cell.isDir ? root.theme.brightForeground
                                            : root.theme.foreground)
                              : root.theme.darkForeground
                        // The type icon matters most here: it is painted in the
                        // accent, so on an accent-filled row it would otherwise
                        // disappear into its own background.
                        readonly property color iconColor: cell.onAccent
                            ? root.theme.accentForeground
                            : cell.isDir ? root.theme.accent : root.theme.muted
                        // Inside a block of selected rows every row is the same
                        // colour, so the one the arrow keys will move from
                        // needs a mark of its own.
                        readonly property bool showsCursor: root.selectedRows.length > 1
                                                            && root.currentRow === cell.row

                        implicitHeight: Math.round(28 * root.theme.textScale)
                        // A Shape (the type icon) is not clipped by the
                        // TableView the way a Text is, so the last partly
                        // visible row would otherwise draw its icon over the
                        // status line. Clipping each cell settles it.
                        clip: true
                        color: cell.fillColor

                        HoverHandler {
                            onHoveredChanged: {
                                if (hovered)
                                    root.hoveredRow = cell.row
                                else if (root.hoveredRow === cell.row)
                                    root.hoveredRow = -1
                            }
                        }

                        // The keyboard cursor: a hairline top and bottom, drawn
                        // in the colour the row's own text is in so it reads on
                        // an accent fill and on a plain one alike. Hairlines do
                        // not scale with the text size, by the same rule the
                        // row separators follow.
                        Rectangle {
                            visible: cell.showsCursor
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            height: 1
                            color: cell.labelColor
                        }

                        Rectangle {
                            visible: cell.showsCursor
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            height: 1
                            color: cell.labelColor
                        }

                        Glyph {
                            visible: cell.column === 0
                            anchors.left: parent.left
                            anchors.leftMargin: 10
                            anchors.verticalCenter: parent.verticalCenter
                            name: cell.iconName
                            color: cell.iconColor
                            width: Math.round(16 * root.theme.textScale)
                            height: Math.round(16 * root.theme.textScale)
                        }

                        Label {
                            anchors.fill: parent
                            anchors.leftMargin: cell.column === 0 ? 34 : 10
                            anchors.rightMargin: 10
                            verticalAlignment: Text.AlignVCenter
                            horizontalAlignment: cell.column === 1 ? Text.AlignRight
                                                                   : Text.AlignLeft
                            text: cell.display
                            elide: Text.ElideMiddle
                            font.pixelSize: root.theme.fontSubtitle
                            font.family: cell.column === 3 ? "monospace" : Qt.application.font.family
                            color: cell.labelColor
                        }

                        TapHandler {
                            id: leftTap
                            acceptedButtons: Qt.LeftButton
                            onSingleTapped: {
                                if (leftTap.point.modifiers & Qt.ControlModifier)
                                    root.toggleRow(cell.row)
                                else if (leftTap.point.modifiers & Qt.ShiftModifier)
                                    root.extendTo(cell.row)
                                else
                                    root.selectRow(cell.row)
                                table.forceActiveFocus()
                            }
                            onDoubleTapped: root.activateRow(cell.row)
                        }

                        // Dragging a row to the other pane. The threshold is
                        // what keeps this out of the way of a click: below it
                        // the TapHandler above still gets its tap, and above
                        // it the press has plainly become a drag.
                        //
                        // `target: null` because nothing here moves — the
                        // proxy does, and it is the proxy the DropArea sees.
                        DragHandler {
                            id: rowDrag
                            objectName: root.namePrefix + "RowDrag"
                            target: null
                            dragThreshold: Math.round(10 * root.theme.textScale)
                            enabled: root.dragKey !== ""
                            onActiveChanged: {
                                if (rowDrag.active) {
                                    // A drag that starts outside the
                                    // selection is about the row under the
                                    // pointer, the same rule the right-click
                                    // menu follows.
                                    if (root.selectedRows.indexOf(cell.row) < 0)
                                        root.selectRow(cell.row)
                                    root.beginDrag(cell.row, rowDrag.centroid.scenePosition)
                                } else {
                                    root.endDrag()
                                }
                            }
                            onCentroidChanged: {
                                if (rowDrag.active)
                                    root.moveDrag(rowDrag.centroid.scenePosition)
                            }
                        }

                        TapHandler {
                            acceptedButtons: Qt.RightButton
                            onSingleTapped: {
                                // A right-click inside a selection is about
                                // that selection; only one landing outside it
                                // replaces it.
                                if (root.selectedRows.indexOf(cell.row) < 0)
                                    root.selectRow(cell.row)
                                table.forceActiveFocus()
                                contextMenu.popup()
                            }
                        }
                    }
                }
            }

            // Both directions, now that there are two panes.
            //
            // A drop from a file manager is a URI list, exactly as before. A
            // drop from the *other* pane is an internal drag carrying that
            // pane's key and the rows it started with — which is how a file
            // goes out of the browser at all: Wayland would otherwise hand a
            // remote row over as a URI for a file that has not been
            // downloaded yet.
            //
            // Neither handler does the work itself. Both call the same two
            // functions the host wires up, so the path a mouse takes is the
            // path a test can take.
            DropArea {
                id: uriDropTarget
                objectName: root.namePrefix + "UriDrop"
                anchors.fill: parent
                keys: ["text/uri-list"]
                enabled: root.nav.connected
                onDropped: function (drop) {
                    if (drop.hasUrls)
                        root.acceptUrls(drop.urls)
                }
            }

            DropArea {
                id: paneDropTarget
                objectName: root.namePrefix + "RowDrop"
                anchors.fill: parent
                keys: [root.acceptKey]
                enabled: root.nav.connected && root.acceptKey !== ""
                onDropped: function (drop) {
                    if (drop.source && drop.source.rows)
                        root.acceptRows(drop.source.rows)
                }
            }

            Rectangle {
                anchors.fill: parent
                anchors.margins: 3
                visible: uriDropTarget.containsDrag || paneDropTarget.containsDrag
                color: "transparent"
                border.width: 2
                border.color: root.theme.accent
                radius: 4

                Label {
                    anchors.centerIn: parent
                    text: root.dropLabel
                    color: root.theme.accent
                    font.pixelSize: root.theme.fontTitle
                }
            }

            // ── The states that are not a table ───────────────────────────
            // rclone is a runtime dependency we do not ship, and without it
            // nothing below this line can work. It outranks every other empty
            // state because it is the reason for all of them.
            EmptyState {
                anchors.centerIn: parent
                width: Math.min(parent.width - 60, 460)
                objectName: root.namePrefix + "RcloneMissingState"
                visible: !root.isLocal && !backend.rcloneAvailable
                glyph: "alert"
                title: qsTr("rclone is not installed")
                detail: qsTr("Omaport transfers files with rclone and cannot connect "
                             + "without it. Install it with:\n\nsudo pacman -S rclone\n\n"
                             + "Omaport picks it up the next time it starts.")
            }

            EmptyState {
                anchors.centerIn: parent
                width: Math.min(parent.width - 60, 420)
                objectName: root.namePrefix + "NotConnectedState"
                visible: !root.isLocal && backend.rcloneAvailable && !root.nav.connected
                glyph: "unplugged"
                title: qsTr("Not connected")
                detail: qsTr("Pick a bookmark on the left, or press Ctrl+N to make one.")
            }

            EmptyState {
                anchors.centerIn: parent
                width: Math.min(parent.width - 60, 420)
                // A permission error is not "nothing here" — it is a different
                // sentence, and pretending otherwise sends people hunting for
                // files that are right where they left them.
                visible: root.nav.connected && root.listing.count === 0
                         && root.listing.error !== ""
                         && (root.listing.error.toLowerCase().indexOf("permission") >= 0
                             || root.listing.error.toLowerCase().indexOf("denied") >= 0
                             || root.listing.error.indexOf("403") >= 0)
                glyph: "lock"
                title: qsTr("You do not have access to this folder")
                // The error bar directly above already carries rclone's
                // verbatim message; repeating it here would only be louder.
                detail: qsTr("Its contents are not readable with these credentials.")
            }

            EmptyState {
                anchors.centerIn: parent
                width: Math.min(parent.width - 60, 420)
                visible: root.nav.connected && root.listing.count === 0
                         && !root.listing.loading
                         && root.listing.error === ""
                glyph: root.listing.filter !== "" ? "search"
                     : root.listing.hiddenCount > 0 ? "lock" : "folder"
                title: root.listing.filter !== ""
                       ? qsTr("Nothing matches \"%1\"").arg(root.listing.filter)
                       : root.listing.hiddenCount > 0
                         ? qsTr("Everything here is hidden")
                         : qsTr("This folder is empty")
                // Three different sentences, because they ask for three
                // different next moves: clear the filter, show hidden files,
                // or make something.
                detail: root.listing.filter !== ""
                        ? qsTr("%1 items are hidden by the filter. Press Escape to clear it.")
                          .arg(root.listing.totalCount)
                        : root.listing.hiddenCount > 0
                          ? qsTr("%1 hidden files are here. Turn on “Show hidden files” in "
                                 + "Preferences (Ctrl+,) to see them.")
                            .arg(root.listing.hiddenCount)
                          : qsTr("Press Ctrl+Shift+N to make a folder here.")
            }

            BusyIndicator {
                anchors.centerIn: parent
                running: root.listing.loading
                visible: root.listing.loading && root.listing.count === 0
            }
        }

        // ── Status line ───────────────────────────────────────────────────
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: Math.round(26 * root.theme.textScale)
            color: root.theme.darkBackground
            visible: root.nav.connected

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 12
                anchors.rightMargin: 12
                spacing: Math.round(10 * root.theme.textScale)

                Label {
                    // Hiding is never silent: if the count on screen is short
                    // of what the directory holds, the line says by how much.
                    readonly property string hidden: root.listing.hiddenCount > 0
                        ? qsTr(" · %1 hidden").arg(root.listing.hiddenCount) : ""
                    // Only worth saying when it is not already obvious: one lit
                    // row is visibly one lit row.
                    readonly property string picked: root.selectedRows.length > 1
                        ? qsTr(" · %1 selected").arg(root.selectedRows.length) : ""
                    text: (root.listing.filter !== ""
                           ? qsTr("%1 of %2 items").arg(root.listing.count)
                                                   .arg(root.listing.totalCount)
                           : root.listing.count === 1
                             ? qsTr("1 item")
                             : qsTr("%1 items").arg(root.listing.count)) + hidden + picked
                    color: root.theme.muted
                    font.pixelSize: root.theme.fontBodySmall
                }

                Item { Layout.fillWidth: true }

                Label {
                    visible: root.listing.loading
                    text: qsTr("Listing…")
                    color: root.theme.muted
                    font.pixelSize: root.theme.fontBodySmall
                }

                Label {
                    visible: !root.isLocal
                    text: backend.currentRemote
                    color: root.theme.muted
                    font.pixelSize: root.theme.fontBodySmall
                    font.family: "monospace"
                    elide: Text.ElideMiddle
                    Layout.maximumWidth: Math.round(340 * root.theme.textScale)
                }
            }
        }
    }

    // ── Menus and dialogs ─────────────────────────────────────────────────
    Menu {
        id: contextMenu

        MenuItem {
            text: root.actionRows.length > 1
                  ? root.transferLabelMany.arg(root.actionRows.length)
                  : root.currentRow >= 0 && root.listing.get(root.currentRow).isDir
                    ? qsTr("Open folder") : root.transferLabel
            enabled: root.actionRows.length > 0
            onTriggered: {
                // One row can be a folder to open; several are always a
                // transfer, because there is only one browser to open into.
                if (root.actionRows.length > 1)
                    root.transferRequested(root.actionRows)
                else
                    root.activateRow(root.currentRow)
            }
        }
        MenuItem {
            text: qsTr("Download to…")
            visible: !root.isLocal
            height: visible ? implicitHeight : 0
            enabled: root.actionRows.length > 0
            onTriggered: backend.downloadRowsTo(root.actionRows)
        }
        MenuItem {
            text: qsTr("Upload…")
            visible: !root.isLocal
            height: visible ? implicitHeight : 0
            onTriggered: root.uploadRequested()
        }
        MenuItem {
            text: qsTr("Edit…")
            visible: !root.isLocal
            height: visible ? implicitHeight : 0
            // A folder has nothing to open in an editor.
            // One file at a time: $EDITOR opens one thing, and so does this.
            enabled: root.actionRows.length === 1 && root.currentRow >= 0
                     && !root.listing.get(root.currentRow).isDir
            onTriggered: root.editRequested(root.currentRow)
        }
        MenuItem {
            text: qsTr("Get Info")
            visible: !root.isLocal
            height: visible ? implicitHeight : 0
            enabled: root.currentRow >= 0
            onTriggered: root.infoRequested(root.currentRow)
        }
        MenuSeparator {}
        MenuItem {
            text: qsTr("New folder…")
            onTriggered: newFolderDialog.open()
        }
        MenuItem {
            text: qsTr("Rename…")
            // A rename is one old name and one new one.
            enabled: root.actionRows.length === 1 && root.currentRow >= 0
            onTriggered: renameDialog.begin(root.currentRow)
        }
        MenuItem {
            text: root.actionRows.length > 1
                  ? qsTr("Duplicate %1 items").arg(root.actionRows.length)
                  : qsTr("Duplicate")
            enabled: root.actionRows.length > 0
            onTriggered: root.listing.duplicateMany(root.actionRows)
        }
        MenuSeparator {}
        MenuItem {
            text: root.actionRows.length > 1
                  ? qsTr("Delete %1 items…").arg(root.actionRows.length)
                  : qsTr("Delete…")
            enabled: root.actionRows.length > 0
            onTriggered: deleteDialog.begin(root.actionRows)
        }
    }

    Dialog {
        id: newFolderDialog
        parent: Overlay.overlay
        anchors.centerIn: parent
        modal: true
        title: qsTr("New folder")
        standardButtons: Dialog.Ok | Dialog.Cancel
        width: Math.round(380 * root.theme.textScale)

        onOpened: {
            nameField.text = qsTr("untitled folder")
            nameField.forceActiveFocus()
            nameField.selectAll()
        }
        onAccepted: root.listing.makeDirectory(nameField.text)

        TextField {
            id: nameField
            width: parent.width
            onAccepted: newFolderDialog.accept()
        }
    }

    Dialog {
        id: renameDialog
        parent: Overlay.overlay
        anchors.centerIn: parent
        modal: true
        title: qsTr("Rename")
        standardButtons: Dialog.Ok | Dialog.Cancel
        width: Math.round(380 * root.theme.textScale)

        property int targetRow: -1

        function begin(row) {
            if (row < 0)
                return
            targetRow = row
            renameField.text = root.listing.get(row).name
            open()
        }

        onOpened: {
            renameField.forceActiveFocus()
            // Select the stem, not the extension: renaming almost never means
            // changing the file type.
            const dot = renameField.text.lastIndexOf(".")
            if (dot > 0)
                renameField.select(0, dot)
            else
                renameField.selectAll()
        }
        onAccepted: root.listing.rename(targetRow, renameField.text)

        TextField {
            id: renameField
            width: parent.width
            onAccepted: renameDialog.accept()
        }
    }

    Dialog {
        id: deleteDialog
        objectName: root.namePrefix + "DeleteDialog"
        parent: Overlay.overlay
        anchors.centerIn: parent
        modal: true
        title: qsTr("Delete")
        standardButtons: Dialog.Yes | Dialog.No
        width: Math.round(420 * root.theme.textScale)

        property var targetRows: []
        property string targetName: ""
        // How many of the rows are folders, because that — not which ones —
        // is what decides whether the recursive warning belongs on screen.
        property int targetFolders: 0

        function begin(rows) {
            if (!rows || rows.length === 0)
                return
            targetRows = rows
            targetFolders = 0
            for (let i = 0; i < rows.length; ++i) {
                if (root.listing.get(rows[i]).isDir)
                    ++targetFolders
            }
            targetName = root.listing.get(rows[0]).name
            // Turning the confirmation off is a decision someone made in
            // Preferences; honouring it here is the whole of that decision.
            if (!backend.settings.confirmOnDelete) {
                root.listing.removeMany(rows)
                return
            }
            open()
        }

        onAccepted: root.listing.removeMany(targetRows)

        ColumnLayout {
            width: parent.width
            spacing: Math.round(8 * root.theme.textScale)

            Label {
                objectName: root.namePrefix + "DeletePrompt"
                Layout.fillWidth: true
                // Named, always: a confirmation that does not say what it is
                // about is not a confirmation. Several at once cannot all be
                // named, so it says how many instead.
                text: deleteDialog.targetRows.length > 1
                      ? qsTr("Delete these %1 items?").arg(deleteDialog.targetRows.length)
                      : deleteDialog.targetFolders > 0
                        ? qsTr("Delete the folder \"%1\"?").arg(deleteDialog.targetName)
                        : qsTr("Delete \"%1\"?").arg(deleteDialog.targetName)
                color: root.theme.brightForeground
                wrapMode: Text.WordWrap
            }

            Label {
                objectName: root.namePrefix + "DeleteWarning"
                Layout.fillWidth: true
                visible: deleteDialog.targetFolders > 0
                // Said out loud, because rclone does not ask twice.
                text: deleteDialog.targetFolders > 1
                      ? qsTr("%1 of them are folders, and everything inside them is deleted "
                             + "too. This cannot be undone.").arg(deleteDialog.targetFolders)
                      : deleteDialog.targetRows.length > 1
                        ? qsTr("One of them is a folder, and everything inside it is deleted "
                               + "too. This cannot be undone.")
                        : qsTr("Everything inside it is deleted too, and this cannot be undone.")
                color: root.theme.red
                wrapMode: Text.WordWrap
                font.pixelSize: root.theme.fontBody
            }
        }
    }
}
