pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs as NativeDialogs

Item {
    id: editor

    required property var controller
    required property var colors
    required property var stream

    readonly property string context: String(stream.avatarContext || "")
    readonly property string error: String(stream.avatarError || "")
    visible: context.length > 0
    onVisibleChanged: if (!visible) closeActions()
    onContextChanged: closeActions()

    function closeActions() {
        if (menu && menu.opened) menu.close()
        if (picker && picker.visible) picker.close()
    }

    NativeIconButton {
        id: button
        objectName: "channelAvatarButton"
        anchors.fill: parent
        colors: editor.colors
        enabled: !Boolean(editor.stream.avatarBusy)
        asset: cueVisible ? "photo_camera.svg" : ""
        iconColor: "white"
        glyphSize: 24
        Accessible.name: qsTr("Change picture")
        readonly property bool cueVisible: hovered || visualFocus || menu.opened

        background: Rectangle {
            visible: button.cueVisible
            radius: width / 2
            color: "#99000000"
            border.width: button.visualFocus ? 2 : 0
            border.color: editor.colors.accent
        }

        HoverHandler {
            enabled: button.enabled
            cursorShape: Qt.PointingHandCursor
        }

        onClicked: {
            const point = editor.mapToItem(menu.parent, 0, editor.height + 4)
            menu.popup(point.x, point.y)
        }
    }

    Menu {
        id: menu
        objectName: "channelAvatarMenu"
        parent: Overlay.overlay
        width: 184
        padding: 4
        margins: 4
        background: Rectangle {
            radius: 6
            color: editor.colors["bg-elevated"]
            border.color: editor.colors["border-subtle"]
        }

        AvatarMenuItem {
            objectName: "channelAvatarUpload"
            text: qsTr("Choose image")
            onTriggered: {
                picker.requestContext = editor.context
                picker.open()
            }
        }

        AvatarMenuItem {
            objectName: "channelAvatarReset"
            enabled: String(editor.stream.avatar || "").length > 0
            text: qsTr("Clear")
            onTriggered: editor.controller.resetChannelAvatar(editor.context)
        }
    }

    component AvatarMenuItem: MenuItem {
        id: action
        implicitHeight: 32
        leftPadding: 10
        rightPadding: 10
        contentItem: Text {
            text: action.text
            textFormat: Text.PlainText
            font.pixelSize: 13
            color: editor.colors[action.enabled ? "text-primary" : "text-muted"]
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }
        background: Rectangle {
            radius: 4
            color: action.enabled && action.highlighted
                ? editor.colors["sidebar-item-hover"] : "transparent"
        }
    }

    ToolTip.visible: editor.visible && editor.error.length > 0 && !menu.opened && !picker.visible
    ToolTip.text: error
    ToolTip.timeout: 6000

    NativeDialogs.FileDialog {
        id: picker
        objectName: "channelAvatarPicker"

        property string requestContext: ""
        title: qsTr("Choose channel picture")
        nameFilters: ["Images (*.png *.jpg *.jpeg *.gif *.webp)"]
        onAccepted: if (editor.visible && requestContext === editor.context)
            editor.controller.uploadChannelAvatar(requestContext, selectedFile)
    }
}
