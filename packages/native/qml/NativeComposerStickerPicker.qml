import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Workspace sticker catalog picker (#1116,
// docs/NATIVE_DESKTOP_STICKER_CATALOG_PICKER.md). Reference oracle:
// sticker-picker.ui.tsx - search header with a 250 ms debounce (200
// code-point cap), All/Favorites filters, a 4-column grid of 80 px cells
// with favorite badges, and the loading/error/empty/load-more lines of the
// catalog store. Issue #1167 (Update #1167 in the design doc): the upstream
// picker dropped the category Select and runs embedded in the shared 520x540
// composer media panel - this item carries no own frame and no category axis.
Item {
    id: panel
    required property var colors
    required property var stickerPickerCatalog
    // Issue #1117 (docs/NATIVE_DESKTOP_STICKER_SEND.md): the reference picker
    // hands the sticker's workspace uuid to the host and sends on its own
    // pipeline (sticker.model.ts picker cell -> message-composer
    // onStickerSelect). The controller seam validates the uuid and no-ops
    // during edit sessions or while a send is in flight.
    signal picked(string stickerUuid)
    signal closeRequested()
    // Issue #1180 (docs/NATIVE_DESKTOP_STICKER_ADMIN_HOST.md): the reference
    // renders the admin launcher trigger only for owners whose permissions
    // include workspace.sticker_catalog.manage (sticker-admin.ui.tsx
    // useStickerAdminScope); the row emits manageRequested and the Main.qml
    // host opens the admin dialog and owns focus restore.
    property bool canManageCatalog: false
    signal manageRequested()

    property bool favorite: false
    // #1315: the favorite flip and its mutation reply each re-bind the grid's
    // rows list, so the favourite badge re-incubates without focus mid-chain
    // and a second Enter landed on the sending tile. A keyboard-initiated star
    // records its uuid here and the recreated badge reclaims the focus.
    property string starRefocusUuid: ""
    readonly property Item adminLauncherRow: manageRow
    readonly property bool pendingLoad: stickerPickerCatalog
        ? (stickerPickerCatalog.loading || stickerPickerCatalog.loadingMore) : false

    function focusSearch() { search.forceActiveFocus(Qt.PopupFocusReason); }
    function reset() { search.clear(); }
    function applyFilters() {
        panel.starRefocusUuid = ""; // #1315: a fresh query must not resurrect a stale focus
        if (stickerPickerCatalog)
            stickerPickerCatalog.loadCatalog(favorite);
    }
    function submitSearch() {
        if (stickerPickerCatalog)
            stickerPickerCatalog.search(search.text);
    }

    // The reference mounts its picker per open: the filter restarts at All;
    // closing cancels whatever is in flight.
    onVisibleChanged: {
        if (visible) {
            favorite = false;
            search.text = "";
            applyFilters();
        } else {
            panel.starRefocusUuid = ""; // #1315: closing retires the pending refocus
            if (stickerPickerCatalog)
                stickerPickerCatalog.cancelLoad();
        }
    }

    Timer {
        id: searchDebounce
        // Reference debounce: 250 ms with a term, 0 ms when the field empties.
        interval: search.text.trim().length ? 250 : 0
        onTriggered: panel.submitSearch()
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Header row: px-3 py-2 gap-2 border-b (search + close).
        // NOTE: layout items have no *Padding properties in Qt 6 - padding is
        // carried as Layout margins on each child.
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            TextField {
                id: search
                objectName: "composerStickerSearch"
                Layout.fillWidth: true
                Layout.leftMargin: 12
                Layout.topMargin: 8
                Layout.bottomMargin: 8
                placeholderText: qsTr("Search stickers...")
                Accessible.name: qsTr("Search stickers")
                selectByMouse: true
                onTextChanged: searchDebounce.restart()
            }
            ToolButton {
                objectName: "composerStickerClose"
                text: "\u2715"
                font.pixelSize: 16
                Layout.rightMargin: 12
                Layout.topMargin: 8
                Layout.bottomMargin: 8
                Accessible.name: qsTr("Close")
                onClicked: panel.closeRequested()
            }
        }
        Rectangle {
            Layout.fillWidth: true
            Layout.leftMargin: 12; Layout.rightMargin: 12
            height: 1
            color: panel.colors["border-subtle"]
        }

        // Filter row: p-2 gap-2 text-xs with All/Favorites only - the
        // category combobox was removed upstream (#1167, one merged
        // sticker + GIF list; upstream e2e asserts combobox count 0).
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            ToolButton {
                objectName: "composerStickerAll"
                text: qsTr("All")
                font.pixelSize: 12
                Layout.leftMargin: 8
                Layout.topMargin: 4
                Layout.bottomMargin: 4
                checkable: true
                checked: !panel.favorite
                Accessible.name: text
                onClicked: { panel.favorite = false; panel.applyFilters(); }
            }
            ToolButton {
                objectName: "composerStickerFavorites"
                text: qsTr("Favorites")
                font.pixelSize: 12
                Layout.topMargin: 4
                Layout.bottomMargin: 4
                checkable: true
                checked: panel.favorite
                Accessible.name: text
                onClicked: { panel.favorite = true; panel.applyFilters(); }
            }
            Item { Layout.fillWidth: true }
        }

        // Search over the 200 code-point cap: alert line, no request made.
        Label {
            objectName: "composerStickerTooLong"
            Layout.fillWidth: true
            leftPadding: 12; rightPadding: 12
            visible: panel.stickerPickerCatalog ? panel.stickerPickerCatalog.queryTooLong : false
            color: panel.colors["danger"] || panel.colors["text-muted"]
            wrapMode: Text.Wrap
            font.pixelSize: 12
            text: qsTr("Search is limited to 200 characters.")
        }
        // Favorite mutation failure alert (role=alert in the reference).
        Label {
            objectName: "composerStickerFavoriteError"
            Layout.fillWidth: true
            leftPadding: 12; rightPadding: 12
            visible: panel.stickerPickerCatalog
                ? panel.stickerPickerCatalog.mutationError.length > 0 : false
            color: panel.colors["danger"] || panel.colors["text-muted"]
            wrapMode: Text.Wrap
            font.pixelSize: 12
            text: qsTr("Could not update favorites. Please try again.")
        }
        // Load failure alert with the reference retry button.
        RowLayout {
            objectName: "composerStickerErrorRow"
            Layout.fillWidth: true
            spacing: 8
            visible: panel.stickerPickerCatalog ? panel.stickerPickerCatalog.loadError : false
            Label {
                objectName: "composerStickerError"
                Layout.fillWidth: true
                Layout.leftMargin: 12
                color: panel.colors["danger"] || panel.colors["text-muted"]
                wrapMode: Text.Wrap
                font.pixelSize: 12
                text: qsTr("Could not load stickers")
            }
            Button {
                objectName: "composerStickerRetry"
                text: qsTr("Try again")
                font.pixelSize: 12
                Layout.rightMargin: 12
                onClicked: if (panel.stickerPickerCatalog) panel.stickerPickerCatalog.retryLoad()
            }
        }
        // First-load line while no page is on screen yet (role=status).
        Label {
            objectName: "composerStickerLoading"
            Layout.fillWidth: true
            visible: panel.pendingLoad
                && (!panel.stickerPickerCatalog || panel.stickerPickerCatalog.rows.length === 0)
                && !(panel.stickerPickerCatalog && panel.stickerPickerCatalog.loadError)
            horizontalAlignment: Text.AlignHCenter
            color: panel.colors["text-muted"]
            font.pixelSize: 12
            text: qsTr("Loading stickers...")
        }
        Label {
            objectName: "composerStickerEmpty"
            Layout.fillWidth: true
            visible: !panel.pendingLoad
                && panel.stickerPickerCatalog
                && panel.stickerPickerCatalog.rows.length === 0
                && !panel.stickerPickerCatalog.loadError
                && !panel.stickerPickerCatalog.queryTooLong
            horizontalAlignment: Text.AlignHCenter
            topPadding: 24
            color: panel.colors["text-muted"]
            font.pixelSize: 12
            text: qsTr("No stickers found")
        }

        GridView {
            id: grid
            objectName: "composerStickerGrid"
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            model: panel.stickerPickerCatalog ? panel.stickerPickerCatalog.rows : []
            cellWidth: Math.max(width / 4, 1)
            cellHeight: 80
            ScrollBar.vertical: ScrollBar {}
            delegate: Item {
                id: cell
                required property var modelData
                required property int index
                objectName: "composerSticker-" + String(modelData.uuid || "")
                width: grid.cellWidth
                height: grid.cellHeight
                readonly property string stickerUuid: String(modelData.uuid || "")
                readonly property bool starred: Boolean(modelData.favorite)
                readonly property bool starPending: panel.stickerPickerCatalog
                    && panel.stickerPickerCatalog.pendingFavorites.indexOf(stickerUuid) >= 0
                Accessible.name: String(modelData.alt || modelData.title || "")
                // #1160 review: delegates are tab stops inside the clipped
                // grid - when one takes the focus, reveal it so traversal
                // keeps the focused tile visible and rows below the
                // viewport become reachable as they instantiate.
                onActiveFocusChanged: if (cell.activeFocus)
                    grid.positionViewAtIndex(index, GridView.Contain)
                // #1160: keyboard parity for the rebuilt picker - the tile is
                // a focusable stop whose Enter/Space activates the same pick
                // as the pointer, mirroring the old ToolButton picker.
                activeFocusOnTab: true
                Keys.onReturnPressed: (event) => { event.accepted = true; panel.picked(cell.stickerUuid) }
                Keys.onEnterPressed: (event) => { event.accepted = true; panel.picked(cell.stickerUuid) }
                Keys.onSpacePressed: (event) => { event.accepted = true; panel.picked(cell.stickerUuid) }
                Accessible.role: Accessible.Button
                function requestPreview() {
                    if (visible && panel.stickerPickerCatalog && stickerUuid !== "")
                        panel.stickerPickerCatalog.requestPreview(stickerUuid);
                }
                Component.onCompleted: Qt.callLater(cell.requestPreview)
                onVisibleChanged: if (visible) Qt.callLater(cell.requestPreview)
                onStickerUuidChanged: Qt.callLater(cell.requestPreview)
                AnimatedImage {
                    id: preview
                    objectName: "composerStickerPreview-" + cell.stickerUuid
                    anchors.fill: parent
                    anchors.margins: 4
                    cache: false
                    paused: !cell.visible
                    fillMode: Image.PreserveAspectFit
                    source: panel.stickerPickerCatalog
                        ? panel.stickerPickerCatalog.previewSource(cell.stickerUuid,
                            panel.stickerPickerCatalog.previewRevision)
                        : ""
                }
                Label {
                    anchors.centerIn: parent
                    visible: preview.status !== Image.Ready
                    text: String((modelData.emoji && modelData.emoji.length)
                        ? modelData.emoji[0] : (modelData.alt || modelData.title || ""))
                    font.pixelSize: 28
                    color: panel.colors["text-primary"]
                }
                HoverHandler { id: cellHover }
                Rectangle {
                    anchors.fill: parent
                    anchors.margins: 2
                    radius: 8
                    visible: cellHover.hovered
                    color: panel.colors["card-bg-active"] || "#22ffffff"
                }
                // #1160: visible indicator for the keyboard focus stop.
                Rectangle {
                    objectName: "composerStickerFocusRing-" + cell.stickerUuid
                    anchors.fill: parent
                    anchors.margins: 2
                    radius: 8
                    visible: cell.activeFocus
                    color: "transparent"
                    border.color: panel.colors["accent"] || "#3b82f6"
                    border.width: 2
                }
                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: panel.picked(cell.stickerUuid)
                }
                // Favorite badge: absolute bottom-0 right-0; the star mutation
                // pending state (pendingFavorites) dims it and blocks POINTER
                // activation, but #1437: the badge is never DISABLED - a
                // disabled item silently loses active focus, and a keyboard
                // user mid-favourite would fall through to the sending tile.
                // The keyboard stop stays alive and activation is gated inside.
                Item {
                    id: starCell
                    objectName: "composerStickerStar-" + cell.stickerUuid
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    width: 22
                    height: 18
                    // #1160: keyboard stop for the favourite action, gated on
                    // the same pending flag the pointer path uses.
                    activeFocusOnTab: true
                    Accessible.role: Accessible.Button
                    // #1315: the optimistic flip and the mutation reply each
                    // re-bind the grid model, so this badge re-incubates during
                    // the chain. Mark the uuid before invoking and let the
                    // recreated badge reclaim the focus below, instead of
                    // letting the next Enter fall onto the sending tile.
                    function activateFromKeyboard() {
                        if (cell.starPending || !panel.stickerPickerCatalog)
                            return;
                        panel.starRefocusUuid = cell.stickerUuid;
                        panel.stickerPickerCatalog.toggleFavorite(cell.stickerUuid);
                    }
                    Component.onCompleted: {
                        if (panel.starRefocusUuid === cell.stickerUuid) {
                            panel.starRefocusUuid = "";
                            Qt.callLater(() => {
                                if (starCell)
                                    starCell.forceActiveFocus();
                            });
                        }
                    }
                    // Safety net (#1315): any other model reset (load more,
                    // refresh) that destroys a focused badge hands the focus
                    // back to the recreated one for the same sticker.
                    Component.onDestruction: {
                        if (starCell.activeFocus)
                            panel.starRefocusUuid = cell.stickerUuid;
                    }
                    Keys.onReturnPressed: (event) => { event.accepted = true; starCell.activateFromKeyboard() }
                    Keys.onEnterPressed: (event) => { event.accepted = true; starCell.activateFromKeyboard() }
                    Keys.onSpacePressed: (event) => { event.accepted = true; starCell.activateFromKeyboard() }
                    Rectangle {
                        anchors.fill: parent
                        radius: 4
                        color: panel.colors["bg-elevated"] || "#22000000"
                        opacity: cell.starPending ? 0.5 : 1
                    }
                    Label {
                        anchors.centerIn: parent
                        text: cell.starred ? "\u2605" : "\u2606"
                        font.pixelSize: 12
                        color: panel.colors["text-primary"]
                    }
                    // #1160 review: the badge is its own tab stop, so it needs
                    // its own indicator - the tile ring is bound to
                    // cell.activeFocus, which is false while this badge holds
                    // the focus.
                    Rectangle {
                        objectName: "composerStickerStarFocusRing-" + cell.stickerUuid
                        anchors.fill: parent
                        radius: 4
                        visible: starCell.activeFocus
                        color: "transparent"
                        border.color: panel.colors["accent"] || "#3b82f6"
                        border.width: 2
                    }
                    MouseArea {
                        anchors.fill: parent
                        enabled: !cell.starPending
                        onClicked: if (panel.stickerPickerCatalog)
                            panel.stickerPickerCatalog.toggleFavorite(cell.stickerUuid)
                    }
                }
            }
        }

        Button {
            objectName: "composerStickerLoadMore"
            Layout.fillWidth: true
            Layout.bottomMargin: 4
            visible: panel.stickerPickerCatalog ? panel.stickerPickerCatalog.hasNext : false
            enabled: panel.stickerPickerCatalog ? !panel.stickerPickerCatalog.loadingMore : false
            flat: true
            font.pixelSize: 12
            text: panel.stickerPickerCatalog && panel.stickerPickerCatalog.loadingMore
                ? qsTr("Loading stickers...") : qsTr("Load more")
            onClicked: if (panel.stickerPickerCatalog) panel.stickerPickerCatalog.loadMore()
        }

        // Admin launcher (#1180): reference trigger row is w-full border-t
        // border-border-subtle p-3 text-sm text-text-muted hover:bg-card-bg.
        Rectangle {
            objectName: "composerStickerManageRule"
            Layout.fillWidth: true
            Layout.preferredHeight: 1
            visible: panel.canManageCatalog
            color: panel.colors["border-subtle"]
        }
        Button {
            id: manageRow
            objectName: "composerStickerManageRow"
            Layout.fillWidth: true
            Layout.bottomMargin: 4
            visible: panel.canManageCatalog
            flat: true
            hoverEnabled: true
            implicitHeight: 44
            text: qsTr("Manage sticker catalog")
            Accessible.name: text
            contentItem: Text {
                text: manageRow.text
                textFormat: Text.PlainText
                color: panel.colors["text-muted"]
                font.pixelSize: 14
                verticalAlignment: Text.AlignVCenter
            }
            background: Rectangle {
                color: manageRow.hovered ? (panel.colors["card-bg"] || "#14ffffff")
                                         : "transparent"
            }
            onClicked: panel.manageRequested()
        }
    }
}
