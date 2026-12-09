pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ColumnLayout {
    id: actions
    required property var colors
    required property var mail
    required property var message
    property bool reader: false
    // #1450 (reference mail-actions.ui.tsx:119-137 at a0f5a195): the reader
    // back control is the first member of the action toolbar's leading group.
    property bool showBack: false
    signal editDraftRequested(var message)
    signal backRequested()
    onMessageChanged: mailDeleteForeverDialog.close()

    readonly property bool live: !!mail?.live
    readonly property bool draftMode: live && message?.draft === true
    readonly property bool canAct: live && !!message && !mail.actionBusy && mail.state === "ready"
    readonly property bool inTrash: live && mail.folders.some(
        row => row.id === mail.folderId && row.kind === "trash")
    readonly property bool hasTrash: live && !!message && mail.folders.some(
        row => row.account === message.account && row.kind === "trash")
    readonly property string namePrefix: reader ? "mailReader" : "mailSelected"

    spacing: 6

    // #1244: resolve the destination folder of a system kind (archive / spam)
    // for the message's own account - the reference maps archive and
    // report-spam onto move commands for those destinations
    // (mail-action-props.hook.tsx:126-129), it has no dedicated verb.
    function kindFolderUuid(kind) {
        if (!actions.message || !actions.mail)
            return ""
        const rows = actions.mail.folders ?? []
        for (const row of rows)
            if (row.kind === kind && row.account === actions.message.account)
                return row.id
        return ""
    }

    RowLayout {
        Layout.fillWidth: true
        visible: !actions.reader || actions.draftMode
        spacing: 8
        BackButton {
            // Only the visible toolbar instance carries the objectName, so
            // findChild-style handles stay unique per reader state.
            objectName: (actions.reader && actions.draftMode)
                ? actions.namePrefix + "Back" : ""
            visible: actions.showBack && actions.reader && actions.draftMode
        }
        Repeater {
            // The reader scene owns its own delegates; hidden duplicates of the
            // old set would shadow their objectNames.
            model: (actions.reader && !actions.draftMode) ? [] : (
            actions.draftMode ? [
                { key: "editDraft", label: qsTr("Edit draft"), icon: "pen.svg", allowed: true },
                { key: "deleteDraft", label: qsTr("Delete draft"), icon: "delete.svg",
                    allowed: !actions.mail.draftBusy && actions.mail.state === "ready" }
            ] : [
                { key: "mark", label: actions.message?.unread ? qsTr("Mark as read") : qsTr("Mark as unread"),
                    icon: "mail.svg", allowed: actions.canAct },
                { key: "delete", label: actions.inTrash ? qsTr("Restore")
                        : actions.live ? qsTr("Move to trash") : qsTr("Delete"),
                    icon: actions.inTrash ? "folder_open.svg" : "delete.svg",
                    allowed: actions.canAct && (actions.inTrash || (actions.hasTrash && !actions.message.queued)) }
            ])
            delegate: ActionButton { }
        }
        Item { Layout.fillWidth: true }
        Repeater {
            model: (actions.reader && !actions.draftMode) ? [] : (
            actions.draftMode ? [] : [
                { key: "star", label: actions.message?.starred ? qsTr("Unstar") : qsTr("Star"),
                    icon: "star.svg", allowed: actions.canAct },
                { key: "reply", label: qsTr("Reply"), icon: "reply.svg", allowed: false },
                { key: "forward", label: qsTr("Forward"), icon: "forward.svg", allowed: false }
            ])
            delegate: ActionButton { }
        }
    }

    // #1244 reader scene (reference mail-actions.ui.tsx:40-178): leading
    // group archive / toggleRead (+unread dot) / reportSpam / restore /
    // delete|deleteForever / move dropdown, trailing group toggleStar / reply
    // / react / forward. Buttons are fixed 40x40 ghosts on bg-elevated with
    // card-bg-active hover; destructive glyphs are danger-tinted. The pending
    // line replaces nothing - it renders between the groups while a batch
    // runs and every button is disabled (canAct already tracks actionBusy).
    RowLayout {
        id: readerBar
        objectName: actions.namePrefix + "ActionBar"
        visible: actions.reader && !actions.draftMode
        Layout.fillWidth: true
        spacing: 8

        BackButton {
            objectName: (actions.reader && !actions.draftMode)
                ? actions.namePrefix + "Back" : ""
            visible: actions.showBack
        }

        function leadingModel() {
            const out = []
            if (actions.mail?.offersArchive)
                out.push({ key: "archive", label: qsTr("Archive"),
                    icon: "archive.svg", size: 28, allowed: actions.canAct })
            out.push({ key: "toggleRead",
                label: actions.message?.unread ? qsTr("Mark as read") : qsTr("Mark as unread"),
                icon: "mail_activity.svg", size: 28, allowed: actions.canAct,
                dot: actions.message?.unread === true })
            if (actions.mail?.offersReportSpam)
                out.push({ key: "reportSpam", label: qsTr("Report spam"),
                    icon: "report.svg", size: 28, allowed: actions.canAct })
            if (actions.inTrash)
                out.push({ key: "restore", label: qsTr("Restore"),
                    icon: "repeat.svg", size: 22, allowed: actions.canAct })
            if (actions.mail?.offersTrash) {
                if (actions.inTrash)
                    out.push({ key: "deleteForever", label: qsTr("Delete permanently"),
                        icon: "delete.svg", size: 18, danger: true, allowed: actions.canAct })
                else if (actions.message?.queued !== true)
                    out.push({ key: "delete", label: qsTr("Move to trash"),
                        icon: "delete.svg", size: 18, danger: true, allowed: actions.canAct })
            }
            return out
        }
        function trailingModel() {
            return [
                { key: "toggleStar", label: actions.message?.starred ? qsTr("Unstar") : qsTr("Star"),
                    icon: "star_outline.svg", size: 24, allowed: actions.canAct,
                    liveOnly: true },
                // reply lands with the #1242 response row wiring; react is an
                // inert placeholder in the reference reader. Both render
                // disabled so the measured bar keeps its reference shape.
                { key: "reply", label: qsTr("Reply"), icon: "reply.svg", size: 22, allowed: false },
                { key: "react", label: qsTr("React"), icon: "sentiment_satisfied.svg",
                    size: 21, allowed: false },
                { key: "forward", label: qsTr("Forward"), icon: "forward.svg", size: 22, allowed: false }
            ]
        }
        function moveModel() {
            // Reference move dropdown filters out trash destinations
            // (mail-action-props.hook.tsx:132-134).
            const rows = actions.mail?.moveTargets ?? []
            return rows.filter(row => row.kind !== "trash")
                .map(row => ({ id: row.id, label: row.displayLabel }))
        }

        Repeater {
            model: readerBar.leadingModel()
            delegate: ActionButton { }
        }
        ActionButton {
            id: readerMoveButton
            modelData: ({ key: "move", label: qsTr("Move to folder"),
                icon: "folder_open.svg", size: 24, allowed: actions.canAct })
            visible: actions.live && readerBar.moveModel().length > 0
            onClicked: {
                // The menu parents into the overlay, so popup() takes scene
                // coordinates - anchor under the button via mapToItem(null).
                const anchor = readerMoveButton.mapToItem(
                    null, 0, readerMoveButton.height + 4)
                readerMoveMenu.popup(anchor.x, anchor.y)
            }
        }
        Menu {
            id: readerMoveMenu
            objectName: actions.namePrefix + "ActionMoveMenu"
            Repeater {
                model: readerBar.moveModel()
                delegate: MenuItem {
                    required property var modelData
                    objectName: actions.namePrefix + "ActionMoveItem-" + modelData.id
                    text: modelData.label
                    onTriggered: actions.mail.applyMessageAction("move", modelData.id)
                }
            }
        }
        Item { Layout.fillWidth: true }
        Text {
            objectName: actions.namePrefix + "ActionsPendingLine"
            visible: actions.live && actions.mail?.actionBusy === true
            text: qsTr("Applying changes…")
            textFormat: Text.PlainText
            color: actions.colors["text-secondary"]
            font.pixelSize: 14
        }
        Item { Layout.fillWidth: true }
        Repeater {
            model: readerBar.trailingModel()
            delegate: ActionButton { }
        }
    }

    // #1244 delete-forever confirm (reference mail-actions.ui.tsx:161-178,
    // AppDialog keyed mail.actions.deleteForever / mail.actions.deleteConfirm).
    // Clones the mailFolderDeleteDialog chrome of this page.
    Popup {
        id: mailDeleteForeverDialog
        objectName: actions.namePrefix + "DeleteForeverDialog"
        parent: Overlay.overlay
        x: Overlay.overlay ? Math.round((Overlay.overlay.width - width) / 2) : 0
        y: Overlay.overlay ? Math.round((Overlay.overlay.height - height) / 2) : 0
        width: Overlay.overlay ? Math.min(Overlay.overlay.width - 48, 448) : 448
        padding: 24
        modal: true
        dim: true
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        Overlay.modal: Rectangle { color: "#80000000" }
        background: Rectangle {
            radius: 10
            color: actions.colors["bg-elevated"]
            border.color: actions.colors["border-subtle"]
        }
        contentItem: Column {
            spacing: 16
            Text {
                objectName: actions.namePrefix + "DeleteForeverTitle"
                width: parent.width
                text: qsTr("Delete permanently")
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                font.pixelSize: 18
                font.weight: Font.DemiBold
                color: actions.colors["text-primary"]
            }
            Text {
                objectName: actions.namePrefix + "DeleteForeverBody"
                width: parent.width
                text: qsTr("This will permanently delete the message from Workspace.")
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                font.pixelSize: 14
                color: actions.colors["text-secondary"]
            }
            Row {
                anchors.right: parent.right
                spacing: 8
                Button {
                    objectName: actions.namePrefix + "DeleteForeverCancel"
                    text: qsTr("Cancel")
                    padding: 8
                    onClicked: mailDeleteForeverDialog.close()
                    background: Rectangle {
                        radius: 8
                        color: parent.hovered ? actions.colors["sidebar-item-hover"] : "transparent"
                        border.color: actions.colors["border-subtle"]
                    }
                }
                Button {
                    objectName: actions.namePrefix + "DeleteForeverConfirm"
                    text: qsTr("Delete permanently")
                    padding: 8
                    onClicked: {
                        mailDeleteForeverDialog.close()
                        actions.mail.applyMessageAction("deleteForever")
                    }
                    background: Rectangle {
                        radius: 8
                        color: parent.hovered ? actions.colors["sidebar-item-hover"]
                                              : actions.colors["card-bg"]
                        opacity: enabled ? 1.0 : 0.5
                    }
                }
            }
        }
    }

    NativeSelect {
        objectName: actions.reader ? "mailMoveFolder" : "mailSelectedMoveFolder"
        visible: actions.live && count > 0 && (!actions.reader || actions.draftMode)
        enabled: actions.canAct
        Layout.maximumWidth: 200
        Layout.minimumWidth: 88
        colors: actions.colors
        model: actions.live && actions.message && (!actions.reader || actions.draftMode)
            ? actions.mail.moveTargets : []
        currentIndex: -1
        placeholderText: qsTr("Move to folder")
        onActivated: index => {
            actions.mail.applyMessageAction("move", valueAt(index))
            currentIndex = -1
        }
    }

    Text {
        objectName: actions.namePrefix + "ActionError"
        visible: !!actions.message && !!actions.mail?.actionError
        text: actions.mail?.actionError ?? ""
        Layout.fillWidth: true
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        color: actions.colors.danger
        font.pixelSize: 13
    }

    Text {
        id: actionNotice
        objectName: actions.namePrefix + "ActionNotice"
        visible: !!actions.message && !actions.draftMode
        text: actions.live ? qsTr("Reply, forward and react are unavailable.")
                            : qsTr("Mail actions are unavailable in this preview.")
        Layout.fillWidth: true
        wrapMode: Text.Wrap
        color: actions.colors["text-secondary"]
        font.pixelSize: 13
    }

    // #1450 (reference mail-actions.ui.tsx:119-137 at a0f5a195): the back
    // control heads the toolbar's leading group - a ghost on the same chrome
    // as its neighbour actions (reader scene: fixed 40x40 on bg-elevated
    // with card-bg-active hover), chevron-right rotated 180 at 20 px (the
    // source SVG draws only in the right half of its viewBox), labelled by
    // the mail.reader.back tooltip / accessible name.
    component BackButton: NativeIconButton {
        id: backButton
        colors: actions.colors
        asset: "chevron-right.svg"
        rotation: 180
        help: qsTr("Back to messages")
        readonly property bool readerChrome: actions.reader && !actions.draftMode
        implicitWidth: readerChrome ? 40 : 36
        implicitHeight: readerChrome ? 40 : 36
        glyphSize: readerChrome ? 20 : 16
        iconColor: actions.colors["text-primary"]
        background: Rectangle {
            radius: 8
            color: backButton.hovered
                ? (backButton.readerChrome ? actions.colors["card-bg-active"]
                                           : actions.colors["sidebar-item-hover"])
                : (backButton.readerChrome ? actions.colors["bg-elevated"]
                                           : actions.colors["card-bg"])
            border.width: backButton.visualFocus ? 1 : 0
            border.color: actions.colors.accent
        }
        onClicked: actions.backRequested()
    }

    component ActionButton: NativeIconButton {
        id: actionButton
        required property var modelData
        objectName: actions.namePrefix + "Action-" + modelData.key
        colors: actions.colors
        help: modelData.label
        asset: modelData.icon
        // #1244: the reader scene pins per-reference glyph sizes on fixed
        // 40x40 ghosts; the older scenes keep the previous 36/20 baseline.
        readonly property bool readerChrome: actions.reader && !actions.draftMode
        implicitWidth: readerChrome ? 40 : 36
        implicitHeight: readerChrome ? 40 : 36
        glyphSize: modelData.size ?? 20
        iconColor: modelData.danger === true
                || modelData.key === "delete" || modelData.key === "deleteDraft"
            ? colors.danger : colors["text-primary"]
        visible: (modelData.key !== "star" || actions.live)
            && (modelData.liveOnly !== true || actions.live)
        enabled: modelData.allowed
        Accessible.description: enabled ? "" : actionNotice.text
        background: Rectangle {
            radius: 8
            color: actionButton.hovered
                ? (actionButton.readerChrome ? actions.colors["card-bg-active"]
                                             : actions.colors["sidebar-item-hover"])
                : (actionButton.readerChrome ? actions.colors["bg-elevated"]
                                             : actions.colors["card-bg"])
            border.width: actionButton.visualFocus ? 1 : 0
            border.color: actions.colors.accent
        }
        // Unread marker on the read toggle (reference mail-actions.ui.tsx:94-99):
        // an 8 px round dot inset right 1 / top 3 from the glyph box.
        Rectangle {
            objectName: modelData.dot === true ? actions.namePrefix + "ActionReadDot" : ""
            visible: modelData.dot === true
            width: 8
            height: 8
            radius: 4
            color: actions.colors["sidebar-unread"]
            x: Math.round((actionButton.width + actionButton.glyphSize) / 2) - 9
            y: Math.round((actionButton.height - actionButton.glyphSize) / 2) + 3
        }
        onClicked: {
            switch (modelData.key) {
            case "editDraft":
                actions.editDraftRequested(actions.message)
                break
            case "deleteDraft":
                actions.mail.deleteDraft(actions.message.uuid)
                break
            case "mark":
            case "toggleRead":
                actions.mail.applyMessageAction(actions.message.unread ? "read" : "unread")
                break
            case "star":
            case "toggleStar":
                actions.mail.applyMessageAction(actions.message.starred ? "unstar" : "star")
                break
            case "delete":
                actions.mail.applyMessageAction(actions.inTrash ? "restore" : "trash")
                break
            case "restore":
                actions.mail.applyMessageAction("restore")
                break
            case "archive": {
                const uuid = actions.kindFolderUuid("archive")
                if (uuid.length > 0)
                    actions.mail.applyMessageAction("move", uuid)
                break
            }
            case "reportSpam": {
                const uuid = actions.kindFolderUuid("spam")
                if (uuid.length > 0)
                    actions.mail.applyMessageAction("move", uuid)
                break
            }
            case "deleteForever":
                mailDeleteForeverDialog.open()
                break
            }
        }
    }
}