pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs as NativeDialogs

// Issue #1180 (docs/NATIVE_DESKTOP_STICKER_ADMIN_HOST.md): sticker catalog
// administration shell. Reference oracle workspace_ui 593a1206,
// packages/web/src/applications/messenger/features/manage-stickers/
// sticker-admin.ui.tsx: an AppDialog (max-w-2xl w-[calc(100%-2rem)],
// top-[4vh], scrollBody, showCloseButton={!busy}) carrying the import/edit
// task switch, the dirty-guard discard footer, the Escape stopPropagation and
// the focus restore to the launcher row. The import panel (#1181), metadata
// editor (#1182) and delete flow (#1183) fill the two placeholder bodies and
// drive busy/dirty through the shared properties below.
Popup {
    id: dialog
    required property var colors
    // The controller arrives through the engine context property (the same
    // seam every page uses); exposed here so the import panel has one handle.
    readonly property var controller: nativeController
    // Focus-restore target: the picker's launcher row (reference onRestoreFocus
    // from onCloseAutoFocus with preventDefault).
    property var returnFocusItem: null

    // Shared task state exactly as the reference dialog coordinates it.
    property int task: 0              // 0 = import, 1 = edit
    property bool busy: false
    property bool dirty: false
    property string editId: ""
    property string pendingEdit: ""
    property int editVersion: 0       // the editor remount key (#1182)
    property bool confirmClose: false
    // Test witness for the discard-with-pending-id contract.
    readonly property string stickerAdminEditId: editId

    // reference edit(id): setEditId + bump editVersion + task="edit".
    function edit(id) {
        editId = id
        editVersion += 1
        task = 1
    }
    // Body seam for an edit request while unsaved edits stand (reference
    // onEdit handler: pendingEdit + confirm footer instead of switching).
    function requestEdit(id) {
        if (dirty) {
            pendingEdit = id
            confirmClose = true
        } else {
            edit(id)
        }
    }
    // reference onOpenChange(false): busy ignores the close; dirty routes
    // through the discard footer, plain close disposes the dialog.
    function requestClose() {
        if (busy) return
        if (dirty) {
            pendingEdit = ""
            confirmClose = true
        } else {
            close()
        }
    }
    function show() {
        task = 0
        busy = false
        dirty = false
        editId = ""
        pendingEdit = ""
        editVersion = 0
        confirmClose = false
        // Reference dialog remount resets the import panel state with task="import".
        importBody.archive = ""
        importBody.fileName = ""
        importBody.sizeLabel = ""
        importBody.tooLarge = false
        importBody.result = null
        importBody.failedKind = ""
        open()
    }

    objectName: "stickerAdminDialog"
    modal: true
    focus: true
    // Escape never closes this dialog nor the sticker panel behind it
    // (reference stopPropagation); outside clicks have no pinned reference
    // contract, so closing runs exclusively through requestClose() and its
    // dirty guard.
    closePolicy: Popup.NoAutoClose
    onOpened: {
        // Focus lands on the task switch (Radix initialFocus on the first
        // focusable); the delegates incubate with the popup content.
        const cell = taskRepeater.itemAt(0)
        if (cell)
            cell.forceActiveFocus()
    }
    onClosed: {
        confirmClose = false
        pendingEdit = ""
        if (returnFocusItem)
            returnFocusItem.forceActiveFocus()
    }

    // AppDialog geometry: max-w-2xl w-[calc(100%-2rem)] positioned top-[4vh],
    // with a scrollable body capped to the remaining viewport height.
    width: Math.min(672, (parent ? parent.width : 672) - 32)
    x: parent ? Math.round((parent.width - width) / 2) : 0
    y: parent ? Math.round(0.04 * parent.height) : 0
    // The footers live outside the scroll body (reference AppDialog); the
    // popup sizes to the body PLUS every visible footer strip.
    readonly property real footerExtent:
        (footerEdit.visible ? footerEdit.implicitHeight : 0)
        + (footerConfirm.visible ? footerConfirm.implicitHeight : 0)
    height: Math.min(content.implicitHeight + footerExtent + padding * 2,
                     (parent ? parent.height : 720) - 2 * y)
    padding: 24
    Overlay.modal: Rectangle { color: "#80000000" }
    background: Rectangle {
        radius: 12
        color: dialog.colors["bg-elevated"]
        border.color: dialog.colors["border-subtle"]
    }

    contentItem: ColumnLayout {
        id: dialogRoot
        // Reference AppDialog: the body scrolls (min-h-0 flex-1
        // overflow-y-auto) while both footers sit OUTSIDE the scroll region
        // (footer prop / sticky bottom-0 strip), so they stay clickable when
        // the content overflows the capped popup.
        spacing: 0

        Flickable {
            id: body
            // Escape never closes this dialog nor the sticker panel behind it
            // (reference stopPropagation): the Popup root is not an Item, so
            // the swallow lives on the content Flickable, which every focused
            // child propagates through; the footer buttons swallow on
            // themselves.
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 120
            Keys.onEscapePressed: (event) => event.accepted = true
            contentWidth: width
            contentHeight: content.implicitHeight
            boundsBehavior: Flickable.StopAtBounds
            clip: true

            ColumnLayout {
                id: content
                width: body.width
                spacing: 16

                // Header: title + description with the close action, hidden
                // while busy (showCloseButton={!busy}).
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 12
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 4
                        Text {
                            objectName: "stickerAdminTitle"
                            Layout.fillWidth: true
                            text: qsTr("Manage sticker catalog")
                            textFormat: Text.PlainText
                            color: dialog.colors["text-primary"]
                            font.pixelSize: 18
                            font.weight: Font.DemiBold
                            wrapMode: Text.Wrap
                        }
                        Text {
                            objectName: "stickerAdminHelp"
                            Layout.fillWidth: true
                            text: qsTr("Shared sticker catalog. Choose a task: import an archive or edit/delete an existing sticker.")
                            textFormat: Text.PlainText
                            color: dialog.colors["text-muted"]
                            font.pixelSize: 13
                            wrapMode: Text.Wrap
                        }
                    }
                    ToolButton {
                        objectName: "stickerAdminClose"
                        visible: !dialog.busy
                        text: "\u2715"
                        font.pixelSize: 16
                        Accessible.name: qsTr("Close")
                        onClicked: dialog.requestClose()
                    }
                }

                // Task switch: grid-cols-2 gap-2 rounded-lg bg-card-bg p-1 with
                // the aria label sticker.manageTasks; both cells disabled while
                // busy. The cells switch freely - the dirty guard lives on the
                // close path and on body edit requests, exactly like the
                // reference (setTask is ungarded; only onEdit/onOpenChange guard).
                Item {
                    objectName: "stickerAdminTaskRow"
                    Layout.fillWidth: true
                    implicitHeight: taskSwitch.implicitHeight + 8
                    Accessible.name: qsTr("Catalog management tasks")
                    Accessible.role: Accessible.Grouping
                    Rectangle {
                        anchors.fill: parent
                        radius: 8
                        color: dialog.colors["card-bg"] || "#14ffffff"
                    }
                    RowLayout {
                        id: taskSwitch
                        anchors.fill: parent
                        anchors.margins: 4
                        spacing: 8
                        Repeater {
                            id: taskRepeater
                            model: [qsTr("Import ZIP"), qsTr("Edit stickers")]
                            delegate: Button {
                                id: taskCell
                                required property int index
                                required property string modelData
                                objectName: index === 0 ? "stickerAdminTaskImport"
                                                        : "stickerAdminTaskEdit"
                                Layout.fillWidth: true
                                text: modelData
                                flat: true
                                enabled: !dialog.busy
                                activeFocusOnTab: true
                                font.pixelSize: 14
                                font.weight: Font.Medium
                                // Swallow Escape so the key cannot reach the
                                // sticker panel behind while focus sits here.
                                Keys.onEscapePressed: (event) => event.accepted = true
                                onClicked: dialog.task = index
                                background: Rectangle {
                                    radius: 6
                                    color: dialog.task === taskCell.index
                                        ? (dialog.colors["bg-elevated"] || "#22ffffff")
                                        : "transparent"
                                }
                                contentItem: Text {
                                    text: taskCell.text
                                    textFormat: Text.PlainText
                                    color: dialog.task === taskCell.index
                                        ? dialog.colors["text-primary"]
                                        : dialog.colors["text-muted"]
                                    font: taskCell.font
                                    horizontalAlignment: Text.AlignHCenter
                                    verticalAlignment: Text.AlignVCenter
                                }
                            }
                        }
                    }
                }

                // #1181 import panel (docs/NATIVE_DESKTOP_STICKER_IMPORT.md):
                // reference sticker-import.ui.tsx - help paragraph, dashed drop
                // zone with the chosen-file row, 40 MiB alert, submit with busy
                // state, and the result block with per-item rows + Edit links.
                Item {
                    id: importBody
                    objectName: "stickerAdminImportBody"
                    Layout.fillWidth: true
                    implicitHeight: importColumn.implicitHeight
                    visible: dialog.task === 0

                    // Reference useState archive/result pair. result is the
                    // {created, duplicates, items:[...]} map from the controller.
                    property url archive: ""
                    property string fileName: ""
                    property string sizeLabel: ""
                    property bool tooLarge: false
                    property var result: null
                    property string failedKind: ""   // forbidden | error | tooLarge

                    function selectArchive(url) {
                        archive = url
                        // Reference setArchive + setResult(null): selecting a new
                        // file always clears the previous result.
                        result = null
                        failedKind = ""
                        const raw = url.toString()
                        const slash = raw.lastIndexOf('/')
                        fileName = decodeURIComponent(slash >= 0 ? raw.slice(slash + 1) : raw)
                        sizeLabel = dialog.controller.stickerArchiveSizeMiB(url).toFixed(1)
                            + " MiB"
                        tooLarge = dialog.controller.stickerArchiveOversized(url)
                    }

                    Connections {
                        target: dialog.controller
                        function onStickerImportFinished(result) {
                            dialog.busy = false
                            importBody.failedKind = ""
                            importBody.result = result
                        }
                        function onStickerImportFailed(kind) {
                            dialog.busy = false
                            importBody.failedKind = kind
                            // The authoritative size check runs at send time
                            // (file-client.cpp precedent): a file that grew after
                            // selection re-arms the alert here.
                            if (kind === "tooLarge")
                                importBody.tooLarge = true
                        }
                    }

                    ColumnLayout {
                        id: importColumn
                        anchors.left: parent.left
                        anchors.right: parent.right
                        spacing: 20 // reference space-y-5

                        Text {
                            objectName: "stickerAdminImportHelp"
                            Layout.fillWidth: true
                            text: qsTr("Choose a catalog ZIP archive with manifest.json and sticker files. Imported stickers appear in the catalog; matching files are reported as duplicates.")
                            textFormat: Text.PlainText
                            wrapMode: Text.WordWrap
                            color: dialog.colors["text-muted"]
                            font.pixelSize: 14
                        }

                        // Drop-zone label: rounded-xl border-dashed border-border-subtle
                        // bg-card-bg p-6; the native FileDialog replaces the file input.
                        Rectangle {
                            id: importDrop
                            objectName: "stickerAdminImportDrop"
                            Layout.fillWidth: true
                            implicitHeight: importDropColumn.implicitHeight + 48 // p-6
                            radius: 12
                            color: dialog.colors["card-bg"]
                            Canvas {
                                id: importDropDash
                                anchors.fill: parent
                                onPaint: {
                                    const c = getContext("2d")
                                    c.reset()
                                    c.strokeStyle = dialog.colors["border-subtle"]
                                    c.lineWidth = 1
                                    c.setLineDash([4, 3])
                                    // Qt's Canvas 2D subset has no roundRect: arcTo path.
                                    const w = parent.width - 1
                                    const h = parent.height - 1
                                    const r = 12
                                    c.beginPath()
                                    c.moveTo(0.5 + r, 0.5)
                                    c.lineTo(w - r + 0.5, 0.5)
                                    c.arcTo(w + 0.5, 0.5, w + 0.5, r + 0.5, r)
                                    c.lineTo(w + 0.5, h - r + 0.5)
                                    c.arcTo(w + 0.5, h + 0.5, w - r + 0.5, h + 0.5, r)
                                    c.lineTo(r + 0.5, h + 0.5)
                                    c.arcTo(0.5, h + 0.5, 0.5, h - r + 0.5, r)
                                    c.lineTo(0.5, r + 0.5)
                                    c.arcTo(0.5, 0.5, r + 0.5, 0.5, r)
                                    c.closePath()
                                    c.stroke()
                                }
                                onWidthChanged: requestPaint()
                                onHeightChanged: requestPaint()
                            }
                            ColumnLayout {
                                id: importDropColumn
                                anchors.fill: parent
                                anchors.margins: 24
                                spacing: 12 // reference space-y-3
                                Text {
                                    objectName: "stickerAdminArchiveLabel"
                                    Layout.fillWidth: true
                                    text: qsTr("ZIP archive (up to 40 MiB)")
                                    textFormat: Text.PlainText
                                    font.pixelSize: 14
                                    font.weight: Font.Medium
                                    color: dialog.colors["text-primary"]
                                }
                                // The chosen-file row (reference shows it only while
                                // a file is selected); the whole zone opens the picker.
                                Text {
                                    objectName: "stickerAdminImportFile"
                                    Layout.fillWidth: true
                                    visible: importBody.fileName.length > 0
                                    text: importBody.fileName + " · " + importBody.sizeLabel
                                    textFormat: Text.PlainText
                                    elide: Text.ElideMiddle
                                    color: dialog.colors["text-muted"]
                                    font.pixelSize: 14
                                }
                            }
                            MouseArea {
                                anchors.fill: parent
                                enabled: !dialog.busy
                                cursorShape: Qt.PointingHandCursor
                                onClicked: importPicker.open()
                            }
                        }

                        Text {
                            objectName: "stickerAdminImportTooLarge"
                            visible: importBody.tooLarge
                            Layout.fillWidth: true
                            text: qsTr("Archive exceeds 40 MiB.")
                            textFormat: Text.PlainText
                            wrapMode: Text.WordWrap
                            color: dialog.colors["text-primary"]
                            font.pixelSize: 14
                            Accessible.role: Accessible.AlertMessage
                        }
                        Text {
                            objectName: "stickerAdminImportError"
                            visible: importBody.failedKind === "forbidden"
                                || importBody.failedKind === "error"
                            Layout.fillWidth: true
                            text: importBody.failedKind === "forbidden"
                                ? qsTr("You do not have permission to manage stickers.")
                                : qsTr("Operation failed. Check the input and try again.")
                            textFormat: Text.PlainText
                            wrapMode: Text.WordWrap
                            color: dialog.colors["text-primary"]
                            font.pixelSize: 14
                            Accessible.role: Accessible.AlertMessage
                        }

                        RowLayout {
                            spacing: 12
                            Button {
                                id: importSubmit
                                objectName: "stickerAdminImportButton"
                                text: qsTr("Import archive")
                                enabled: !dialog.busy
                                    && importBody.archive.toString().length > 0
                                    && !importBody.tooLarge
                                onClicked: {
                                    dialog.busy = true
                                    importBody.failedKind = ""
                                    importBody.result = null // reference setResult(null)
                                    dialog.controller.importStickerArchive(importBody.archive)
                                }
                            }
                            BusyIndicator {
                                objectName: "stickerAdminImportBusy"
                                visible: dialog.busy
                                running: visible
                            }
                        }

                        Rectangle {
                            id: importResultBlock
                            objectName: "stickerAdminImportResult"
                            visible: importBody.result !== null
                            Layout.fillWidth: true
                            implicitHeight: importResultColumn.implicitHeight + 32 // p-4
                            radius: 12
                            color: "transparent"
                            border.color: dialog.colors["border-subtle"]
                            border.width: 1
                            ColumnLayout {
                                id: importResultColumn
                                anchors.fill: parent
                                anchors.margins: 16
                                spacing: 12 // reference space-y-3
                                Text {
                                    objectName: "stickerAdminImportSummary"
                                    Layout.fillWidth: true
                                    text: importBody.result
                                        ? qsTr("Created: %1, duplicates: %2")
                                            .arg(importBody.result.created)
                                            .arg(importBody.result.duplicates)
                                        : ""
                                    textFormat: Text.PlainText
                                    font.pixelSize: 14
                                    font.weight: Font.Medium
                                    color: dialog.colors["text-primary"]
                                    Accessible.role: Accessible.StaticText
                                }
                                Flickable {
                                    objectName: "stickerAdminImportRows"
                                    Layout.fillWidth: true
                                    Layout.maximumHeight: 240 // reference max-h-60
                                    // Flickable does not derive implicitHeight from
                                    // content: without this the layout collapses the
                                    // viewport to 0 px and clip drops the rows.
                                    implicitHeight: importRowsColumn.implicitHeight
                                    contentHeight: importRowsColumn.implicitHeight
                                    boundsBehavior: Flickable.StopAtBounds
                                    clip: true
                                    ColumnLayout {
                                        id: importRowsColumn
                                        width: parent.width
                                        spacing: 0
                                        Repeater {
                                            model: importBody.result ? importBody.result.items : []
                                            // Thumbnails are a recorded deviation (no
                                            // QML image seam for downloads yet); the
                                            // row keeps file + status + edit link.
                                            // #1448 unified divider scheme (docs/NATIVE_PANEL_MENU_DIVIDERS.md):
                                            // reference PanelMenuList inset="none" - a 1 px
                                            // border-subtle line at the top edge of every row
                                            // but the first. The CSS hover/focus selectors are
                                            // trigger/child-button scoped (panel-menu-list.css),
                                            // so this row's nested Edit link suppresses NOTHING
                                            // in the reference - mirrored by the absence of any
                                            // suppression here. The divider is a child of the
                                            // row box (zero layout height), mirroring ::before.
                                            Item {
                                                id: resultRow
                                                required property var modelData
                                                required property int index
                                                objectName: "stickerAdminImportRow-" + index
                                                Layout.fillWidth: true
                                                Layout.topMargin: index > 0 ? 12 : 0
                                                Layout.bottomMargin: 12 // reference py-3
                                                implicitHeight: rowContent.implicitHeight
                                                NativeListDivider {
                                                    objectName: "stickerAdminRowDivider-" + resultRow.index
                                                    visible: resultRow.index > 0
                                                    colors: dialog.colors
                                                    inset: 0
                                                }
                                                RowLayout {
                                                    id: rowContent
                                                    anchors.left: parent.left
                                                    anchors.right: parent.right
                                                    anchors.verticalCenter: parent.verticalCenter
                                                    spacing: 12
                                                    ColumnLayout {
                                                    Layout.fillWidth: true
                                                    spacing: 2
                                                    Text {
                                                        Layout.fillWidth: true
                                                        text: resultRow.modelData.file
                                                        textFormat: Text.PlainText
                                                        wrapMode: Text.WordWrap // break-words
                                                        color: dialog.colors["text-primary"]
                                                        font.pixelSize: 14
                                                    }
                                                    Text {
                                                        objectName: "stickerAdminImportRowStatus-" + resultRow.index
                                                        text: resultRow.modelData.status === "created"
                                                            ? qsTr("Created") : qsTr("Duplicate")
                                                        textFormat: Text.PlainText
                                                        color: dialog.colors["text-muted"]
                                                        font.pixelSize: 14
                                                    }
                                                }
                                                // Reference text-accent button -> requestEdit.
                                                Item {
                                                    id: rowEdit
                                                    objectName: "stickerAdminImportEdit-" + resultRow.index
                                                    Layout.alignment: Qt.AlignVCenter
                                                    Layout.preferredWidth: rowEditText.implicitWidth
                                                    implicitHeight: rowEditText.implicitHeight
                                                    Accessible.role: Accessible.Button
                                                    Accessible.name: rowEditText.text
                                                    activeFocusOnTab: true
                                                    Accessible.onPressAction: dialog.requestEdit(resultRow.modelData.stickerUuid)
                                                    Keys.onReturnPressed: (event) => { event.accepted = true; dialog.requestEdit(resultRow.modelData.stickerUuid) }
                                                    Keys.onEnterPressed: (event) => { event.accepted = true; dialog.requestEdit(resultRow.modelData.stickerUuid) }
                                                    Text {
                                                        id: rowEditText
                                                        anchors.centerIn: parent
                                                        text: qsTr("Edit")
                                                        textFormat: Text.PlainText
                                                        color: dialog.colors["accent"]
                                                        font.pixelSize: 14
                                                    }
                                                    MouseArea {
                                                        anchors.fill: parent
                                                        cursorShape: Qt.PointingHandCursor
                                                        onClicked: dialog.requestEdit(resultRow.modelData.stickerUuid)
                                                    }
                                                }
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }

                    NativeDialogs.FileDialog {
                        id: importPicker
                        objectName: "stickerAdminImportPicker"
                        title: qsTr("ZIP archive (up to 40 MiB)")
                        nameFilters: ["ZIP archives (*.zip)"]
                        onAccepted: importBody.selectArchive(selectedFile)
                    }
                }
                Item {
                    id: editBody
                    objectName: "stickerAdminEditBody"
                    Layout.fillWidth: true
                    implicitHeight: editColumn.implicitHeight
                    visible: dialog.task === 1

                    // #1182 (docs/NATIVE_DESKTOP_STICKER_EDITOR.md): reference
                    // sticker-editor.ui.tsx. The find view mirrors StickerEditor
                    // (the browse grid is a recorded deviation - see the design
                    // doc); the form mirrors StickerEditForm. Every edit(id)
                    // remounts this body through the host editVersion key
                    // (reference key={selected.id}).
                    property var card: null
                    property string failedKind: ""     // forbidden | error | ""
                    property string requestKind: ""    // card | save | delete | ""
                    property bool saved: false
                    property bool backConfirm: false
                    property bool confirmDelete: false // #1183 deleteAction stage
                    property bool metaOpen: false
                    property bool applying: false
                    property bool titleEdited: false
                    property bool altEdited: false
                    property bool categoryEdited: false
                    property bool tagsEdited: false
                    property bool emojiEdited: false

                    readonly property bool formVisible: card !== null
                    readonly property bool canSave: card !== null && anyEdited && gatesValid
                    property bool gatesValid: false
                    property bool showInvalid: false

                    function isUuidText(value) {
                        return /^[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$/
                            .test(value.trim())
                    }
                    function anyEdited() {
                        return editBody.titleEdited || editBody.altEdited
                            || editBody.categoryEdited || editBody.tagsEdited || editBody.emojiEdited
                    }
                    function buildPatch() {
                        var patch = {}
                        if (editBody.titleEdited)
                            patch["title"] = titleInput.text
                        if (editBody.altEdited)
                            patch["alt_text"] = altInput.text
                        if (editBody.categoryEdited)
                            patch["category"] = categoryCombo.currentIndex === 0
                                ? "gif" : "sticker"
                        if (editBody.tagsEdited)
                            patch["tags"] = tagsInput.text.split("\n")
                        if (editBody.emojiEdited)
                            patch["emoji"] = emojiInput.text.split("\n")
                        return patch
                    }
                    // The reference gates are `dirty && !valid` for the alert and
                    // `!isValidStickerUpdate(patch)` for Save; QML bindings do
                    // not track reads inside buildPatch, so every input seam
                    // recomputes them through this helper instead.
                    function refreshGates() {
                        var edited = editBody.anyEdited()
                        if (!editBody.card || !edited) {
                            editBody.gatesValid = false
                            editBody.showInvalid = false
                            return
                        }
                        var valid = dialog.controller.stickerMetadataValid(editBody.buildPatch())
                        editBody.gatesValid = valid
                        editBody.showInvalid = !valid
                    }
                    function markTouched() {
                        if (editBody.applying)
                            return
                        dialog.dirty = true
                        editBody.saved = false
                    }
                    function clearTouched() {
                        editBody.titleEdited = false
                        editBody.altEdited = false
                        editBody.categoryEdited = false
                        editBody.tagsEdited = false
                        editBody.emojiEdited = false
                        dialog.dirty = false
                    }
                    function applyCard(cardValue) {
                        editBody.card = cardValue
                        editBody.applying = true
                        editBody.titleEdited = false
                        editBody.altEdited = false
                        editBody.categoryEdited = false
                        editBody.tagsEdited = false
                        editBody.emojiEdited = false
                        titleInput.text = cardValue.title
                        altInput.text = cardValue.altText
                        categoryCombo.currentIndex = cardValue.category === "gif" ? 0 : 1
                        tagsInput.text = cardValue.tags.join("\n")
                        emojiInput.text = cardValue.emoji.join("\n")
                        editBody.applying = false
                        dialog.dirty = false
                        editBody.refreshGates()
                    }
                    function showFind() {
                        editBody.card = null
                        editBody.saved = false
                        editBody.failedKind = ""
                        editBody.backConfirm = false
                        editBody.confirmDelete = false
                        editBody.metaOpen = false
                        editBody.clearTouched()
                        editBody.refreshGates()
                    }
                    function resetFor(id) {
                        editBody.showFind()
                        findInput.text = editBody.isUuidText(id) ? id.trim() : ""
                        if (editBody.isUuidText(id))
                            editBody.loadCard(id)
                    }
                    function loadCard(id) {
                        editBody.failedKind = ""
                        editBody.requestKind = "card"
                        dialog.busy = true
                        dialog.controller.loadStickerCard(id)
                    }
                    function save() {
                        editBody.failedKind = ""
                        editBody.requestKind = "save"
                        dialog.busy = true
                        dialog.controller.saveStickerMetadata(editBody.card.id,
                            editBody.buildPatch())
                    }
                    // #1183 reference remove(): busy through the shell, DELETE
                    // via the controller seam; the success handler routes
                    // through showFind() (reference onBack after the delete).
                    function remove() {
                        editBody.failedKind = ""
                        editBody.requestKind = "delete"
                        dialog.busy = true
                        dialog.controller.deleteStickerCard(editBody.card.id)
                    }

                    Connections {
                        target: dialog
                        function onEditVersionChanged() { editBody.resetFor(dialog.editId) }
                        function onVisibleChanged() {
                            if (!dialog.visible)
                                editBody.resetFor("")
                        }
                    }
                    Connections {
                        target: dialog.controller
                        function onStickerCardLoaded(card) {
                            if (editBody.requestKind !== "card")
                                return
                            editBody.requestKind = ""
                            dialog.busy = false
                            editBody.saved = false
                            editBody.applyCard(card)
                        }
                        function onStickerCardFailed(kind) {
                            if (editBody.requestKind !== "card")
                                return
                            editBody.requestKind = ""
                            dialog.busy = false
                            editBody.failedKind = kind
                        }
                        function onStickerUpdateFinished(card) {
                            if (editBody.requestKind !== "save")
                                return
                            editBody.requestKind = ""
                            dialog.busy = false
                            editBody.applyCard(card)
                            editBody.saved = true
                        }
                        function onStickerUpdateFailed(kind) {
                            if (editBody.requestKind !== "save")
                                return
                            editBody.requestKind = ""
                            dialog.busy = false
                            editBody.failedKind = kind
                        }
                        function onStickerDeleteFinished() {
                            if (editBody.requestKind !== "delete")
                                return
                            editBody.requestKind = ""
                            dialog.busy = false
                            // Reference remove(): dirty clears and onBack()
                            // returns the editor to the find view.
                            editBody.showFind()
                        }
                        function onStickerDeleteFailed(kind) {
                            if (editBody.requestKind !== "delete")
                                return
                            editBody.requestKind = ""
                            dialog.busy = false
                            // The reference keeps the card and the confirm
                            // panel visible so the user can retry or cancel.
                            editBody.failedKind = kind
                        }
                    }

                    ColumnLayout {
                        id: editColumn
                        anchors.left: parent.left
                        anchors.right: parent.right
                        spacing: 20

                        // ---- find view (reference StickerEditor body) ----
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 12
                            visible: !editBody.formVisible

                            Text {
                                Layout.fillWidth: true
                                objectName: "stickerAdminEditHelp"
                                text: qsTr("Enter a sticker UUID and change only the fields to update. Tags and emoji: one per line.")
                                textFormat: Text.PlainText
                                color: dialog.colors["text-muted"]
                                font.pixelSize: 14
                                wrapMode: Text.Wrap
                            }
                            Text {
                                objectName: "stickerAdminFindHeading"
                                text: qsTr("Find by UUID")
                                textFormat: Text.PlainText
                                color: dialog.colors["text-primary"]
                                font.pixelSize: 14
                                font.weight: Font.Medium
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 8
                                TextField {
                                    id: findInput
                                    objectName: "stickerAdminFindInput"
                                    Layout.fillWidth: true
                                    enabled: !dialog.busy
                                    placeholderText: qsTr("Sticker UUID")
                                    Accessible.name: qsTr("Sticker UUID")
                                    font.pixelSize: 14
                                }
                                Button {
                                    objectName: "stickerAdminFindLoad"
                                    text: qsTr("Load sticker")
                                    enabled: !dialog.busy
                                        && editBody.isUuidText(findInput.text)
                                    font.pixelSize: 14
                                    onClicked: editBody.loadCard(findInput.text.trim())
                                }
                            }
                            Text {
                                Layout.fillWidth: true
                                objectName: "stickerAdminFindHint"
                                text: qsTr("Use a UUID from an import result.")
                                textFormat: Text.PlainText
                                color: dialog.colors["text-muted"]
                                font.pixelSize: 12
                                wrapMode: Text.Wrap
                            }
                        }

                        // ---- form view (reference StickerEditForm) ----
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 20
                            visible: editBody.formVisible

                            Button {
                                id: backLinkButton
                                objectName: "stickerAdminBackLink"
                                text: qsTr("\u2190 Choose another sticker")
                                flat: true
                                enabled: !dialog.busy
                                font.pixelSize: 13
                                contentItem: Text {
                                    text: backLinkButton.text
                                    textFormat: Text.PlainText
                                    color: dialog.colors["accent"]
                                    font.pixelSize: 13
                                }
                                onClicked: {
                                    if (editBody.anyEdited())
                                        editBody.backConfirm = true
                                    else
                                        editBody.showFind()
                                }
                            }
                            // Reference confirmBack inline alert (role=alert).
                            ColumnLayout {
                                objectName: "stickerAdminBackConfirm"
                                Layout.fillWidth: true
                                spacing: 8
                                visible: editBody.backConfirm
                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.minimumHeight: backConfirmColumn.implicitHeight + 24
                                    radius: 8
                                    color: "transparent"
                                    border.width: 1
                                    border.color: dialog.colors["border-subtle"] || "#2affffff"
                                    ColumnLayout {
                                        id: backConfirmColumn
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        anchors.verticalCenter: parent.verticalCenter
                                        anchors.margins: 12
                                        spacing: 8
                                        Text {
                                            objectName: "stickerAdminBackConfirmHelp"
                                            Layout.fillWidth: true
                                            text: qsTr("You have unsaved changes. Discard them?")
                                            textFormat: Text.PlainText
                                            color: dialog.colors["text-primary"]
                                            font.pixelSize: 13
                                            wrapMode: Text.Wrap
                                            Accessible.role: Accessible.AlertMessage
                                        }
                                        RowLayout {
                                            spacing: 16
                                            Button {
                                                id: backDiscardButton
                                                objectName: "stickerAdminBackDiscard"
                                                text: qsTr("Discard changes")
                                                enabled: !dialog.busy
                                                font.pixelSize: 13
                                                contentItem: Text {
                                                    text: backDiscardButton.text
                                                    textFormat: Text.PlainText
                                                    color: dialog.colors["accent"]
                                                    font.pixelSize: 13
                                                }
                                                onClicked: editBody.showFind()
                                            }
                                            Button {
                                                objectName: "stickerAdminBackKeep"
                                                text: qsTr("Keep editing")
                                                font.pixelSize: 13
                                                onClicked: editBody.backConfirm = false
                                            }
                                        }
                                    }
                                }
                            }

                            // Header card: 96x96 preview + title + uuid
                            // (reference StickerMedia block). Deviation: the
                            // thumbnail stays the placeholder glyph - the catalog
                            // media store owns authenticated downloads (#1180).
                            Rectangle {
                                Layout.fillWidth: true
                                Layout.minimumHeight: 104
                                radius: 12
                                color: dialog.colors["card-bg"] || "#14ffffff"
                                RowLayout {
                                    anchors.fill: parent
                                    anchors.margins: 16
                                    spacing: 16
                                    Rectangle {
                                        Layout.preferredWidth: 96
                                        Layout.preferredHeight: 96
                                        Layout.alignment: Qt.AlignVCenter
                                        radius: 8
                                        color: dialog.colors["bg-elevated"] || "#1cffffff"
                                        Text {
                                            anchors.centerIn: parent
                                            text: "\uD83C\uDFF7"
                                            font.pixelSize: 36
                                        }
                                    }
                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 4
                                        Layout.alignment: Qt.AlignVCenter
                                        Text {
                                            objectName: "stickerAdminEditorTitle"
                                            Layout.fillWidth: true
                                            text: editBody.titleEdited ? titleInput.text
                                                : (editBody.card ? editBody.card.title : "")
                                            textFormat: Text.PlainText
                                            color: dialog.colors["text-primary"]
                                            font.pixelSize: 14
                                            font.weight: Font.Medium
                                            elide: Text.ElideRight
                                        }
                                        Text {
                                            objectName: "stickerAdminEditorUuid"
                                            Layout.fillWidth: true
                                            text: editBody.card ? editBody.card.id : ""
                                            textFormat: Text.PlainText
                                            color: dialog.colors["text-muted"]
                                            font.pixelSize: 12
                                            elide: Text.ElideMiddle
                                        }
                                    }
                                }
                            }

                            GridLayout {
                                Layout.fillWidth: true
                                columns: 1
                                rowSpacing: 16
                                columnSpacing: 16
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 4
                                    Text {
                                        text: qsTr("Title")
                                        textFormat: Text.PlainText
                                        color: dialog.colors["text-primary"]
                                        font.pixelSize: 13
                                    }
                                    TextField {
                                        id: titleInput
                                        objectName: "stickerAdminTitleInput"
                                        Layout.fillWidth: true
                                        enabled: !dialog.busy
                                        font.pixelSize: 14
                                        Accessible.name: qsTr("Title")
                                        onTextChanged: {
                                            if (editBody.applying)
                                                return
                                            editBody.titleEdited = true
                                            editBody.markTouched()
                                            editBody.refreshGates()
                                        }
                                    }
                                }
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 4
                                    Text {
                                        text: qsTr("Accessible description")
                                        textFormat: Text.PlainText
                                        color: dialog.colors["text-primary"]
                                        font.pixelSize: 13
                                    }
                                    TextField {
                                        id: altInput
                                        objectName: "stickerAdminAltInput"
                                        Layout.fillWidth: true
                                        enabled: !dialog.busy
                                        font.pixelSize: 14
                                        Accessible.name: qsTr("Accessible description")
                                        onTextChanged: {
                                            if (editBody.applying)
                                                return
                                            editBody.altEdited = true
                                            editBody.markTouched()
                                            editBody.refreshGates()
                                        }
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        text: qsTr("A short image description for screen readers and unavailable previews.")
                                        textFormat: Text.PlainText
                                        color: dialog.colors["text-muted"]
                                        font.pixelSize: 12
                                        wrapMode: Text.Wrap
                                    }
                                }
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 4
                                    Text {
                                        text: qsTr("Category")
                                        textFormat: Text.PlainText
                                        color: dialog.colors["text-primary"]
                                        font.pixelSize: 13
                                    }
                                    ComboBox {
                                        id: categoryCombo
                                        objectName: "stickerAdminCategory"
                                        Layout.preferredWidth: 240
                                        Layout.alignment: Qt.AlignLeft
                                        enabled: !dialog.busy
                                        model: ["GIF", qsTr("Stickers")]
                                        font.pixelSize: 14
                                        Accessible.name: qsTr("Category")
                                        onActivated: {
                                            editBody.categoryEdited = true
                                            editBody.markTouched()
                                            editBody.refreshGates()
                                        }
                                    }
                                }
                            }

                            // Collapsible search-metadata section (reference
                            // <details>; summary toggles, both textareas
                            // one-value-per-line).
                            Button {
                                objectName: "stickerAdminMetaToggle"
                                text: qsTr("Search: tags and emoji")
                                flat: true
                                font.pixelSize: 13
                                onClicked: editBody.metaOpen = !editBody.metaOpen
                            }
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 12
                                visible: editBody.metaOpen
                                Text {
                                    Layout.fillWidth: true
                                    text: qsTr("One value per line. Up to 64 tags of 64 characters and up to 5 emoji.")
                                    textFormat: Text.PlainText
                                    color: dialog.colors["text-muted"]
                                    font.pixelSize: 12
                                    wrapMode: Text.Wrap
                                }
                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 16
                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 4
                                        Text {
                                            text: qsTr("Tags")
                                            textFormat: Text.PlainText
                                            color: dialog.colors["text-primary"]
                                            font.pixelSize: 13
                                        }
                                        TextArea {
                                            id: tagsInput
                                            objectName: "stickerAdminTagsInput"
                                            Layout.fillWidth: true
                                            Layout.preferredHeight: 84
                                            enabled: !dialog.busy
                                            font.pixelSize: 14
                                            Accessible.name: qsTr("Tags")
                                            onTextChanged: {
                                                if (editBody.applying)
                                                    return
                                                editBody.tagsEdited = true
                                                editBody.markTouched()
                                                editBody.refreshGates()
                                            }
                                        }
                                    }
                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 4
                                        Text {
                                            text: qsTr("Emoji")
                                            textFormat: Text.PlainText
                                            color: dialog.colors["text-primary"]
                                            font.pixelSize: 13
                                        }
                                        TextArea {
                                            id: emojiInput
                                            objectName: "stickerAdminEmojiInput"
                                            Layout.fillWidth: true
                                            Layout.preferredHeight: 84
                                            enabled: !dialog.busy
                                            font.pixelSize: 14
                                            Accessible.name: qsTr("Emoji")
                                            onTextChanged: {
                                                if (editBody.applying)
                                                    return
                                                editBody.emojiEdited = true
                                                editBody.markTouched()
                                                editBody.refreshGates()
                                            }
                                        }
                                    }
                                }
                            }

                            Text {
                                objectName: "stickerAdminInvalid"
                                Layout.fillWidth: true
                                visible: editBody.showInvalid
                                text: qsTr("Check the fields: a title is required, up to 64 tags of 64 characters (4096 bytes total), and up to 5 emoji.")
                                textFormat: Text.PlainText
                                color: dialog.colors["text-primary"]
                                font.pixelSize: 13
                                wrapMode: Text.Wrap
                                Accessible.role: Accessible.AlertMessage
                            }
                            Text {
                                objectName: "stickerAdminEditorError"
                                Layout.fillWidth: true
                                visible: editBody.failedKind.length > 0
                                text: editBody.failedKind === "forbidden"
                                    ? qsTr("You do not have permission to manage stickers.")
                                    : qsTr("Operation failed. Check the input and try again.")
                                textFormat: Text.PlainText
                                color: dialog.colors["text-primary"]
                                font.pixelSize: 13
                                wrapMode: Text.Wrap
                                Accessible.role: Accessible.AlertMessage
                            }
                            Text {
                                objectName: "stickerAdminSaved"
                                Layout.fillWidth: true
                                visible: editBody.saved
                                text: qsTr("Saved successfully")
                                textFormat: Text.PlainText
                                color: dialog.colors["text-primary"]
                                font.pixelSize: 13
                                Accessible.role: Accessible.StaticText
                            }
                            // #1183 reference deleteHelp: rendered as the
                            // role=alert line above the swapped confirm footer.
                            Text {
                                objectName: "stickerAdminDeleteHelp"
                                Layout.fillWidth: true
                                visible: editBody.confirmDelete
                                text: qsTr("The sticker will be permanently removed from the catalog and favorites. Sent messages will remain, but will show “Sticker unavailable” instead of the image. Unsaved edits will also be lost.")
                                textFormat: Text.PlainText
                                color: dialog.colors["text-primary"]
                                font.pixelSize: 13
                                wrapMode: Text.Wrap
                                Accessible.role: Accessible.AlertMessage
                            }
                        }
                    }
                }
            }
        }
        // Edit footer strip: the reference sticker-editor.ui.tsx renders the
        // save row as `sticky bottom-0 border-t bg-bg-elevated py-3` pinned
        // to the scroll viewport bottom; outside the Flickable it is always
        // visible and clickable (probe: inside the clip it fell past the
        // viewport edge and Qt culled pointer delivery).
        ColumnLayout {
            id: footerEdit
            objectName: "stickerAdminFooterEdit"
            visible: dialog.task === 1 && editBody.formVisible
            Layout.fillWidth: true
            spacing: 0

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 1
                color: dialog.colors["border-subtle"]
            }
            RowLayout {
                Layout.fillWidth: true
                Layout.topMargin: 12
                Layout.bottomMargin: 12
                spacing: 12
                Button {
                    id: stickerAdminDeleteButton
                    objectName: "stickerAdminDeleteButton"
                    visible: !editBody.confirmDelete
                    text: qsTr("Delete sticker")
                    enabled: editBody.card !== null && !dialog.busy
                    // text-danger in the reference: tint the label.
                    contentItem: Text {
                        text: stickerAdminDeleteButton.text
                        textFormat: Text.PlainText
                        color: dialog.colors["danger"]
                        font: stickerAdminDeleteButton.font
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                        opacity: stickerAdminDeleteButton.enabled ? 1.0 : 0.5
                    }
                    Keys.onEscapePressed: (event) => event.accepted = true
                    onClicked: editBody.confirmDelete = true
                }
                Button {
                    objectName: "stickerAdminDeleteCancel"
                    visible: editBody.confirmDelete
                    text: qsTr("Cancel")
                    enabled: !dialog.busy
                    Keys.onEscapePressed: (event) => event.accepted = true
                    onClicked: editBody.confirmDelete = false
                }
                Item { Layout.fillWidth: true }
                Button {
                    objectName: "stickerAdminSaveButton"
                    visible: !editBody.confirmDelete
                    text: qsTr("Save changes")
                    enabled: editBody.canSave && !dialog.busy
                    font.pixelSize: 14
                    Keys.onEscapePressed: (event) => event.accepted = true
                    onClicked: editBody.save()
                }
                Button {
                    id: stickerAdminDeleteConfirm
                    objectName: "stickerAdminDeleteConfirm"
                    visible: editBody.confirmDelete
                    text: editBody.requestKind === "delete"
                        ? qsTr("Deleting…")
                        : qsTr("Delete permanently")
                    enabled: !dialog.busy
                    contentItem: Text {
                        text: stickerAdminDeleteConfirm.text
                        textFormat: Text.PlainText
                        color: dialog.colors["danger"]
                        font: stickerAdminDeleteConfirm.font
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                        opacity: stickerAdminDeleteConfirm.enabled ? 1.0 : 0.5
                    }
                    Keys.onEscapePressed: (event) => event.accepted = true
                    onClicked: editBody.remove()
                }
            }
        }
        // Discard-confirm footer (role=alert): shown while a dirty
        // close/edit-switch request is pending. The reference passes it
        // through the AppDialog `footer` prop (sticker-admin.ui.tsx),
        // i.e. outside the scroll body with a border-t separator.
        ColumnLayout {
            id: footerConfirm
            objectName: "stickerAdminFooterConfirm"
            Layout.fillWidth: true
            Layout.topMargin: 16
            Layout.bottomMargin: 16
            spacing: 12
            visible: dialog.confirmClose && dialog.dirty

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 1
                color: dialog.colors["border-subtle"]
            }
            Text {
                objectName: "stickerAdminDiscardHelp"
                Layout.fillWidth: true
                text: qsTr("You have unsaved changes. Discard them?")
                textFormat: Text.PlainText
                color: dialog.colors["text-primary"]
                font.pixelSize: 14
                wrapMode: Text.Wrap
                Accessible.role: Accessible.AlertMessage
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                spacing: 16
                Button {
                    objectName: "stickerAdminKeepEditing"
                    text: qsTr("Keep editing")
                    enabled: !dialog.busy
                    Keys.onEscapePressed: (event) => event.accepted = true
                    onClicked: dialog.confirmClose = false
                }
                Button {
                    id: discardButton
                    objectName: "stickerAdminDiscard"
                    text: qsTr("Discard changes")
                    enabled: !dialog.busy
                    // text-accent in the reference: tint the label.
                    contentItem: Text {
                        text: discardButton.text
                        textFormat: Text.PlainText
                        color: dialog.colors["accent"]
                        font: discardButton.font
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                        opacity: parent.enabled ? 1.0 : 0.5
                    }
                    Keys.onEscapePressed: (event) => event.accepted = true
                    onClicked: {
                        if (dialog.pendingEdit.length > 0) {
                            dialog.edit(dialog.pendingEdit)
                            dialog.pendingEdit = ""
                            dialog.confirmClose = false
                        } else {
                            dialog.close()
                        }
                    }
                }
            }
        }
    }
}
