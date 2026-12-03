pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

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

            // Placeholder bodies for the sibling subtasks: import (#1181)
            // and metadata editor (#1182); #1183 rides inside the edit body.
            Item {
                objectName: "stickerAdminImportBody"
                Layout.fillWidth: true
                implicitHeight: 160
                visible: dialog.task === 0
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
