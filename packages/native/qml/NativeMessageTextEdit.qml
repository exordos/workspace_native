import QtQuick

TextEdit {
    id: messageText

    font.pixelSize: 14

    Binding on renderType {
        when: Qt.platform.os === "linux" && messageText.textFormat === TextEdit.RichText
        value: TextEdit.NativeRendering
    }

    Component.onCompleted: nativeMessageTypography.attach(textDocument)
}
