pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs as FileDialogs

Dialog {
    id: dialog
    objectName: "mailComposeDialog"
    required property var colors
    required property var mail
    property var attachments: []
    property bool recipientsVisited: false
    // #1047: empty draftUuid creates a new draft (POST); a uuid edits the
    // existing row (PUT). The seed fields are filled by the page when the
    // dialog opens from a draft row.
    property string draftUuid: ""
    property string initialRecipients: ""
    property string initialSubject: ""
    property string initialBody: ""
    property string draftError: ""
    // #1054: the token of the in-flight save and the fields it submitted.
    // A reply only settles the composer whose session and snapshot it
    // matches; newer edits made while the request was in flight survive.
    property var saveSession: 0
    property var saveSnapshot: null
    readonly property bool hasRecipient: /[^,;\s]/.test(recipients.text)

    function recipientsList() {
        return recipients.text.split(/[,;]+/).map(function (part) { return part.trim(); })
                .filter(function (part) { return part.length > 0; })
    }
    function saveDraft() {
        // #1047 exordy finding 4733892314: the save path cannot carry
        // attachments yet, so refuse with a visible notice instead of
        // silently dropping the selected files.
        dialog.draftError = ""
        if (dialog.attachments.length > 0) {
            dialog.draftError = qsTr("Attachments cannot be saved with drafts yet. Remove them or send the message.")
            return
        }
        dialog.saveSnapshot = { recipients: recipients.text, subject: subject.text,
                                body: body.text, attachments: dialog.attachments.length }
        dialog.saveSession = mail.saveDraft(dialog.draftUuid, dialog.recipientsList(), subject.text, body.text)
    }
    Connections {
        target: dialog.mail
        function onDraftSaved(session, uuid) {
            // #1054: session 0 is a session-less broadcast refusal; anything
            // else belongs to exactly one compose session. A replaced or
            // already-settled composer ignores the late reply.
            if (session !== 0 && session !== dialog.saveSession)
                return
            dialog.saveSession = 0
            // exordy finding 4736066396: a successful create owns its row from
            // then on, even when a newer edit keeps this composer open - the
            // follow-up save PUTs the created draft instead of POSTing a twin.
            if (uuid && uuid.length > 0)
                dialog.draftUuid = uuid
            // exordy finding 4736066409: attachment changes are newer edits
            // too; the reply must not close the composer and drop them.
            const stale = dialog.saveSnapshot !== null
                    && (dialog.saveSnapshot.recipients !== recipients.text
                        || dialog.saveSnapshot.subject !== subject.text
                        || dialog.saveSnapshot.body !== body.text
                        || dialog.saveSnapshot.attachments !== dialog.attachments.length)
            dialog.saveSnapshot = null
            if (stale)
                return // the user typed after the snapshot: keep the composer open
            dialog.close()
        }
        function onDraftFailed(session, reason) {
            if (session !== 0 && session !== dialog.saveSession)
                return
            dialog.saveSession = 0
            dialog.saveSnapshot = null
            dialog.draftError = reason
        }
    }

    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(768, Math.max(1, parent.width - 32))
    height: Math.min(704, Math.max(1, parent.height - 32))
    padding: 20
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape
    onOpened: recipients.forceActiveFocus()
    onAboutToHide: chooser.close()

    function addAttachments(urls) {
        if (!opened)
            return
        attachments = attachments.concat(mail.describeAttachments(urls))
    }
    FileDialogs.FileDialog {
        id: chooser
        fileMode: FileDialogs.FileDialog.OpenFiles
        onAccepted: dialog.addAttachments(selectedFiles)
    }

    background: Rectangle {
        radius: 12
        color: dialog.colors["bg-elevated"]
        border.color: dialog.colors["border-subtle"]
    }

    contentItem: ColumnLayout {
        Accessible.role: Accessible.Dialog
        Accessible.name: qsTr("New message")
        spacing: 10
        RowLayout {
            Layout.fillWidth: true
            Text {
                text: qsTr("New message")
                color: dialog.colors["text-primary"]
                font.pixelSize: 16
                font.weight: Font.DemiBold
                Layout.fillWidth: true
            }
            NativeIconButton {
                objectName: "mailComposeClose"
                asset: "close.svg"
                help: qsTr("Close")
                glyphSize: 18
                colors: dialog.colors
                onClicked: dialog.close()
            }
        }
        Text {
            text: qsTr("To")
            color: dialog.colors["text-secondary"]
            font.pixelSize: 13
        }
        NativeField {
            id: recipients
            objectName: "mailComposeRecipients"
            implicitHeight: 40
            colors: dialog.colors
            Layout.fillWidth: true
            text: dialog.initialRecipients
            placeholderText: qsTr("Names or email addresses")
            Accessible.name: qsTr("To")
            onActiveFocusChanged: if (!activeFocus && dialog.opened) dialog.recipientsVisited = true
            onAccepted: subject.forceActiveFocus()
        }
        Text {
            objectName: "mailComposeRecipientsError"
            visible: dialog.recipientsVisited && !dialog.hasRecipient
            text: qsTr("Enter at least one recipient.")
            color: dialog.colors.danger
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 12
            Text {
                text: qsTr("Subject")
                color: dialog.colors["text-secondary"]
                font.pixelSize: 13
            }
            NativeField {
                id: subject
                objectName: "mailComposeSubject"
                colors: dialog.colors
                Layout.fillWidth: true
                implicitHeight: 36
                topPadding: 5
                bottomPadding: 5
                text: dialog.initialSubject
                Accessible.name: qsTr("Subject")
                background: Rectangle {
                    color: "transparent"
                    Rectangle {
                        anchors.bottom: parent.bottom
                        width: parent.width
                        height: 1
                        color: subject.activeFocus ? dialog.colors.accent : dialog.colors["border-subtle"]
                    }
                }
                onAccepted: body.forceActiveFocus()
            }
        }
        NativeIconButton {
            objectName: "mailComposeAttach"
            asset: "attach.svg"
            help: qsTr("Attach files")
            glyphSize: 18
            colors: dialog.colors
            onClicked: chooser.open()
        }
        ScrollView {
            id: fileList
            visible: dialog.attachments.length > 0
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(fileRows.implicitHeight, 100)
            contentWidth: availableWidth
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
            clip: true
            Flow {
                id: fileRows
                width: fileList.availableWidth
                spacing: 8
                Repeater {
                    model: dialog.attachments
                    delegate: Rectangle {
                        id: fileCard
                        required property var modelData
                        required property int index
                        width: Math.min(244, fileRows.width)
                        height: 52
                        radius: 8
                        color: dialog.colors["card-bg"]
                        RowLayout {
                            anchors.fill: parent
                            anchors.margins: 6
                            spacing: 8
                            NativeIconButton {
                                asset: "files.svg"
                                colors: dialog.colors
                                glyphSize: 18
                                enabled: false
                                Accessible.ignored: true
                            }
                            ColumnLayout {
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                spacing: 2
                                Text {
                                    objectName: "mailComposeAttachmentName-" + fileCard.index
                                    Layout.fillWidth: true
                                    text: fileCard.modelData.name
                                    textFormat: Text.PlainText
                                    color: dialog.colors["text-primary"]
                                    elide: Text.ElideMiddle
                                }
                                Text {
                                    objectName: "mailComposeAttachmentSize-" + fileCard.index
                                    text: fileCard.modelData.displaySize ?? ""
                                    textFormat: Text.PlainText
                                    font.pixelSize: 11
                                    color: dialog.colors["text-secondary"]
                                }
                            }
                            NativeIconButton {
                                objectName: "mailComposeRemove-" + fileCard.index
                                asset: "close.svg"
                                help: qsTr("Remove")
                                glyphSize: 16
                                colors: dialog.colors
                                onClicked: dialog.attachments = dialog.attachments.filter((_, i) => i !== fileCard.index)
                            }
                        }
                    }
                }
            }
        }
        Rectangle {
            Layout.fillWidth: true
            height: 1
            color: dialog.colors["border-subtle"]
        }
        ScrollView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 48
            clip: true
            TextArea {
                id: body
                objectName: "mailComposeBody"
                text: dialog.initialBody
                textFormat: TextEdit.PlainText
                placeholderText: qsTr("Write a message…")
                Accessible.name: qsTr("Message")
                color: dialog.colors["text-primary"]
                placeholderTextColor: dialog.colors["text-muted"]
                wrapMode: TextEdit.Wrap
                selectByMouse: true
                leftPadding: 0
                font.pixelSize: 14
                background: null
            }
        }
        RowLayout {
            Layout.fillWidth: true
            NativeButton {
                objectName: "mailComposeSend"
                primary: true
                enabled: false
                colors: dialog.colors
                text: qsTr("Send")
                Accessible.description: unsupported.text
            }
            Text {
                id: unsupported
                objectName: "mailComposeSendNotice"
                Layout.fillWidth: true
                text: qsTr("Sending mail is unavailable in this preview.")
                wrapMode: Text.WordWrap
                color: dialog.colors["text-secondary"]
            }
            NativeButton {
                objectName: "mailComposeSaveDraft"
                colors: dialog.colors
                visible: dialog.mail.live
                enabled: dialog.mail.live && !dialog.mail.draftBusy && dialog.hasRecipient
                text: qsTr("Save draft")
                onClicked: dialog.saveDraft()
            }
        }
        Text {
            objectName: "mailComposeDraftError"
            visible: text.length > 0
            text: dialog.draftError
            wrapMode: Text.WordWrap
            color: dialog.colors.danger
            Layout.fillWidth: true
        }
    }
}
