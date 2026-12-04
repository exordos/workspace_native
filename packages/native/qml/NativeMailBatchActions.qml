pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

ColumnLayout {
    id: batch
    required property var colors
    required property var mail
    required property var folder
    required property var selectedRows
    required property int visibleCount
    signal actionRequested(string action, string target)
    signal selectPageRequested()

    readonly property bool canAct: !!mail?.live && !!folder && selectedRows.length > 0
        && mail.state === "ready" && !mail.actionBusy && !mail.pagePending
    readonly property bool inTrash: folder?.kind === "trash"
    readonly property bool hasQueued: selectedRows.some(row => row.queued)
    readonly property bool hasTrash: (mail?.folders ?? []).some(row =>
        row.account === folder?.account && row.kind === "trash")
    readonly property var moveTargets: (mail?.folders ?? []).filter(row =>
        row.id !== folder?.id && row.account === folder?.account
        && (!hasQueued || row.kind !== "trash")).map(row => ({id: row.id, displayLabel: row.title}))

    spacing: 6
    RowLayout {
        Layout.fillWidth: true
        spacing: 6
        NativeIconButton {
            objectName: "mailSelectVisible"
            colors: batch.colors
            asset: "check.svg"
            help: qsTr("Select messages on this page")
            enabled: batch.visibleCount > batch.selectedRows.length
                && batch.mail?.state === "ready" && !batch.mail.actionBusy && !batch.mail.pagePending
            onClicked: batch.selectPageRequested()
        }
        Repeater {
            model: [
                { action: "read", help: qsTr("Mark as read"), asset: "mail.svg",
                    show: batch.selectedRows.some(row => row.unread) },
                { action: "unread", help: qsTr("Mark as unread"), asset: "mail.svg",
                    show: batch.selectedRows.some(row => !row.unread) },
                { action: batch.inTrash ? "restore" : "trash",
                    help: batch.inTrash ? qsTr("Restore") : qsTr("Move to trash"),
                    asset: batch.inTrash ? "folder_open.svg" : "delete.svg",
                    show: batch.inTrash || (batch.hasTrash && !batch.hasQueued) }
            ]
            delegate: ActionButton { }
        }
        Item { Layout.fillWidth: true }
        Repeater {
            model: [
                { action: "star", help: qsTr("Star"), asset: "star.svg",
                    show: batch.selectedRows.some(row => !row.starred) },
                { action: "unstar", help: qsTr("Unstar"), asset: "star.svg",
                    show: batch.selectedRows.some(row => row.starred) }
            ]
            delegate: ActionButton { }
        }
    }

    NativeSelect {
        objectName: "mailBatchMoveFolder"
        visible: batch.canAct && count > 0
        Layout.maximumWidth: 200
        Layout.minimumWidth: 100
        colors: batch.colors
        model: batch.moveTargets
        currentIndex: -1
        placeholderText: qsTr("Move to folder")
        onActivated: index => {
            batch.actionRequested("move", valueAt(index));
            currentIndex = -1;
        }
    }

    component ActionButton: NativeIconButton {
        id: actionButton
        required property var modelData
        objectName: "mailBatchAction-" + modelData.action
        colors: batch.colors
        help: modelData.help
        asset: modelData.asset
        glyphSize: 20
        iconColor: modelData.action === "trash" ? colors.danger
            : modelData.action === "unstar" ? colors.accent : colors["text-primary"]
        visible: !!modelData.show
        enabled: batch.canAct
        background: Rectangle {
            radius: 8
            color: actionButton.hovered ? batch.colors["sidebar-item-hover"] : batch.colors["card-bg"]
            border.width: actionButton.visualFocus ? 1 : 0
            border.color: batch.colors.accent
        }
        Rectangle {
            visible: actionButton.modelData.action === "unread"
            anchors.top: parent.top
            anchors.right: parent.right
            anchors.margins: 6
            width: 7
            height: 7
            radius: 4
            color: batch.colors["sidebar-unread"]
        }
        onClicked: batch.actionRequested(modelData.action, "")
    }
}
