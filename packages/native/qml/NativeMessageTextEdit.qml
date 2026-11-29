import QtQuick

TextEdit {
    id: messageText

    font.pixelSize: 14

    // Qt's TextEdit updates its link cursor only with a linkHovered connection.
    onLinkHovered: {}

    Binding on renderType {
        when: Qt.platform.os === "linux" && messageText.textFormat === TextEdit.RichText
        value: TextEdit.NativeRendering
    }

    Component.onCompleted: nativeMessageTypography.attach(textDocument)
}
