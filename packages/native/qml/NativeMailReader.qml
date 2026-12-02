pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ScrollView {
    id: reader
    required property var colors
    property var message: null
    property string sampleNotice: ""
    required property var mail
    signal backRequested()
    signal editDraftRequested(var message)
    clip: true
    contentWidth: availableWidth
    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
    onMessageChanged: if (contentItem) contentItem.contentY = 0

    Column {
        width: reader.availableWidth
        spacing: 12

        ReaderLine {
            objectName: "mailReaderSampleNotice"
            visible: reader.sampleNotice.length > 0
            text: reader.sampleNotice
            color: reader.colors["text-primary"]
        }

        RowLayout {
            width: parent.width
            spacing: 8

            NativeIconButton {
                objectName: "mailReaderBack"
                Layout.alignment: Qt.AlignTop
                colors: reader.colors
                asset: "chevron-right.svg"
                rotation: 180
                help: qsTr("Back to messages")
                glyphSize: 20
                iconColor: reader.colors["text-primary"]
                onClicked: reader.backRequested()
            }
            NativeMailActions {
                Layout.fillWidth: true
                reader: true
                mail: reader.mail
                message: reader.message
                colors: reader.colors
                onEditDraftRequested: draft => reader.editDraftRequested(draft)
            }
        }

        Text {
            objectName: "mailReaderTitle"
            width: reader.availableWidth
            text: reader.message?.subject ?? ""
            color: reader.colors["text-primary"]
            font.pixelSize: 22
            font.weight: Font.DemiBold
            wrapMode: Text.Wrap
            textFormat: Text.PlainText
        }
        RowLayout {
            width: parent.width
            spacing: 10
            Rectangle {
                Layout.preferredWidth: 32
                Layout.preferredHeight: 32
                Layout.alignment: Qt.AlignTop
                radius: 16
                color: reader.colors["accent-soft"]
                Text {
                    anchors.centerIn: parent
                    text: (reader.message?.sender ?? "").trim().charAt(0).toUpperCase()
                    textFormat: Text.PlainText
                    color: reader.colors["text-primary"]
                    font.pixelSize: 14
                }
            }
            ColumnLayout {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                spacing: 3
                ReaderLine {
                    objectName: "mailReaderFrom"
                    Layout.fillWidth: true
                    text: qsTr("From: %1").arg(reader.message?.sender ?? "")
                    font.weight: Font.DemiBold
                    color: reader.colors["text-primary"]
                }
                ReaderLine {
                    objectName: "mailReaderTo"
                    Layout.fillWidth: true
                    visible: (reader.message?.recipients ?? []).length > 0
                    text: qsTr("To: %1").arg((reader.message?.recipients ?? []).join(", "))
                }
                ReaderLine {
                    objectName: "mailReaderDate"
                    Layout.fillWidth: true
                    text: qsTr("Date: %1").arg(reader.message ? reader.message.date || reader.message.time : "")
                }
            }
        }
        Rectangle {
            visible: reader.message !== null
            width: reader.availableWidth
            height: 1
            color: reader.colors["border-subtle"]
        }
        ReaderLine {
            objectName: "mailReaderOversizedNotice"
            // #1037: oversized imports lose their attachments server-side and
            // the DTO marks that read-only; absent means false.
            visible: reader.message !== null && reader.message.attachmentsNotLoaded === true
            text: qsTr("Attachments were not loaded for this oversized message.")
        }
        ReaderLine {
            objectName: "mailReaderBody"
            text: reader.message ? (reader.message.body ?? qsTr("Message body unavailable")) : ""
            font.pixelSize: 14
            color: reader.colors["text-primary"]
            lineHeight: 1.35
        }
        Repeater {
            model: reader.message?.attachments ?? []
            delegate: ReaderLine {
                required property string modelData
                required property int index
                objectName: "mailReaderAttachment-" + index
                text: qsTr("Attachment: %1").arg(modelData)
            }
        }
    }

    component ReaderLine: Text {
        visible: reader.message !== null
        width: reader.availableWidth
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        color: reader.colors["text-muted"]
        font.pixelSize: 13
    }
}
