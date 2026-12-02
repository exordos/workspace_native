pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

ColumnLayout {
    id: actions
    required property var colors
    required property var mail
    required property var message
    property bool reader: false
    signal editDraftRequested(var message)

    readonly property bool live: !!mail?.live
    readonly property bool draftMode: live && message?.draft === true
    readonly property bool canAct: live && !!message && !mail.actionBusy && mail.state === "ready"
    readonly property bool inTrash: live && mail.folders.some(
        row => row.id === mail.folderId && row.kind === "trash")
    readonly property bool hasTrash: live && !!message && mail.folders.some(
        row => row.account === message.account && row.kind === "trash")
    readonly property string namePrefix: reader ? "mailReader" : "mailSelected"

    spacing: 6

    RowLayout {
        Layout.fillWidth: true
        spacing: 8
        Repeater {
            model: actions.draftMode ? [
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
            ]
            delegate: ActionButton { }
        }
        Item { Layout.fillWidth: true }
        Repeater {
            model: actions.draftMode ? [] : [
                { key: "star", label: actions.message?.starred ? qsTr("Unstar") : qsTr("Star"),
                    icon: "star.svg", allowed: actions.canAct },
                { key: "reply", label: qsTr("Reply"), icon: "reply.svg", allowed: false },
                { key: "forward", label: qsTr("Forward"), icon: "forward.svg", allowed: false }
            ]
            delegate: ActionButton { }
        }
    }

    NativeSelect {
        objectName: actions.reader ? "mailMoveFolder" : "mailSelectedMoveFolder"
        visible: actions.live && count > 0
        enabled: actions.canAct
        Layout.maximumWidth: 200
        Layout.minimumWidth: 88
        colors: actions.colors
        model: actions.live && actions.message ? actions.mail.moveTargets : []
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
        text: actions.live ? qsTr("Reply and forward are unavailable.")
                            : qsTr("Mail actions are unavailable in this preview.")
        Layout.fillWidth: true
        wrapMode: Text.Wrap
        color: actions.colors["text-secondary"]
        font.pixelSize: 13
    }

    component ActionButton: NativeIconButton {
        id: actionButton
        required property var modelData
        objectName: actions.namePrefix + "Action-" + modelData.key
        colors: actions.colors
        help: modelData.label
        asset: modelData.icon
        glyphSize: 20
        iconColor: modelData.key === "delete" || modelData.key === "deleteDraft"
            ? colors.danger : colors["text-primary"]
        visible: modelData.key !== "star" || actions.live
        enabled: modelData.allowed
        Accessible.description: enabled ? "" : actionNotice.text
        background: Rectangle {
            radius: 8
            color: actionButton.hovered ? actions.colors["sidebar-item-hover"] : actions.colors["card-bg"]
            border.width: actionButton.visualFocus ? 1 : 0
            border.color: actions.colors.accent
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
                actions.mail.applyMessageAction(actions.message.unread ? "read" : "unread")
                break
            case "star":
                actions.mail.applyMessageAction(actions.message.starred ? "unstar" : "star")
                break
            case "delete":
                actions.mail.applyMessageAction(actions.inTrash ? "restore" : "trash")
                break
            }
        }
    }
}
