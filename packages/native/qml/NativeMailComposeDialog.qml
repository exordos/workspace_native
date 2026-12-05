pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs as FileDialogs
import Workspace.Native 1.0

Dialog {
    id: dialog
    objectName: "mailComposeDialog"
    required property var colors
    required property var mail
    property var attachments: []
    property var submissionSender: ({})
    property bool sendingText: false
    property string submissionUuid: ""
    property string submissionOutcome: ""
    readonly property bool textSubmissionAvailable: !!submissionSender.token && !draftUuid
                                                        && mode === "new"
    readonly property bool sendingLocked: sendingText || submissionUuid.length > 0
    readonly property string senderLabel: !submissionSender.address ? ""
        : submissionSender.label && submissionSender.label !== submissionSender.address
            ? qsTr("From: %1 <%2>").arg(submissionSender.label).arg(submissionSender.address)
            : qsTr("From: %1").arg(submissionSender.address)
    function sendText() {
        if (!textSubmissionAvailable || sendingLocked || attachments.length || saveSession !== 0)
            return
        submissionOutcome = ""
        sendingText = true
        if (!mail.sendNewText(submissionSender.token, recipientsList(), subject.text, body.text)) {
            sendingText = false
            submissionOutcome = "unverified"
        }
    }
    function submissionNotice() {
        if (sendingText)
            return qsTr("Queueing message…")
        switch (submissionOutcome) {
        case "queued": return qsTr("Message queued for delivery.")
        case "sent": return qsTr("Message sent.")
        case "changed": return qsTr("The draft changed. Open it in Drafts before trying again.")
        case "failed": return qsTr("Delivery failed. Check Drafts and Sent before trying again.")
        case "unknown": return qsTr("Delivery could not be confirmed. Check Drafts and Sent before trying again.")
        case "rejected": return qsTr("The server did not queue the message. Check Drafts.")
        case "unverified": return qsTr("The draft could not be verified. Check the sending account and Drafts.")
        }
        if (!textSubmissionAvailable)
            return qsTr("Sending mail is unavailable in this preview.")
        if (attachments.length)
            return qsTr("Sending attachments is not available yet.")
        return ""
    }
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
    // #1252: reference TITLES map (mail-compose.ui.tsx:31-36,118). The
    // reply/forward entry points are #1242 scope; the mode seam exists now so
    // the shipped title contract is testable and comes for free later.
    property string mode: "new"
    readonly property string composeTitle: mode === "reply" ? qsTr("Reply")
            : mode === "replyAll" ? qsTr("Reply all")
            : mode === "forward" ? qsTr("Forward")
            : qsTr("New message")
    // #1252: maximize flag (reference data-large) and the minimize-request flag
    // the page uses to keep the composer alive while minimized. Both reset when
    // the dialog closes (reference ui.tsx:137-143).
    property bool large: false
    property bool minimizeRequested: false
    // Dock pill text: the subject when the user typed one, else the mode title
    // (reference ui.tsx:221).
    readonly property string dockLabel: subject.text.trim().length > 0
            ? subject.text.trim() : composeTitle
    property var recipientTokens: splitRecipients(initialRecipients)
    readonly property var recipientAddresses: recipientTokens.concat(splitRecipients(recipients.text))
    readonly property bool hasRecipient: recipientAddresses.length > 0

    function splitRecipients(value) {
        return value.split(/[,;\r\n]+/).map(part => part.trim())
                .filter(part => part.length > 0)
    }
    function recipientsList() {
        return recipientAddresses
    }
    function commitRecipients(keepRemainder) {
        const input = recipients.text
        const separator = keepRemainder ? Math.max(input.lastIndexOf(","), input.lastIndexOf(";"),
                                                   input.lastIndexOf("\n"), input.lastIndexOf("\r")) : input.length
        if (separator < 0)
            return
        const complete = splitRecipients(input.slice(0, separator))
        if (complete.length > 0)
            recipientTokens = recipientTokens.concat(complete)
        recipients.text = keepRemainder ? input.slice(separator + 1).replace(/^\s+/, "") : ""
    }
    function removeRecipient(index) {
        recipientTokens = recipientTokens.filter((_, position) => position !== index)
        recipients.forceActiveFocus(Qt.OtherFocusReason)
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
        dialog.saveSnapshot = { recipients: JSON.stringify(dialog.recipientsList()), subject: subject.text,
                                body: body.text, attachments: dialog.attachments.length }
        dialog.saveSession = mail.saveDraft(dialog.draftUuid, dialog.recipientsList(), subject.text, body.text)
    }
    Connections {
        target: dialog.mail
        function onTextSubmissionFinished(token, outcome, uuid) {
            if (token !== dialog.submissionSender.token)
                return
            dialog.submissionUuid = uuid
            dialog.submissionOutcome = outcome
            dialog.sendingText = false
        }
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
                    && (dialog.saveSnapshot.recipients !== JSON.stringify(dialog.recipientsList())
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
    // #1252: reference box min(762, 100%-24) x min(700, 100%-24); the large
    // flag expands to 100%-24 on both axes (mail-compose.css:8-23,41-45).
    width: large ? Math.max(1, parent.width - 24)
                 : Math.min(762, Math.max(1, parent.width - 24))
    height: large ? Math.max(1, parent.height - 24)
                  : Math.min(700, Math.max(1, parent.height - 24))
    padding: 20
    modal: true
    focus: true
    closePolicy: sendingText ? Popup.NoAutoClose : Popup.CloseOnEscape
    onOpened: {
        minimizeRequested = false
        recipients.forceActiveFocus()
    }
    onClosed: large = false
    onAboutToHide: chooser.close()

    function addAttachments(urls) {
        if (!opened || sendingLocked)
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
        Accessible.name: dialog.composeTitle
        spacing: 10
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Text {
                objectName: "mailComposeTitle"
                text: dialog.composeTitle
                elide: Text.ElideRight
                color: dialog.colors["text-primary"]
                font.pixelSize: 16
                font.weight: Font.DemiBold
                Layout.fillWidth: true
            }
            // #1252 reference header order: minimize, maximize, dismiss
            // (mail-compose.ui.tsx:244-273), each in a 28 px slot.
            NativeIconButton {
                objectName: "mailComposeMinimize"
                asset: "composer-minimize.svg"
                help: qsTr("Minimize")
                glyphSize: 16
                Layout.preferredWidth: 28
                Layout.preferredHeight: 28
                colors: dialog.colors
                onClicked: {
                    dialog.minimizeRequested = true
                    dialog.close()
                }
            }
            NativeIconButton {
                objectName: "mailComposeMaximize"
                asset: dialog.large ? "composer-collapse-content.svg"
                                    : "composer-expand-content.svg"
                help: dialog.large ? qsTr("Restore size") : qsTr("Maximize")
                glyphSize: 16
                Layout.preferredWidth: 28
                Layout.preferredHeight: 28
                colors: dialog.colors
                onClicked: dialog.large = !dialog.large
            }
            NativeIconButton {
                objectName: "mailComposeClose"
                enabled: !dialog.sendingText
                asset: "close.svg"
                help: qsTr("Close")
                glyphSize: 18
                colors: dialog.colors
                onClicked: dialog.close()
            }
        }
        Text {
            objectName: "mailComposeSender"
            visible: text.length > 0
            text: dialog.senderLabel
            textFormat: Text.PlainText
            color: dialog.colors["text-secondary"]
            Layout.fillWidth: true
            elide: Text.ElideRight
        }
        Text {
            text: qsTr("To")
            color: dialog.colors["text-secondary"]
            font.pixelSize: 13
        }
        NativeField {
            id: recipients
            objectName: "mailComposeRecipients"
            enabled: !dialog.sendingLocked
            implicitHeight: 40
            colors: dialog.colors
            Layout.fillWidth: true
            placeholderText: qsTr("Email addresses")
            Accessible.name: qsTr("To")
            onTextEdited: dialog.commitRecipients(true)
            onActiveFocusChanged: {
                if (!activeFocus && dialog.opened) {
                    dialog.commitRecipients(false)
                    dialog.recipientsVisited = true
                }
            }
            onAccepted: {
                if (text.trim().length > 0)
                    dialog.commitRecipients(false)
                else
                    subject.forceActiveFocus()
            }
            Keys.onPressed: event => {
                if (event.key === Qt.Key_Backspace && event.modifiers === Qt.NoModifier
                        && text.length === 0 && dialog.recipientTokens.length > 0) {
                    dialog.removeRecipient(dialog.recipientTokens.length - 1)
                    event.accepted = true
                }
            }
        }
        ScrollView {
            id: recipientList
            objectName: "mailComposeRecipientList"
            visible: dialog.recipientTokens.length > 0
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(recipientRows.implicitHeight, 100)
            contentWidth: availableWidth
            contentHeight: recipientRows.implicitHeight
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
            clip: true
            Flow {
                id: recipientRows
                width: recipientList.availableWidth
                spacing: 6
                Repeater {
                    model: dialog.recipientTokens
                    delegate: Rectangle {
                        id: recipientCard
                        required property string modelData
                        required property int index
                        width: Math.min(recipientRows.width, 286, recipientLabel.implicitWidth + 69)
                        height: 32
                        radius: height / 2
                        color: dialog.colors["card-bg"]
                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 5
                            anchors.rightMargin: 4
                            spacing: 5
                            Rectangle {
                                Layout.preferredWidth: 22
                                Layout.preferredHeight: 22
                                radius: 11
                                color: dialog.colors["accent-soft"]
                                Accessible.ignored: true
                                Text {
                                    anchors.centerIn: parent
                                    text: recipientCard.modelData.charAt(0).toUpperCase()
                                    color: dialog.colors["text-primary"]
                                    font.pixelSize: 11
                                    Accessible.ignored: true
                                }
                            }
                            Text {
                                id: recipientLabel
                                objectName: "mailComposeRecipient-" + recipientCard.index
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                text: recipientCard.modelData
                                textFormat: Text.PlainText
                                elide: Text.ElideMiddle
                                color: dialog.colors["text-primary"]
                                font.pixelSize: 13
                            }
                            NativeIconButton {
                                objectName: "mailComposeRemoveRecipient-" + recipientCard.index
                                Layout.preferredWidth: 26
                                Layout.preferredHeight: 26
                                cornerRadius: 13
                                // A pointer press must not blur the editor before the
                                // click; committing its text would rebuild this repeater.
                                focusPolicy: Qt.TabFocus
                                asset: "close.svg"
                                help: qsTr("Remove recipient %1").arg(recipientCard.modelData)
                                glyphSize: 14
                                colors: dialog.colors
                                onClicked: dialog.removeRecipient(recipientCard.index)
                            }
                        }
                    }
                }
            }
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
                enabled: !dialog.sendingLocked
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
            enabled: !dialog.sendingLocked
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
                                enabled: !dialog.sendingLocked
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
            Layout.minimumHeight: 126
            clip: true
            TextArea {
                id: body
                objectName: "mailComposeBody"
                enabled: !dialog.sendingLocked
                text: dialog.initialBody
                textFormat: TextEdit.PlainText
                placeholderText: qsTr("Write a message…")
                Accessible.name: qsTr("Message")
                color: dialog.colors["text-primary"]
                placeholderTextColor: dialog.colors["text-secondary"]
                wrapMode: TextEdit.Wrap
                selectByMouse: true
                leftPadding: 0
                font.pixelSize: 14
                background: null
                // #1325 editor core: the compose editor paints the formatting
                // ledger as layout formats and rebases it on every edit, so
                // the draft path keeps receiving the plain body text unchanged.
                NativeComposeEditor {
                    id: composeEditor
                    Component.onCompleted: attach(body.textDocument)
                }
                // The reference binds Ctrl+B/I/U in the editor only
                // (mail-compose-editor.hook.ts onKeyDown): guard on editor
                // focus and skip IME composition.
                Shortcut {
                    sequence: StandardKey.Bold
                    enabled: body.activeFocus && !body.inputMethodComposing
                    onActivated: composeEditor.toggle("bold", body.selectionStart, body.selectionEnd)
                }
                Shortcut {
                    sequence: StandardKey.Italic
                    enabled: body.activeFocus && !body.inputMethodComposing
                    onActivated: composeEditor.toggle("italic", body.selectionStart, body.selectionEnd)
                }
                Shortcut {
                    sequence: StandardKey.Underline
                    enabled: body.activeFocus && !body.inputMethodComposing
                    onActivated: composeEditor.toggle("underline", body.selectionStart, body.selectionEnd)
                }
                // The caret's pending format follows the character to its left,
                // so typed text inherits the formatting where the caret sits.
                onCursorPositionChanged: composeEditor.setCaret(body.cursorPosition)
                // Selection survives a toolbar/menu focus round trip: Qt
                // collapses a TextEdit selection on focus-out, so the range is
                // remembered on every live selection change and restored when
                // focus returns (reference rememberSelection/restoreSelection).
                property int rememberedStart: -1
                property int rememberedEnd: -1
                function rememberSelection() {
                    if (activeFocus) {
                        rememberedStart = selectionStart
                        rememberedEnd = selectionEnd
                    }
                }
                onSelectionStartChanged: rememberSelection()
                onSelectionEndChanged: rememberSelection()
                onActiveFocusChanged: {
                    if (activeFocus && rememberedEnd > rememberedStart
                            && (selectionStart !== rememberedStart
                                || selectionEnd !== rememberedEnd))
                        select(rememberedStart, rememberedEnd)
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            NativeButton {
                objectName: "mailComposeSend"
                primary: true
                enabled: dialog.textSubmissionAvailable && !dialog.sendingLocked
                    && dialog.hasRecipient && body.text.trim().length > 0
                    && dialog.attachments.length === 0 && !dialog.mail.draftBusy
                colors: dialog.colors
                text: qsTr("Send")
                Accessible.description: unsupported.text
                onClicked: dialog.sendText()
            }
            Text {
                id: unsupported
                objectName: "mailComposeSendNotice"
                Layout.fillWidth: true
                text: dialog.submissionNotice()
                wrapMode: Text.WordWrap
                color: dialog.colors["text-secondary"]
            }
            NativeButton {
                objectName: "mailComposeSaveDraft"
                colors: dialog.colors
                visible: dialog.mail.live
                enabled: dialog.mail.live && !dialog.mail.draftBusy && dialog.hasRecipient
                    && !dialog.sendingLocked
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
