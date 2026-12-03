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
    height: Math.min(content.implicitHeight + padding * 2,
                     (parent ? parent.height : 720) - 2 * y)
    padding: 24
    Overlay.modal: Rectangle { color: "#80000000" }
    background: Rectangle {
        radius: 12
        color: dialog.colors["bg-elevated"]
        border.color: dialog.colors["border-subtle"]
    }

    contentItem: Flickable {
        id: body
        // Escape never closes this dialog nor the sticker panel behind it
        // (reference stopPropagation): the Popup root is not an Item, so the
        // swallow lives on the content Flickable, which every focused child
        // propagates through.
        Keys.onEscapePressed: (event) => event.accepted = true
        width: dialog.availableWidth
        height: dialog.availableHeight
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
                                        RowLayout {
                                            id: resultRow
                                            required property var modelData
                                            required property int index
                                            objectName: "stickerAdminImportRow-" + index
                                            Layout.fillWidth: true
                                            Layout.topMargin: index > 0 ? 12 : 0
                                            Layout.bottomMargin: 12 // reference py-3
                                            spacing: 12
                                            Rectangle {
                                                Layout.topMargin: -12
                                                visible: resultRow.index > 0
                                                Layout.fillWidth: true
                                                Layout.preferredHeight: 1
                                                color: dialog.colors["border-subtle"]
                                            }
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

                NativeDialogs.FileDialog {
                    id: importPicker
                    objectName: "stickerAdminImportPicker"
                    title: qsTr("ZIP archive (up to 40 MiB)")
                    nameFilters: ["ZIP archives (*.zip)"]
                    onAccepted: importBody.selectArchive(selectedFile)
                }
            }
            Item {
                objectName: "stickerAdminEditBody"
                Layout.fillWidth: true
                implicitHeight: 160
                visible: dialog.task === 1
            }

            // Discard-confirm footer (role=alert): shown in place of the
            // normal (absent) footer while a dirty close/edit-switch request
            // is pending.
            ColumnLayout {
                objectName: "stickerAdminFooterConfirm"
                Layout.fillWidth: true
                spacing: 12
                visible: dialog.confirmClose && dialog.dirty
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
}
