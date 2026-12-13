pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs as FileDialogs
import QtQuick.Effects
import Workspace.Native 1.0

Dialog {
    id: dialog
    objectName: "mailComposeDialog"
    required property var colors
    required property var mail
    // #1358: the attachment slots live in the store (#1255); the composer
    // reads their projection and drives the transitions through the store
    // seams. attachmentBaseline is the attachment SIGNATURE (one identity
    // token per slot, see attachmentSignature) the last seed/save left
    // behind, so a draft reopened with its adopted attachments reads clean
    // rather than dirty - while a same-count swap still reads dirty
    // (exordy finding 4866176683). initialAttachments seeds the slots when
    // the dialog opens on a draft row (the page maps the server rows to
    // the store shape).
    readonly property var attachmentRows: mail.composeAttachments
    property string attachmentBaseline: ""
    property int replaceSlotId: 0
    property var initialAttachments: []
    property var submissionSender: ({})
    property bool sendingText: false
    property string submissionUuid: ""
    property string submissionOutcome: ""
    // #1579: keyboard focus carry for the attachment cards. The Repeater
    // re-incubates every delegate when composeAttachmentsChanged publishes
    // the upload settle, and Qt drops the focused old delegate's focus onto
    // a passive fallback (the file-list ScrollView or the window itself)
    // while the replacement card incubates. The slot id of the focused
    // Remove is kept here; the re-incubated delegate claims the focus back
    // while it still rests on a passive target (ids are store-monotonic,
    // so a stale carry can never fire). Any real control the user parked
    // focus on disarms the carry instead.
    property int removeFocusCarrySlot: 0
    // #1579 round 2 (exo-review): live count of attachment-card Remove
    // focus watchers. Every delegate registers at completion and
    // unregisters at destruction, so the number equals the live cards;
    // native-mail-test pins the balance across upload rebuilds so a
    // future watcher that outlives its card cannot slip back in.
    property int removeFocusWatchersLive: 0
    // Qt parks the dropped focus on passive containers after disposing the
    // focused item; those targets are safe to reclaim, a real control is not.
    function attachmentFocusIsPassive(win, item) {
        return item === null || item === win.contentItem || item === fileList
    }
    readonly property bool textSubmissionAvailable: !!submissionSender.token && !draftUuid
                                                        && mode === "new"
    readonly property bool sendingLocked: sendingText || submissionUuid.length > 0
    readonly property string senderLabel: !submissionSender.address ? ""
        : submissionSender.label && submissionSender.label !== submissionSender.address
            ? qsTr("From: %1 <%2>").arg(submissionSender.label).arg(submissionSender.address)
            : qsTr("From: %1").arg(submissionSender.address)
    // #1328 compose dialogs (reference mail-compose-dialogs.ui.tsx @ad280b0).
    // The send/schedule wire round is not landed, so the reference
    // scheduleAllowed gate (needs an onSchedule handler) stays false until it
    // is: the split chevron renders disabled while the schedule dialog itself
    // is complete and driven through a test seam (see the design doc).
    property bool scheduleAllowedForTest: false
    readonly property bool scheduleAllowed: scheduleAllowedForTest
    // Dormant schedule sink: with no send/schedule wire round the confirm
    // only records the chosen instant here; the scheduler round consumes it
    // (docs/NATIVE_DESKTOP_MAIL_COMPOSE_DIALOGS.md).
    property real scheduledAtMs: 0
    // #1328 reference send-label switch (mail-compose.ui.tsx:121-123):
    // reply-all or more than one To address reads "Send to all".
    readonly property string sendLabel: mode === "replyAll" || toRows.length > 1
            ? qsTr("Send to all") : qsTr("Send")

    // #1328 link allowlist (reference safeLink, dialogs.ui.tsx:12-20): the
    // trimmed value must be an http(s) or mailto address. The native plain
    // text editor inserts the URL at the remembered selection instead of an
    // anchor node (recorded deviation in the design doc).
    function validatedLink(raw) {
        const value = String(raw).trim()
        const lower = value.toLowerCase()
        // #1386: a scheme alone (https://, http://, mailto:) or an empty
        // http(s) host has no usable destination; accepting it would silently
        // overwrite the selection with a dead address. Require a destination
        // before any body edit happens.
        let dest = ""
        if (lower.startsWith("http://"))
            dest = value.slice(7)
        else if (lower.startsWith("https://"))
            dest = value.slice(8)
        else if (lower.startsWith("mailto:"))
            dest = value.slice(7)
        else
            return ""
        if (dest.length === 0)
            return ""
        if (!lower.startsWith("mailto:")) {
            // #1386 exordy: the http(s) host must be non-empty. Cut the
            // authority at the first '/', '?' or '#' so "https://?q=x" and
            // "https://#frag" read as hostless (the same shape as the
            // existing "https:///path"), drop any userinfo so "https://user@"
            // has no hostname left, and reject a bare ":port" authority.
            let host = dest
            const seps = ["/", "?", "#"]
            for (let i = 0; i < seps.length; ++i) {
                const at = host.indexOf(seps[i])
                if (at >= 0)
                    host = host.substring(0, at)
            }
            const userInfo = host.lastIndexOf("@")
            if (userInfo >= 0)
                host = host.substring(userInfo + 1)
            if (host.length === 0 || host.startsWith(":"))
                return ""
        }
        return value.length < 2000 && !/\s/.test(value) ? value : ""
    }
    function insertLinkAtSelection(url) {
        const start = body.rememberedStart >= 0 ? body.rememberedStart : body.cursorPosition
        const end = body.rememberedStart >= 0 ? Math.max(body.rememberedEnd, start) : start
        body.remove(start, end)
        body.insert(start, url)
        body.cursorPosition = start + url.length
        // Consume the remembered range: the focus-return handler must not
        // re-select the pre-insert range over the inserted URL.
        body.rememberedStart = -1
        body.rememberedEnd = -1
        body.forceActiveFocus()
    }
    // #1328 local discard semantics: clear the compose state and close;
    // server-side draft deletion joins the draft-delete wire round
    // (design doc).
    function discardCompose() {
        toRows = []
        ccRows = []
        bccRows = []
        recipientRevision += 1
        initialRecipients = ""
        initialCc = ""
        initialBcc = ""
        initialSubject = ""
        initialBody = ""
        initialBodyHtml = ""
        subjectBaseline = ""
        bodyBaseline = ""
        baselineBodyHtml = ""
        senderBaseline = ""
        subject.text = ""
        body.text = ""
        body.rememberedStart = -1
        body.rememberedEnd = -1
        mail.resetComposeAttachments()
        attachmentBaseline = ""
        draftUuid = ""
        draftError = ""
        close()
    }
    // #1314: baseline dirty check for the page's minimized-switch guard. The
    // baseline is the seed the open draft was last seeded or saved with
    // (markSavedBaseline / the confirmed save snapshot), so a draft that was
    // merely re-opened is clean and may be replaced without a prompt.
    // The baselines are DECOUPLED from the
    // seed bindings - subject.text and body.text stay live-bound to
    // initialSubject/initialBody, so writing those on a confirmed (possibly
    // stale) save reply would re-seed the editor to the confirmed copy, the
    // behaviour the decoupling prevents. subjectBaseline/bodyBaseline are
    // dirty-check state only and never move the editor.
    property string subjectBaseline: ""
    property string bodyBaseline: ""
    // The plain-text baseline cannot see a
    // formatting-only edit, so the serialized rich body (toHtml of text plus
    // the formatting ledger) is baselined alongside it.
    property string baselineBodyHtml: ""
    // The From selection is part of what a
    // save commits (it chooses the mailbox the draft lands in), so the dirty
    // check baselines it too - armed at every (re-)seed, at markSavedBaseline
    // and on every confirmed save snapshot, and it never moves the editor.
    property string senderBaseline: ""
    // exordy finding 4866176683: a slot COUNT cannot see a same-count swap -
    // drop A and add B while a save is held and the late reply would close
    // the composer with A still on the server. The signature names each slot
    // by its resolved urn, or by its session-unique slot id while unresolved,
    // so any identity change moves it even when the count does not.
    function attachmentSignature() {
        const parts = []
        for (let i = 0; i < attachmentRows.length; ++i) {
            const row = attachmentRows[i]
            const rowUrn = String(row.urn ?? "")
            parts.push(rowUrn.length > 0 ? "u:" + rowUrn : "s:" + String(row.id))
        }
        return parts.sort().join("|")
    }
    // Shared comparison of an in-flight/confirmed save snapshot against the
    // live editor. #1374 introduced it for the stale-reply check; #1314 reuses
    // it so the in-flight copy counts as unsaved work for the switch guard
    // too - the two comparisons can never drift apart.
    function snapshotDiffersFromEditor(snap) {
        return snap.to !== JSON.stringify(emailsOf(toRows))
                || snap.cc !== JSON.stringify(emailsOf(ccRows))
                || snap.bcc !== JSON.stringify(emailsOf(bccRows))
                || snap.subject !== subject.text
                || snap.body !== body.text
                || snap.attachments !== attachmentSignature()
                || snap.sender !== senderAccountId
                || snap.bodyHtml !== composeEditor.toHtml()
    }
    function recipientSetOf(input) {
        const list = []
        const parts = Array.isArray(input) ? emailsOf(input) : String(input).split(/[,;\r\n]+/)
        for (const raw of parts) {
            const e = String(raw).trim().toLowerCase()
            if (e.length)
                list.push(e)
        }
        return list.sort().join("|")
    }
    function hasUnsavedEdits() {
        if (subject.text !== subjectBaseline || body.text !== bodyBaseline)
            return true
        // Bold, links or alignment can
        // change without touching plain text - the serialized ledger must
        // match too before a switch may replace the editor silently.
        if (composeEditor.toHtml() !== baselineBodyHtml)
            return true
        // A save still in flight whose
        // submitted copy differs from the editor is unsaved work - the late
        // reply re-baselines to that copy, so reverting the editor under the
        // held request must still prompt before a switch destroys it.
        if (saveSession !== 0 && saveSnapshot !== null
                && snapshotDiffersFromEditor(saveSnapshot))
            return true
        // An unconfirmed From selection is
        // an unsaved edit too - a save would route the draft to that mailbox.
        if (senderAccountId !== senderBaseline)
            return true
        // Invalid or incomplete input stays
        // in a field's query instead of a chip; that typed text is unsaved.
        if (toField.query.trim().length > 0 || ccField.query.trim().length > 0
                || bccField.query.trim().length > 0)
            return true
        if (attachmentSignature() !== attachmentBaseline)
            return true
        return recipientSetOf(toRows) !== recipientSetOf(initialRecipients)
                || recipientSetOf(ccRows) !== recipientSetOf(initialCc)
                || recipientSetOf(bccRows) !== recipientSetOf(initialBcc)
    }
    function markSavedBaseline() {
        // #1314: an adopted server restore makes what the editor now holds
        // the saved baseline for hasUnsavedEdits.
        initialSubject = subject.text
        initialBody = body.text
        subjectBaseline = subject.text
        bodyBaseline = body.text
        baselineBodyHtml = composeEditor.toHtml()
        senderBaseline = senderAccountId
        initialRecipients = emailsOf(toRows).join(", ")
        initialCc = emailsOf(ccRows).join(", ")
        initialBcc = emailsOf(bccRows).join(", ")
        attachmentBaseline = attachmentSignature()
    }
    function sendText() {
        // #1374 exordy finding 4822726831: an incomplete restore must not
        // leave the composer either - sending it delivers the frozen prefix.
        if (!textSubmissionAvailable || sendingLocked || attachmentRows.length
                || saveSession !== 0 || contentTruncated)
            return
        submissionOutcome = ""
        sendingText = true
        if (!mail.sendNewText(submissionSender.token, emailsOf(toRows),
                              emailsOf(ccRows), emailsOf(bccRows), subject.text, body.text,
                              composeEditor.toHtml())) {
            sendingText = false
            submissionOutcome = "unverified"
        }
    }
    // #1360: From is the single source of truth for the guarded submission:
    // the store revalidates the target mailbox and rebinds its Drafts folder
    // and sender before the selection sticks. A refused rebind (send already
    // in flight, ambiguous mailbox) snaps the selector back to the account
    // the send actually uses, so the selection can never contradict Send.
    function applySenderSelection(accountId) {
        const id = String(accountId)
        if (!mail || !textSubmissionAvailable || !submissionSender.account) {
            dialog.senderAccountId = id
            return
        }
        const rebound = mail.rebindNewTextSubmission(id)
        if (rebound && rebound.token) {
            dialog.submissionSender = rebound
            dialog.senderAccountId = String(rebound.account)
        } else {
            dialog.senderAccountId = String(submissionSender.account)
        }
    }
    function submissionNotice() {
        if (contentTruncated)
            return qsTr("This draft is too large to open in full. Sending would discard the part that did not load.")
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
        if (attachmentRows.length)
            return qsTr("Sending attachments is not available yet.")
        return ""
    }
    property bool recipientsVisited: false
    // #1047: empty draftUuid creates a new draft (POST); a uuid edits the
    // existing row (PUT). The seed fields are filled by the page when the
    // dialog opens from a draft row.
    property string draftUuid: ""
    property string initialRecipients: ""
    // #1361: a reopened draft seeds Cc and Bcc from its saved row exactly
    // like To; chip removal stays the only way to empty a list.
    property string initialCc: ""
    property string initialBcc: ""
    property string initialSubject: ""
    property string initialBody: ""
    // #1374: raw html part of a draft opened for editing (workspaceMessage
    // row field bodyHtml); seeds the editor document + formatting ledger.
    property string initialBodyHtml: ""
    property string draftError: ""
    // #1374 exordy finding 4822726831: the restored-block bound can freeze
    // the editor document (NativeComposeEditor::parseHtml reports it). The
    // editor then carries only a prefix of the wire html, so saving would
    // PUT the prefix over the intact draft: save and send are refused with
    // a visible notice until a source that fits lands (re-seed on a new
    // draft switch or an adopted server copy clears the flag).
    property bool contentTruncated: false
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
    // #1253: per-field recipient rows [{email, name?}] like the reference
    // draft model (mail-drafts.model.ts:41-43); the revision counter ticks in
    // every mutation seam so used-address bindings recompute (QML var
    // identity is not stable across property reads).
    property var toRows: []
    property var ccRows: []
    property var bccRows: []
    property int recipientRevision: 0
    property var suggestionDirectory: []
    // Selected mailbox identity for the From row (reference senderId).
    property var senderRows: []
    // #1360: until the user acts, the selection follows the account the
    // guarded submission is bound to, so the selector and the sender label
    // can never disagree before Send.
    property string senderAccountId: dialog.submissionSender.account
                                     ? String(dialog.submissionSender.account) : ""
    property bool ccExpanded: false
    property bool bccExpanded: false
    property bool fromExpanded: false
    // #1326 mention ledger for the insert toolbar (reference passes
    // recipientSuggestions, the workspace contacts - mail-compose.ui.tsx:319).
    // Native has no contact ledger yet, so callers inject {name,email} rows;
    // #1375 wires the production caller (NativeMailPage) to the live
    // recipient directory (#1253 MailStore::recipientDirectory).
    property var mentionContacts: []

    // Reference enterText: text lands at the editor caret and the editor
    // keeps focus (mail-compose-toolbar.ui.tsx insert menus).
    function enterText(text) {
        body.insert(body.cursorPosition, text)
        body.forceActiveFocus()
    }

    Component.onCompleted: {
        for (const raw of initialRecipients.split(/[,;\r\n]+/)) {
            const trimmed = raw.trim()
            if (trimmed.length > 0)
                toRows = toRows.concat([{email: trimmed}])
        }
        // #1361: a reopened draft's saved Cc/Bcc seed the same chip lists
        // as To, and a populated field opens expanded (the reference
        // prefills all three rows that carry addresses).
        for (const raw of initialCc.split(/[,;\r\n]+/)) {
            const trimmed = raw.trim()
            if (trimmed.length > 0)
                ccRows = ccRows.concat([{email: trimmed}])
        }
        if (ccRows.length > 0)
            ccExpanded = true
        for (const raw of initialBcc.split(/[,;\r\n]+/)) {
            const trimmed = raw.trim()
            if (trimmed.length > 0)
                bccRows = bccRows.concat([{email: trimmed}])
        }
        if (bccRows.length > 0)
            bccExpanded = true
        suggestionDirectory = mail.recipientDirectory().map(email => ({email: email}))
        // #1358: a reopened draft seeds the compose slots from its server
        // attachment rows (the store keeps the urn-name fallback). The slots
        // live exactly as long as this composer instance; the slot ->
        // page-row map mirrors MailStore::adoptDraftAttachments' contract.
        if (draftUuid.length > 0 && initialAttachments.length > 0) {
            mail.adoptDraftAttachments(initialAttachments.map(function (row) {
                return { urn: row.urn ?? "", fileName: row.fileName ?? "",
                         size: row.sizeBytes ?? 0, type: row.contentType ?? "" }
            }))
        }
        attachmentBaseline = attachmentSignature()
    }

    // #1189: this dialog instance IS the
    // composer session (NativeMailPage keeps exactly one composer alive),
    // so destroying the dialog is the store's observation of a discard.
    // The parked create identity dies here: a replacement composer mints
    // its own identity and can never probe or overwrite the abandoned draft.
    Component.onDestruction: {
        if (dialog.mail) {
            dialog.mail.abandonUnconfirmedDraftCreate()
            // #1358: the compose slots belong to this composer session; the
            // next one starts from an empty slot ledger.
            dialog.mail.resetComposeAttachments()
        }
    }

    function emailsOf(rows) {
        return rows.map(row => String(row.email))
    }
    readonly property var recipientAddresses: (() => {
        recipientRevision
        return emailsOf(toRows).concat(emailsOf(ccRows)).concat(emailsOf(bccRows))
    })()
    readonly property bool hasRecipient: recipientAddresses.length > 0
    // The reference usedAddresses spans all three recipient fields
    // (mail-compose-fields.ui.tsx model.usedAddresses).
    readonly property var usedKeys: (() => {
        recipientRevision
        return recipientAddresses.map(email => email.toLowerCase())
    })()

    function addRecipients(field, rows) {
        const used = new Set(recipientAddresses.map(email => email.toLowerCase()))
        const fresh = []
        for (const row of rows) {
            const key = String(row.email).toLowerCase()
            if (used.has(key))
                continue
            used.add(key)
            fresh.push(row)
        }
        if (fresh.length === 0)
            return
        if (field === "cc")
            ccRows = ccRows.concat(fresh)
        else if (field === "bcc")
            bccRows = bccRows.concat(fresh)
        else
            toRows = toRows.concat(fresh)
        recipientRevision += 1
    }
    function removeRecipientRow(field, email) {
        const drop = rows => rows.filter(row => String(row.email).toLowerCase() !== email.toLowerCase())
        if (field === "cc")
            ccRows = drop(ccRows)
        else if (field === "bcc")
            bccRows = drop(bccRows)
        else
            toRows = drop(toRows)
        recipientRevision += 1
        toField.focusInput()
    }
    // Toggle rule (mail-compose-fields.ui.tsx:56-59): a row that still holds
    // a query cannot be collapsed.
    function toggleEnvelope(field) {
        if (field === "cc" && ccExpanded && ccField.query.trim().length > 0)
            return
        if (field === "bcc" && bccExpanded && bccField.query.trim().length > 0)
            return
        if (field === "cc")
            ccExpanded = !ccExpanded
        else if (field === "bcc")
            bccExpanded = !bccExpanded
        else
            fromExpanded = !fromExpanded
    }
    function saveDraft() {
        // #1255/#1358: the store refuses the save while a compose slot lacks
        // its resolved urn (reference mail-draft-sync.lib.ts:131 gate) and
        // reply lands the notice through onDraftFailed - the composer no
        // longer rejects attachment saves itself.
        dialog.draftError = ""
        if (dialog.contentTruncated) {
            // #1374 exordy finding 4822726831: the editor only carries a
            // frozen prefix of the wire document; a save would PUT that
            // prefix over the intact draft, so refuse visibly instead.
            dialog.draftError = qsTr("This draft is too large to open in full. Saving would discard the part that did not load.")
            return
        }
        dialog.saveSnapshot = { to: JSON.stringify(emailsOf(toRows)),
                                cc: JSON.stringify(emailsOf(ccRows)),
                                bcc: JSON.stringify(emailsOf(bccRows)),
                                subject: subject.text,
                                body: body.text, attachments: attachmentSignature(),
                                sender: dialog.senderAccountId,
                                bodyHtml: composeEditor.toHtml() }
        // #1253: the reference wire carries cc_addresses/bcc_addresses and
        // files the draft in the sender's own mailbox (mail-draft-sync.lib.ts
        // :98-108 @ad280b0).
        dialog.saveSession = mail.saveDraft(dialog.draftUuid, emailsOf(toRows),
                                            emailsOf(ccRows), emailsOf(bccRows),
                                            subject.text, body.text, dialog.senderAccountId,
                                            composeEditor.toHtml())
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
        function onDraftServerDraftChosen(serverUuid, serverSubject, serverBody,
                                          serverHtml) {
            // #1258: adopting the server copy is an editor remount (reference
            // mail-compose-props.hook.ts:168-172 @ad280b0): the fields take the
            // server copy and the local edits go away with it.
            // #1359: only the composer editing the owning draft consumes it.
            if (String(serverUuid) !== dialog.draftUuid)
                return
            subject.text = serverSubject
            // exordy finding 4818903853: an html server copy remounts with its
            // formatting (same parse the draft-open restore uses); a plain
            // server copy remounts as text and clears the ledger.
            const html = String(serverHtml ?? "")
            if (html.length) {
                const parsed = composeEditor.parseHtml(html)
                body.text = parsed.text
                composeEditor.loadSpans(parsed.spans)
                composeEditor.loadBlocks(parsed.blocks ?? [])
                dialog.contentTruncated = parsed.truncated === true
            } else {
                body.text = serverBody
                composeEditor.loadSpans([])
                composeEditor.loadBlocks([])
                dialog.contentTruncated = false
            }
            // #1314: the adopted server copy is the new saved baseline.
            dialog.markSavedBaseline()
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
            // #1374: a formatting-only edit is a newer edit too. The
            // comparison lives in snapshotDiffersFromEditor, shared with
            // hasUnsavedEdits.
            const stale = dialog.saveSnapshot !== null
                    && dialog.snapshotDiffersFromEditor(dialog.saveSnapshot)
            // The confirmed snapshot becomes
            // the dirty-check baseline even on a STALE reply - the server now
            // holds it, so keeping an older baseline would let the editor read
            // as clean after returning to its old seed and a switch would
            // discard silently. Only the DECOUPLED baselines move here: the
            // seed-bound editor is never re-seeded down to the confirmed copy
            // (#1054 heldDraftSavePreservesNewerEdits), and the composer stays
            // open.
            if (dialog.saveSnapshot) {
                const snap = dialog.saveSnapshot
                dialog.subjectBaseline = String(snap.subject)
                dialog.bodyBaseline = String(snap.body)
                dialog.baselineBodyHtml = String(snap.bodyHtml)
                dialog.senderBaseline = String(snap.sender)
                dialog.initialRecipients = JSON.parse(String(snap.to)).join(", ")
                dialog.initialCc = JSON.parse(String(snap.cc)).join(", ")
                dialog.initialBcc = JSON.parse(String(snap.bcc)).join(", ")
                dialog.attachmentBaseline = String(snap.attachments)
            }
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
    // #1253: Escape closes the dialog only when no suggestion list is open
    // (the reference field consumes Escape only while it has matches).
    readonly property bool envelopeSuggestions: toField.suggestionsVisible
            || (ccField.visible && ccField.suggestionsVisible)
            || (bccField.visible && bccField.suggestionsVisible)
    closePolicy: (sendingText || envelopeSuggestions) ? Popup.NoAutoClose : Popup.CloseOnEscape
    onOpened: {
        minimizeRequested = false
        toField.focusInput()
    }
    onClosed: large = false
    onAboutToHide: {
        chooser.close()
        emojiMenu.close()
        mentionMenu.close()
        fontSizeMenu.close()
        textColorMenu.close()
        textStyleMenu.close()
        alignmentMenu.close()
    }

    // #1358: the picker hands the store the urls - the store creates one slot
    // per file and starts its upload immediately (reference
    // mail-drafts.model.ts:552-583). A routed re-selection (reference
    // replacementId flow) swaps only that slot's file handle.
    function addAttachments(urls) {
        if (!opened || sendingLocked)
            return
        if (replaceSlotId > 0) {
            const slot = replaceSlotId
            replaceSlotId = 0
            if (urls.length > 0)
                mail.replaceComposeAttachment(slot, urls[0])
            return
        }
        mail.addComposeAttachments(urls)
    }
    FileDialogs.FileDialog {
        id: chooser
        fileMode: FileDialogs.FileDialog.OpenFiles
        onAccepted: dialog.addAttachments(selectedFiles)
    }
    FileDialogs.FileDialog {
        id: imageChooser
        objectName: "mailComposeImageChooser"
        fileMode: FileDialogs.FileDialog.OpenFiles
        nameFilters: ["Images (*.png *.jpg *.jpeg *.gif *.webp *.bmp *.heic *.heif)"]
        onAccepted: dialog.addAttachments(selectedFiles)
    }
    // #1326 insert menus. Menus follow the #1248 recipe: NEVER bind parent
    // (the popup's own parent write trips the binding-loop warning-as-error);
    // openFromTrigger resolves the overlay imperatively at open time.
    Menu {
        id: emojiMenu
        objectName: "mailComposeEmojiMenu"
        width: 180
        topPadding: 5
        bottomPadding: 5
        leftPadding: 1
        rightPadding: 1
        modal: false
        dim: false
        focus: true
        closePolicy: Popup.CloseOnPressOutside | Popup.CloseOnEscape
        background: Rectangle {
            radius: 6
            color: dialog.colors["bg-elevated"]
            border.color: dialog.colors["border-subtle"]
        }
        function openFromTrigger(trigger) {
            const overlay = Overlay.overlay
            if (overlay)
                emojiMenu.parent = overlay
            else if (!emojiMenu.parent)
                emojiMenu.parent = dialog
            const host = emojiMenu.parent
            const local = trigger.mapToItem(host, 0, trigger.height + 4)
            x = Math.max(0, Math.min(local.x, host.width - width))
            y = Math.min(local.y, host.height - height)
            popup()
        }
        Repeater {
            // Fixed set from the reference (mail-compose-toolbar.ui.tsx:113).
            model: ["😊", "👍", "❤️", "🎉", "👋", "✅"]
            delegate: ItemDelegate {
                required property string modelData
                required property int index
                objectName: "mailComposeEmojiItem-" + index
                width: emojiMenu.availableWidth
                height: 34
                leftPadding: 10
                rightPadding: 10
                hoverEnabled: true
                contentItem: Text {
                    text: modelData
                    font.pixelSize: 15
                    color: dialog.colors["text-primary"]
                    verticalAlignment: Text.AlignVCenter
                }
                background: Rectangle {
                    color: hovered ? dialog.colors["card-bg-active"] : "transparent"
                }
                onClicked: {
                    emojiMenu.close()
                    dialog.enterText(modelData)
                }
            }
        }
    }
    // #1328 Send options menu (reference mail-compose.ui.tsx:446-475
    // @ad280b0): one Schedule item, opened from the split chevron; same
    // #1248 menu recipe as the insert menus above (no parent binding).
    Menu {
        id: sendOptionsMenu
        objectName: "mailComposeSendMenuPopup"
        width: 220
        topPadding: 5
        bottomPadding: 5
        leftPadding: 1
        rightPadding: 1
        modal: false
        dim: false
        focus: true
        closePolicy: Popup.CloseOnPressOutside | Popup.CloseOnEscape
        background: Rectangle {
            radius: 6
            color: dialog.colors["bg-elevated"]
            border.color: dialog.colors["border-subtle"]
        }
        function openFromTrigger(trigger) {
            const overlay = Overlay.overlay
            if (overlay)
                sendOptionsMenu.parent = overlay
            else if (!sendOptionsMenu.parent)
                sendOptionsMenu.parent = dialog
            const host = sendOptionsMenu.parent
            const local = trigger.mapToItem(host, 0, trigger.height + 4)
            x = Math.max(0, Math.min(local.x, host.width - width))
            y = Math.min(local.y, host.height - height)
            popup()
        }
        ItemDelegate {
            id: sendMenuScheduleRow
            objectName: "mailComposeSendMenuSchedule"
            width: sendOptionsMenu.availableWidth
            height: 34
            leftPadding: 10
            rightPadding: 10
            hoverEnabled: true
            text: qsTr("Schedule send")
            contentItem: Text {
                text: sendMenuScheduleRow.text
                font.pixelSize: 14
                color: dialog.colors["text-primary"]
                verticalAlignment: Text.AlignVCenter
            }
            background: Rectangle {
                color: sendMenuScheduleRow.hovered ? dialog.colors["card-bg-active"] : "transparent"
            }
            onClicked: {
                sendOptionsMenu.close()
                scheduleDialog.openFor()
            }
        }
    }

    Menu {
        id: mentionMenu
        objectName: "mailComposeMentionMenu"
        width: 240
        topPadding: 5
        bottomPadding: 5
        leftPadding: 1
        rightPadding: 1
        modal: false
        dim: false
        focus: true
        closePolicy: Popup.CloseOnPressOutside | Popup.CloseOnEscape
        background: Rectangle {
            radius: 6
            color: dialog.colors["bg-elevated"]
            border.color: dialog.colors["border-subtle"]
        }
        function openFromTrigger(trigger) {
            const overlay = Overlay.overlay
            if (overlay)
                mentionMenu.parent = overlay
            else if (!mentionMenu.parent)
                mentionMenu.parent = dialog
            const host = mentionMenu.parent
            const local = trigger.mapToItem(host, 0, trigger.height + 4)
            x = Math.max(0, Math.min(local.x, host.width - width))
            y = Math.min(local.y, host.height - height)
            popup()
        }
        Repeater {
            model: dialog.mentionContacts
            delegate: ItemDelegate {
                required property var modelData
                required property int index
                objectName: "mailComposeMentionItem-" + index
                width: mentionMenu.availableWidth
                height: 34
                leftPadding: 10
                rightPadding: 10
                hoverEnabled: true
                contentItem: Text {
                    text: modelData.name && modelData.name.length > 0
                            ? modelData.name : modelData.email
                    elide: Text.ElideMiddle
                    font.pixelSize: 13
                    color: dialog.colors["text-primary"]
                    verticalAlignment: Text.AlignVCenter
                }
                background: Rectangle {
                    color: hovered ? dialog.colors["card-bg-active"] : "transparent"
                }
                onClicked: {
                    mentionMenu.close()
                    dialog.enterText("@" + modelData.email + " ")
                }
            }
        }
    }

    // #1327 format toolbar state (reference mail-compose-toolbar.ui.tsx:185-318
    // @ad280b0). The size menu caption and check mark are LOCAL pick state
    // (the reference useState("15") default caption, it does not follow the
    // caret), and formatSelection() resolves the range a menu action applies
    // to: the live selection if present, else the range remembered across the
    // menu focus round trip, else the caret (where the engine's pending value
    // applies instead of a painted span).
    property string sizeMenuValue: "15"
    readonly property var fontSizeValues: [10, 12, 15, 18, 24, 32, 48]
    function formatSelection() {
        if (body.selectionEnd > body.selectionStart)
            return [body.selectionStart, body.selectionEnd]
        if (body.rememberedEnd > body.rememberedStart)
            return [body.rememberedStart, body.rememberedEnd]
        return [body.cursorPosition, body.cursorPosition]
    }
    Menu {
        id: fontSizeMenu
        objectName: "mailComposeFontSizeMenu"
        width: 120
        topPadding: 5
        bottomPadding: 5
        leftPadding: 1
        rightPadding: 1
        modal: false
        dim: false
        focus: true
        closePolicy: Popup.CloseOnPressOutside | Popup.CloseOnEscape
        background: Rectangle {
            radius: 6
            color: dialog.colors["bg-elevated"]
            border.color: dialog.colors["border-subtle"]
        }
        function openFromTrigger(trigger) {
            const overlay = Overlay.overlay
            if (overlay)
                fontSizeMenu.parent = overlay
            else if (!fontSizeMenu.parent)
                fontSizeMenu.parent = dialog
            const host = fontSizeMenu.parent
            const local = trigger.mapToItem(host, 0, trigger.height + 4)
            x = Math.max(0, Math.min(local.x, host.width - width))
            y = Math.min(local.y, host.height - height)
            popup()
        }
        Repeater {
            model: dialog.fontSizeValues
            delegate: ItemDelegate {
                id: sizeItem
                required property int modelData
                required property int index
                objectName: "mailComposeSizeItem-" + index
                property bool checkedItem: dialog.sizeMenuValue === String(modelData)
                width: fontSizeMenu.availableWidth
                height: 34
                leftPadding: 10
                rightPadding: 10
                hoverEnabled: true
                contentItem: RowLayout {
                    spacing: 6
                    Text {
                        Layout.fillWidth: true
                        text: String(sizeItem.modelData)
                        font.pixelSize: 13
                        color: dialog.colors["text-primary"]
                        verticalAlignment: Text.AlignVCenter
                    }
                    Text {
                        text: "\u2713"
                        visible: sizeItem.checkedItem
                        font.pixelSize: 13
                        color: dialog.colors["accent"]
                    }
                }
                background: Rectangle {
                    color: hovered ? dialog.colors["card-bg-active"] : "transparent"
                }
                onClicked: {
                    fontSizeMenu.close()
                    dialog.sizeMenuValue = String(modelData)
                    const r = dialog.formatSelection()
                    composeEditor.setFontSize(modelData, r[0], r[1])
                }
            }
        }
    }
    Menu {
        id: textColorMenu
        objectName: "mailComposeColorMenu"
        width: 160
        topPadding: 5
        bottomPadding: 5
        leftPadding: 1
        rightPadding: 1
        modal: false
        dim: false
        focus: true
        closePolicy: Popup.CloseOnPressOutside | Popup.CloseOnEscape
        background: Rectangle {
            radius: 6
            color: dialog.colors["bg-elevated"]
            border.color: dialog.colors["border-subtle"]
        }
        function openFromTrigger(trigger) {
            const overlay = Overlay.overlay
            if (overlay)
                textColorMenu.parent = overlay
            else if (!textColorMenu.parent)
                textColorMenu.parent = dialog
            const host = textColorMenu.parent
            const local = trigger.mapToItem(host, 0, trigger.height + 4)
            x = Math.max(0, Math.min(local.x, host.width - width))
            y = Math.min(local.y, host.height - height)
            popup()
        }
        Repeater {
            model: [qsTr("Default"), qsTr("Black"), qsTr("Red"), qsTr("Orange"),
                qsTr("Green"), qsTr("Blue"), qsTr("Purple")]
            delegate: ItemDelegate {
                required property string modelData
                required property int index
                objectName: "mailComposeColorItem-" + index
                width: textColorMenu.availableWidth
                height: 34
                leftPadding: 10
                rightPadding: 10
                hoverEnabled: true
                contentItem: Text {
                    text: modelData
                    font.pixelSize: 13
                    color: dialog.colors["text-primary"]
                    verticalAlignment: Text.AlignVCenter
                }
                background: Rectangle {
                    color: hovered ? dialog.colors["card-bg-active"] : "transparent"
                }
                onClicked: {
                    textColorMenu.close()
                    const r = dialog.formatSelection()
                    composeEditor.setForeColor(index, r[0], r[1])
                }
            }
        }
    }
    // #1327 slice 3: the style and alignment menus (reference ToolbarMenu
    // items, mail-compose-toolbar.ui.tsx:214-223 and :263-272 @ad280b0).
    // Both are plain action items (no checked marks in the reference).
    Menu {
        id: textStyleMenu
        objectName: "mailComposeTextStyleMenu"
        width: 160
        topPadding: 5
        bottomPadding: 5
        leftPadding: 1
        rightPadding: 1
        modal: false
        dim: false
        focus: true
        closePolicy: Popup.CloseOnPressOutside | Popup.CloseOnEscape
        background: Rectangle {
            radius: 6
            color: dialog.colors["bg-elevated"]
            border.color: dialog.colors["border-subtle"]
        }
        function openFromTrigger(trigger) {
            const overlay = Overlay.overlay
            if (overlay)
                textStyleMenu.parent = overlay
            else if (!textStyleMenu.parent)
                textStyleMenu.parent = dialog
            const host = textStyleMenu.parent
            const local = trigger.mapToItem(host, 0, trigger.height + 4)
            x = Math.max(0, Math.min(local.x, host.width - width))
            y = Math.min(local.y, host.height - height)
            popup()
        }
        Repeater {
            model: [qsTr("Normal"), qsTr("Heading 1"), qsTr("Heading 2"), qsTr("Heading 3")]
            delegate: ItemDelegate {
                required property string modelData
                required property int index
                objectName: "mailComposeStyleItem-" + index
                width: textStyleMenu.availableWidth
                height: 34
                leftPadding: 10
                rightPadding: 10
                hoverEnabled: true
                contentItem: Text {
                    text: modelData
                    font.pixelSize: 13
                    color: dialog.colors["text-primary"]
                    verticalAlignment: Text.AlignVCenter
                }
                background: Rectangle {
                    color: hovered ? dialog.colors["card-bg-active"] : "transparent"
                }
                onClicked: {
                    textStyleMenu.close()
                    const r = dialog.formatSelection()
                    composeEditor.setBlockStyle(index, r[0], r[1])
                }
            }
        }
    }
    Menu {
        id: alignmentMenu
        objectName: "mailComposeAlignmentMenu"
        width: 160
        topPadding: 5
        bottomPadding: 5
        leftPadding: 1
        rightPadding: 1
        modal: false
        dim: false
        focus: true
        closePolicy: Popup.CloseOnPressOutside | Popup.CloseOnEscape
        background: Rectangle {
            radius: 6
            color: dialog.colors["bg-elevated"]
            border.color: dialog.colors["border-subtle"]
        }
        function openFromTrigger(trigger) {
            const overlay = Overlay.overlay
            if (overlay)
                alignmentMenu.parent = overlay
            else if (!alignmentMenu.parent)
                alignmentMenu.parent = dialog
            const host = alignmentMenu.parent
            const local = trigger.mapToItem(host, 0, trigger.height + 4)
            x = Math.max(0, Math.min(local.x, host.width - width))
            y = Math.min(local.y, host.height - height)
            popup()
        }
        Repeater {
            model: [qsTr("Left"), qsTr("Center"), qsTr("Right"), qsTr("Justify")]
            delegate: ItemDelegate {
                required property string modelData
                required property int index
                objectName: "mailComposeAlignItem-" + index
                width: alignmentMenu.availableWidth
                height: 34
                leftPadding: 10
                rightPadding: 10
                hoverEnabled: true
                contentItem: Text {
                    text: modelData
                    font.pixelSize: 13
                    color: dialog.colors["text-primary"]
                    verticalAlignment: Text.AlignVCenter
                }
                background: Rectangle {
                    color: hovered ? dialog.colors["card-bg-active"] : "transparent"
                }
                onClicked: {
                    alignmentMenu.close()
                    const r = dialog.formatSelection()
                    composeEditor.setBlockAlignment(index, r[0], r[1])
                }
            }
        }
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
        NativeMailRecipientField {
            id: toField
            objectName: "mailComposeToField"
            Layout.fillWidth: true
            floatParent: Overlay.overlay
            enabled: !dialog.sendingLocked
            colors: dialog.colors
            prefix: "mailComposeTo"
            inputObjectName: "mailComposeRecipients"
            chipBase: "mailComposeRecipient"
            removeBase: "mailComposeRemoveRecipient"
            labelText: qsTr("To")
            placeholder: qsTr("Name or email address")
            recipientRows: dialog.toRows
            suggestionRows: dialog.suggestionDirectory
            usedKeys: dialog.usedKeys
            revision: dialog.recipientRevision
            onAddRequested: (rows) => dialog.addRecipients("to", rows)
            onRemoveRequested: (email) => dialog.removeRecipientRow("to", email)
            onBlurred: dialog.recipientsVisited = true
            onAcceptedEmpty: subject.forceActiveFocus()
        }
        NativeMailRecipientField {
            id: ccField
            objectName: "mailComposeCcField"
            visible: dialog.ccExpanded
            floatParent: Overlay.overlay
            enabled: !dialog.sendingLocked
            Layout.fillWidth: true
            colors: dialog.colors
            prefix: "mailComposeCc"
            inputObjectName: "mailComposeCcInput"
            chipBase: "mailComposeCcChip"
            removeBase: "mailComposeCcRemove"
            labelText: qsTr("Cc")
            placeholder: qsTr("Name or email address")
            recipientRows: dialog.ccRows
            suggestionRows: dialog.suggestionDirectory
            usedKeys: dialog.usedKeys
            revision: dialog.recipientRevision
            onAddRequested: (rows) => dialog.addRecipients("cc", rows)
            onRemoveRequested: (email) => dialog.removeRecipientRow("cc", email)
        }
        NativeMailRecipientField {
            id: bccField
            objectName: "mailComposeBccField"
            visible: dialog.bccExpanded
            floatParent: Overlay.overlay
            enabled: !dialog.sendingLocked
            Layout.fillWidth: true
            colors: dialog.colors
            prefix: "mailComposeBcc"
            inputObjectName: "mailComposeBccInput"
            chipBase: "mailComposeBccChip"
            removeBase: "mailComposeBccRemove"
            labelText: qsTr("Bcc")
            placeholder: qsTr("Name or email address")
            recipientRows: dialog.bccRows
            suggestionRows: dialog.suggestionDirectory
            usedKeys: dialog.usedKeys
            revision: dialog.recipientRevision
            onAddRequested: (rows) => dialog.addRecipients("bcc", rows)
            onRemoveRequested: (email) => dialog.removeRecipientRow("bcc", email)
        }
        // From is a standard ComboBox with two-line rows (reference
        // mail-compose-fields.ui.tsx:65-77: Select bg faint, senders listed
        // with name plus email description).
        ComboBox {
            id: fromSelect
            objectName: "mailComposeFromSelect"
            visible: dialog.fromExpanded
            Layout.fillWidth: true
            Layout.preferredHeight: 40
            Accessible.name: qsTr("From")
            model: dialog.senderRows
            enabled: dialog.senderRows.length > 0
            property var currentRow: {
                dialog.recipientRevision
                return dialog.senderRows.find(row => row.id === dialog.senderAccountId)
                        ?? (dialog.senderRows.length > 0 ? dialog.senderRows[0] : null)
            }
            property string selectedText: currentRow === null ? ""
                    : (currentRow.name !== undefined && currentRow.name.length > 0
                       ? currentRow.name : String(currentRow.email))
            onActivated: (index) => {
                dialog.applySenderSelection(dialog.senderRows[index].id)
            }
            background: Rectangle {
                radius: 8
                color: dialog.colors["text-field-bg"]
            }
            contentItem: Text {
                text: fromSelect.selectedText
                color: dialog.colors["text-primary"]
                font.pixelSize: 14
                verticalAlignment: Text.AlignVCenter
                elide: Text.ElideRight
                rightPadding: 28
            }
            delegate: ItemDelegate {
                required property var modelData
                required property int index
                objectName: "mailComposeFromOption-" + index
                width: fromSelect.width
                contentItem: Column {
                    spacing: 0
                    Text {
                        text: modelData.name !== undefined && modelData.name.length > 0
                                ? modelData.name : modelData.email
                        textFormat: Text.PlainText
                        color: dialog.colors["text-primary"]
                        font.pixelSize: 14
                    }
                    Text {
                        visible: modelData.name !== undefined && modelData.name.length > 0
                        text: modelData.email
                        textFormat: Text.PlainText
                        color: dialog.colors["text-secondary"]
                        font.pixelSize: 12
                    }
                }
                onClicked: {
                    dialog.applySenderSelection(modelData.id)
                    fromSelect.popup.close()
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
        // Subject row with the trailing envelope toggles
        // (mail-compose-fields.ui.tsx:78-105 + mail-compose.css:107-128:
        // min-height 31, pb 12, border-b, 14/18 font, toggles Bcc/From/Cc).
        Item {
            objectName: "mailComposeSubjectRow"
            Layout.fillWidth: true
            Layout.preferredHeight: Math.max(31, subjectRow.implicitHeight) + 12
            RowLayout {
                id: subjectRow
                objectName: "mailComposeSubjectControls"
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                spacing: 12
                Text {
                    text: qsTr("Subject")
                    color: dialog.colors["text-muted"]
                    font.pixelSize: 14
                }
                NativeField {
                    id: subject
                    objectName: "mailComposeSubject"
                    enabled: !dialog.sendingLocked
                    colors: dialog.colors
                    Layout.fillWidth: true
                    Layout.minimumWidth: 80
                    implicitHeight: 31
                    topPadding: 5
                    bottomPadding: 5
                    font.pixelSize: 14
                    text: dialog.initialSubject
                    placeholderText: qsTr("Email subject")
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
                Button {
                    id: bccToggle
                    objectName: "mailComposeBccToggle"
                    text: qsTranslate("MailComposeEnvelope", "Bcc")
                    checkable: false
                    padding: 0
                    hoverEnabled: true
                    background: Rectangle { color: "transparent" }
                    contentItem: Text {
                        text: bccToggle.text
                        font.pixelSize: 14
                        color: bccToggle.hovered || dialog.bccExpanded
                                ? dialog.colors["text-primary"] : dialog.colors["text-muted"]
                    }
                    onClicked: dialog.toggleEnvelope("bcc")
                }
                Button {
                    id: fromToggle
                    objectName: "mailComposeFromToggle"
                    text: qsTr("From")
                    checkable: false
                    enabled: dialog.senderRows.length > 0
                    padding: 0
                    hoverEnabled: true
                    background: Rectangle { color: "transparent" }
                    contentItem: Text {
                        text: fromToggle.text
                        font.pixelSize: 14
                        opacity: fromToggle.enabled ? 1.0 : 0.72
                        color: fromToggle.hovered || dialog.fromExpanded
                                ? dialog.colors["text-primary"] : dialog.colors["text-muted"]
                    }
                    onClicked: dialog.toggleEnvelope("from")
                }
                Button {
                    id: ccToggle
                    objectName: "mailComposeCcToggle"
                    text: qsTr("Cc")
                    checkable: false
                    padding: 0
                    hoverEnabled: true
                    background: Rectangle { color: "transparent" }
                    contentItem: Text {
                        text: ccToggle.text
                        font.pixelSize: 14
                        color: ccToggle.hovered || dialog.ccExpanded
                                ? dialog.colors["text-primary"] : dialog.colors["text-muted"]
                    }
                    onClicked: dialog.toggleEnvelope("cc")
                }
            }
            Rectangle {
                anchors.bottom: parent.bottom
                width: parent.width
                height: 1
                color: dialog.colors["border-subtle"]
            }
        }
        // #1326 insert toolbar (reference mail-compose-toolbar.ui.tsx:104-183
        // @ad280b0): flex-wrap row of 24 px slots (mail-compose.css:135-145).
        // The reference uses gap 8 px rows / 12 px cols; Qt 6.10 Flow supports
        // only a uniform `spacing`, so 12 px is taken on both axes (rows touch
        // only when the toolbar wraps at extreme narrow widths - recorded
        // deviation in docs/NATIVE_DESKTOP_MAIL_COMPOSE_INSERT_TOOLS.md).
        // Disabled set: drive, calendar event and
        // signature are unavailable; schedule follows the reference
        // "disabled without handler" rule, and insert link joins it until the
        // link editor lands in #1328 (see the design doc).
        Flow {
            id: insertTools
            objectName: "mailComposeInsertTools"
            Layout.fillWidth: true
            spacing: 12
            Accessible.role: Accessible.Grouping
            Accessible.name: qsTr("Attachments and insert options")
            NativeIconButton {
                objectName: "mailComposeAttach"
                enabled: !dialog.sendingLocked
                asset: "attach.svg"
                help: qsTr("Attach files")
                glyphSize: 23
                width: 24
                height: 24
                cornerRadius: 4
                colors: dialog.colors
                onClicked: chooser.open()
            }
            NativeIconButton {
                objectName: "mailComposeInsertLink"
                asset: "composer-add-link.svg"
                help: qsTr("Insert link")
                glyphWidth: 18
                glyphHeight: 12
                width: 24
                height: 24
                cornerRadius: 4
                colors: dialog.colors
                // #1328: the link dialog landed; the reference
                // disabled-without-handler rule no longer applies here.
                onClicked: linkDialog.openFor()
            }
            NativeIconButton {
                objectName: "mailComposeDrive"
                asset: "composer-add-to-drive.svg"
                help: qsTr("Drive attachments unavailable")
                width: 24
                height: 24
                cornerRadius: 4
                colors: dialog.colors
                enabled: false
            }
            NativeIconButton {
                objectName: "mailComposeCalendarEvent"
                asset: "composer-calendar-add.svg"
                help: qsTr("Calendar event unavailable")
                width: 24
                height: 24
                cornerRadius: 4
                colors: dialog.colors
                enabled: false
            }
            NativeIconButton {
                id: emojiButton
                objectName: "mailComposeEmoji"
                asset: "sentiment_satisfied.svg"
                help: qsTr("Insert emoji")
                glyphSize: 18
                width: 24
                height: 24
                cornerRadius: 4
                colors: dialog.colors
                onClicked: emojiMenu.openFromTrigger(emojiButton)
            }
            NativeIconButton {
                id: mentionButton
                objectName: "mailComposeMention"
                asset: "at.svg"
                help: qsTr("Mention a contact")
                glyphSize: 24
                width: 24
                height: 24
                cornerRadius: 4
                colors: dialog.colors
                // Reference ToolbarMenu: disabled while the item list is empty.
                enabled: dialog.mentionContacts.length > 0
                onClicked: mentionMenu.openFromTrigger(mentionButton)
            }
            NativeIconButton {
                objectName: "mailComposeAttachImages"
                asset: "images.svg"
                help: qsTr("Attach images")
                glyphSize: 17
                width: 24
                height: 24
                cornerRadius: 4
                colors: dialog.colors
                onClicked: imageChooser.open()
            }
            NativeIconButton {
                objectName: "mailComposeSignature"
                asset: "pen.svg"
                help: qsTr("Signatures unavailable")
                glyphSize: 18
                width: 24
                height: 24
                cornerRadius: 4
                colors: dialog.colors
                enabled: false
            }
            NativeIconButton {
                objectName: "mailComposeSchedule"
                asset: "schedule.svg"
                help: qsTr("Schedule send")
                glyphSize: 21
                width: 24
                height: 24
                cornerRadius: 4
                colors: dialog.colors
                enabled: false // no scheduler handler yet (reference disables without one)
            }
        }
        ScrollView {
            id: fileList
            visible: dialog.attachmentRows.length > 0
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
                    model: dialog.attachmentRows
                    // #1358: the reference 56 px card (mail-compose.ui.tsx:
                    // 334-376 via docs/NATIVE_DESKTOP_MAIL_COMPOSE_ATTACHMENTS
                    // .md) driven by the store slot state: ready shows the
                    // size/contentType line, an upload carries the
                    // "Uploading..." detail, and a failed slot exposes Retry
                    // (file handle still readable) or "Choose the file again"
                    // (reference reselect branch) which routes the picker to
                    // that slot only.
                    delegate: Rectangle {
                        id: fileCard
                        required property var modelData
                        required property int index
                        Component.onCompleted: {
                            dialog.removeFocusWatchersLive += 1
                            const win = fileCard.Window.window
                            if (win) {
                                if (dialog.removeFocusCarrySlot === fileCard.modelData.id
                                    && dialog.attachmentFocusIsPassive(win, win.activeFocusItem)) {
                                    // The fall-through usually lands before this pass
                                    // (the old delegate is disposed first), so claim now.
                                    dialog.removeFocusCarrySlot = 0
                                    removeButton.forceActiveFocus()
                                }
                            }
                        }
                        Component.onDestruction: {
                            dialog.removeFocusWatchersLive -= 1
                        }
                        // #1579 round 2 (exo-review): the focus watch lives in a
                        // delegate-scoped Connections object instead of a
                        // closure connected in onCompleted, so it dies with the
                        // card and can never accumulate on the long-lived
                        // window across upload rebuilds.
                        Connections {
                            target: fileCard.Window.window
                            function onActiveFocusItemChanged() {
                                if (dialog.removeFocusCarrySlot !== fileCard.modelData.id)
                                    return
                                const win = fileCard.Window.window
                                if (!win || !win.visible) {
                                    dialog.removeFocusCarrySlot = 0
                                    return
                                }
                                if (dialog.attachmentFocusIsPassive(win, win.activeFocusItem)) {
                                    dialog.removeFocusCarrySlot = 0
                                    removeButton.forceActiveFocus()
                                    return
                                }
                                if (win.activeFocusItem !== removeButton)
                                    dialog.removeFocusCarrySlot = 0 // the user moved focus
                            }
                        }
                        objectName: "mailComposeAttachmentCard-" + fileCard.index
                        width: Math.min(244, fileRows.width)
                        height: 56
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
                                RowLayout {
                                    Layout.preferredHeight: 20
                                    spacing: 6
                                    Text {
                                        objectName: "mailComposeAttachmentSize-" + fileCard.index
                                        visible: fileCard.modelData.state === "ready"
                                        text: fileCard.modelData.displaySize ?? ""
                                        textFormat: Text.PlainText
                                        font.pixelSize: 11
                                        color: dialog.colors["text-secondary"]
                                    }
                                    Text {
                                        objectName: "mailComposeAttachmentType-" + fileCard.index
                                        visible: fileCard.modelData.state === "ready"
                                                 && String(fileCard.modelData.type ?? "").length > 0
                                        text: fileCard.modelData.type ?? ""
                                        textFormat: Text.PlainText
                                        font.pixelSize: 11
                                        color: dialog.colors["text-secondary"]
                                        elide: Text.ElideMiddle
                                    }
                                    Text {
                                        objectName: "mailComposeAttachmentState-" + fileCard.index
                                        visible: fileCard.modelData.state === "uploading"
                                        text: qsTr("Uploading...")
                                        textFormat: Text.PlainText
                                        font.pixelSize: 11
                                        color: dialog.colors["text-secondary"]
                                    }
                                    NativeButton {
                                        objectName: "mailComposeAttachmentRetry-" + fileCard.index
                                        visible: fileCard.modelData.state === "error"
                                                 && fileCard.modelData.pathReadable
                                        text: qsTr("Retry")
                                        font.pixelSize: 12
                                        verticalPadding: 2
                                        horizontalPadding: 8
                                        Layout.preferredHeight: 22
                                        colors: dialog.colors
                                        onClicked: mail.retryComposeAttachment(fileCard.modelData.id)
                                    }
                                    NativeButton {
                                        objectName: "mailComposeAttachmentReselect-" + fileCard.index
                                        visible: fileCard.modelData.state === "error"
                                                 && !fileCard.modelData.pathReadable
                                        text: qsTr("Choose the file again")
                                        font.pixelSize: 12
                                        verticalPadding: 2
                                        horizontalPadding: 8
                                        Layout.preferredHeight: 22
                                        colors: dialog.colors
                                        onClicked: {
                                            dialog.replaceSlotId = fileCard.modelData.id
                                            chooser.open()
                                        }
                                    }
                                }
                            }
                            NativeIconButton {
                                id: removeButton
                                objectName: "mailComposeRemove-" + fileCard.index
                                asset: "close.svg"
                                help: qsTr("Remove")
                                glyphSize: 16
                                colors: dialog.colors
                                enabled: !dialog.sendingLocked
                                onActiveFocusChanged: if (activeFocus)
                                    dialog.removeFocusCarrySlot = fileCard.modelData.id
                                onClicked: mail.removeComposeAttachment(fileCard.modelData.id)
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
        // #1327 format toolbar slice 2 (reference mail-compose-toolbar.ui.tsx:185-318
        // @ad280b0): the inline-format controls the ledger supports - size menu,
        // bold/italic/underline/strike toggles with selection-driven pressed
        // states, and the color menu. The block-format controls (style menu,
        // alignment, indent/outdent, lists, quote, code) land with the engine
        // block support in slice 3 of #1327. Reference gap is 7 px with a
        // space-between distribution at wide widths; Qt Quick has no Row with
        // both, so the row is left-aligned (deviation recorded in
        // docs/NATIVE_DESKTOP_MAIL_COMPOSE_EDITOR.md).
        Row {
            id: formatTools
            objectName: "mailComposeFormatTools"
            Layout.fillWidth: true
            Layout.bottomMargin: 8  // reference .mail-compose-editor margin-top: 8
            spacing: 7
            Accessible.role: Accessible.Grouping
            Accessible.name: qsTr("Text formatting")
            // Style trigger: glyph + caret (#1327 slice 3, reference
            // TextStyleIcon composer-format-size.svg + dropdown, min 44 px).
            ToolButton {
                id: textStyleButton
                objectName: "mailComposeTextStyle"
                Accessible.name: qsTr("Text style")
                enabled: !dialog.sendingLocked
                implicitWidth: Math.max(44, 10 + styleRow.implicitWidth)
                implicitHeight: 24
                padding: 0
                hoverEnabled: true
                contentItem: Row {
                    id: styleRow
                    anchors.centerIn: parent
                    spacing: 2
                    Image {
                        anchors.verticalCenter: parent.verticalCenter
                        width: 18
                        height: 18
                        source: "qrc:/workspace/icons-masked/composer-format-size.svg"
                        layer.enabled: true
                        layer.effect: MultiEffect {
                            colorization: 1.0
                            colorizationColor: textStyleButton.hovered || textStyleButton.down
                                ? dialog.colors["text-primary"] : dialog.colors["icon-base"]
                        }
                    }
                    Image {
                        anchors.verticalCenter: parent.verticalCenter
                        width: 16
                        height: 16
                        source: "qrc:/workspace/icons-masked/composer-arrow-drop-down.svg"
                        layer.enabled: true
                        layer.effect: MultiEffect {
                            colorization: 1.0
                            colorizationColor: textStyleButton.hovered || textStyleButton.down
                                ? dialog.colors["text-primary"] : dialog.colors["icon-base"]
                        }
                    }
                }
                background: Rectangle {
                    radius: 4
                    color: textStyleButton.pressed || textStyleButton.hovered
                        ? dialog.colors["card-bg-active"] : "transparent"
                }
                onClicked: textStyleMenu.openFromTrigger(textStyleButton)
            }
            // Size trigger: caption + caret, min 44 px wide per the
            // `.mail-compose-format-scroll > button[aria-haspopup=menu]` rule.
            ToolButton {
                id: fontSizeButton
                objectName: "mailComposeFontSize"
                Accessible.name: qsTr("Font size")
                enabled: !dialog.sendingLocked
                implicitWidth: Math.max(44, 10 + fontSizeRow.implicitWidth)
                implicitHeight: 24
                padding: 0
                hoverEnabled: true
                contentItem: Row {
                    id: fontSizeRow
                    anchors.centerIn: parent
                    spacing: 2
                    Text {
                        id: sizeCaption
                        objectName: "mailComposeFontSizeCaption"
                        anchors.verticalCenter: parent.verticalCenter
                        text: dialog.sizeMenuValue
                        font.pixelSize: 13
                        color: fontSizeButton.hovered || fontSizeButton.down
                            ? dialog.colors["text-primary"] : dialog.colors["icon-base"]
                    }
                    Image {
                        anchors.verticalCenter: parent.verticalCenter
                        width: 16
                        height: 16
                        source: "qrc:/workspace/icons-masked/composer-arrow-drop-down.svg"
                        layer.enabled: true
                        layer.effect: MultiEffect {
                            colorization: 1.0
                            colorizationColor: fontSizeButton.hovered || fontSizeButton.down
                                ? dialog.colors["text-primary"] : dialog.colors["icon-base"]
                        }
                    }
                }
                background: Rectangle {
                    radius: 4
                    color: fontSizeButton.pressed || fontSizeButton.hovered
                        ? dialog.colors["card-bg-active"] : "transparent"
                }
                onClicked: fontSizeMenu.openFromTrigger(fontSizeButton)
            }
            NativeIconButton {
                objectName: "mailComposeBold"
                colors: dialog.colors
                asset: "composer-format-bold.svg"
                help: qsTr("Bold")
                enabled: !dialog.sendingLocked
                glyphWidth: 10
                glyphHeight: 14
                width: 24
                height: 24
                cornerRadius: 4
                selected: composeEditor.boldActive
                iconColor: composeEditor.boldActive
                    ? dialog.colors["text-primary"] : dialog.colors["icon-base"]
                onClicked: {
                    const r = dialog.formatSelection()
                    composeEditor.toggle("bold", r[0], r[1])
                }
            }
            NativeIconButton {
                objectName: "mailComposeItalic"
                colors: dialog.colors
                asset: "composer-format-italic.svg"
                help: qsTr("Italic")
                enabled: !dialog.sendingLocked
                glyphWidth: 12
                glyphHeight: 13
                width: 24
                height: 24
                cornerRadius: 4
                selected: composeEditor.italicActive
                iconColor: composeEditor.italicActive
                    ? dialog.colors["text-primary"] : dialog.colors["icon-base"]
                onClicked: {
                    const r = dialog.formatSelection()
                    composeEditor.toggle("italic", r[0], r[1])
                }
            }
            NativeIconButton {
                objectName: "mailComposeUnderline"
                colors: dialog.colors
                asset: "composer-format-underlined.svg"
                help: qsTr("Underline")
                enabled: !dialog.sendingLocked
                width: 24
                height: 24
                cornerRadius: 4
                selected: composeEditor.underlineActive
                iconColor: composeEditor.underlineActive
                    ? dialog.colors["text-primary"] : dialog.colors["icon-base"]
                onClicked: {
                    const r = dialog.formatSelection()
                    composeEditor.toggle("underline", r[0], r[1])
                }
            }
            NativeIconButton {
                objectName: "mailComposeStrike"
                colors: dialog.colors
                asset: "composer-strikethrough.svg"
                help: qsTr("Strikethrough")
                enabled: !dialog.sendingLocked
                glyphWidth: 19
                glyphHeight: 15
                width: 24
                height: 24
                cornerRadius: 4
                selected: composeEditor.strikeThroughActive
                iconColor: composeEditor.strikeThroughActive
                    ? dialog.colors["text-primary"] : dialog.colors["icon-base"]
                onClicked: {
                    const r = dialog.formatSelection()
                    composeEditor.toggle("strikeThrough", r[0], r[1])
                }
            }
            // Color trigger: glyph + caret, same 44 px min as the size one.
            ToolButton {
                id: textColorButton
                objectName: "mailComposeTextColor"
                Accessible.name: qsTr("Text color")
                enabled: !dialog.sendingLocked
                implicitWidth: Math.max(44, 10 + colorRow.implicitWidth)
                implicitHeight: 24
                padding: 0
                hoverEnabled: true
                contentItem: Row {
                    id: colorRow
                    anchors.centerIn: parent
                    spacing: 2
                    Image {
                        anchors.verticalCenter: parent.verticalCenter
                        width: 18
                        height: 18
                        source: "qrc:/workspace/icons-masked/composer-format-color.svg"
                        layer.enabled: true
                        layer.effect: MultiEffect {
                            colorization: 1.0
                            colorizationColor: textColorButton.hovered || textColorButton.down
                                ? dialog.colors["text-primary"] : dialog.colors["icon-base"]
                        }
                    }
                    Image {
                        anchors.verticalCenter: parent.verticalCenter
                        width: 16
                        height: 16
                        source: "qrc:/workspace/icons-masked/composer-arrow-drop-down.svg"
                        layer.enabled: true
                        layer.effect: MultiEffect {
                            colorization: 1.0
                            colorizationColor: textColorButton.hovered || textColorButton.down
                                ? dialog.colors["text-primary"] : dialog.colors["icon-base"]
                        }
                    }
                }
                background: Rectangle {
                    radius: 4
                    color: textColorButton.pressed || textColorButton.hovered
                        ? dialog.colors["card-bg-active"] : "transparent"
                }
                onClicked: textColorMenu.openFromTrigger(textColorButton)
            }
            // #1327 slice 3 block-format controls (reference order after the
            // color menu: separator, alignment, outdent/indent, lists,
            // separator, quote, code - mail-compose-toolbar.ui.tsx:262-317).
            Rectangle {
                objectName: "mailComposeFormatSeparator1"
                width: 1
                height: 24
                color: dialog.colors["border-subtle"]
            }
            ToolButton {
                id: alignmentButton
                objectName: "mailComposeAlignment"
                Accessible.name: qsTr("Text alignment")
                enabled: !dialog.sendingLocked
                implicitWidth: Math.max(44, 10 + alignRow.implicitWidth)
                implicitHeight: 24
                padding: 0
                hoverEnabled: true
                contentItem: Row {
                    id: alignRow
                    anchors.centerIn: parent
                    spacing: 2
                    Image {
                        anchors.verticalCenter: parent.verticalCenter
                        width: 18
                        height: 18
                        source: "qrc:/workspace/icons-masked/composer-format-align-center.svg"
                        layer.enabled: true
                        layer.effect: MultiEffect {
                            colorization: 1.0
                            colorizationColor: alignmentButton.hovered || alignmentButton.down
                                ? dialog.colors["text-primary"] : dialog.colors["icon-base"]
                        }
                    }
                    Image {
                        anchors.verticalCenter: parent.verticalCenter
                        width: 16
                        height: 16
                        source: "qrc:/workspace/icons-masked/composer-arrow-drop-down.svg"
                        layer.enabled: true
                        layer.effect: MultiEffect {
                            colorization: 1.0
                            colorizationColor: alignmentButton.hovered || alignmentButton.down
                                ? dialog.colors["text-primary"] : dialog.colors["icon-base"]
                        }
                    }
                }
                background: Rectangle {
                    radius: 4
                    color: alignmentButton.pressed || alignmentButton.hovered
                        ? dialog.colors["card-bg-active"] : "transparent"
                }
                onClicked: alignmentMenu.openFromTrigger(alignmentButton)
            }
            NativeIconButton {
                objectName: "mailComposeOutdent"
                colors: dialog.colors
                asset: "composer-format-indent-decrease.svg"
                help: qsTr("Decrease indent")
                enabled: !dialog.sendingLocked
                width: 24
                height: 24
                cornerRadius: 4
                onClicked: {
                    const r = dialog.formatSelection()
                    composeEditor.outdentBlocks(r[0], r[1])
                }
            }
            NativeIconButton {
                objectName: "mailComposeIndent"
                colors: dialog.colors
                asset: "composer-format-indent-increase.svg"
                help: qsTr("Increase indent")
                enabled: !dialog.sendingLocked
                width: 24
                height: 24
                cornerRadius: 4
                onClicked: {
                    const r = dialog.formatSelection()
                    composeEditor.indentBlocks(r[0], r[1])
                }
            }
            NativeIconButton {
                objectName: "mailComposeNumberedList"
                colors: dialog.colors
                asset: "composer-list-numbered.svg"
                help: qsTr("Numbered list")
                enabled: !dialog.sendingLocked
                glyphWidth: 16
                glyphHeight: 18
                width: 24
                height: 24
                cornerRadius: 4
                onClicked: {
                    const r = dialog.formatSelection()
                    composeEditor.toggleList(1, r[0], r[1])
                }
            }
            NativeIconButton {
                objectName: "mailComposeBulletedList"
                colors: dialog.colors
                asset: "composer-list-bulleted.svg"
                help: qsTr("Bulleted list")
                enabled: !dialog.sendingLocked
                glyphWidth: 16
                glyphHeight: 15
                width: 24
                height: 24
                cornerRadius: 4
                onClicked: {
                    const r = dialog.formatSelection()
                    composeEditor.toggleList(2, r[0], r[1])
                }
            }
            Rectangle {
                objectName: "mailComposeFormatSeparator2"
                width: 1
                height: 24
                color: dialog.colors["border-subtle"]
            }
            NativeIconButton {
                objectName: "mailComposeQuote"
                colors: dialog.colors
                asset: "composer-chat-dashed.svg"
                help: qsTr("Quote")
                enabled: !dialog.sendingLocked
                glyphWidth: 18
                glyphHeight: 16
                width: 24
                height: 24
                cornerRadius: 4
                onClicked: {
                    const r = dialog.formatSelection()
                    composeEditor.toggleBlockKind(1, r[0], r[1])
                }
            }
            NativeIconButton {
                objectName: "mailComposeCodeBlock"
                colors: dialog.colors
                asset: "composer-frame-source.svg"
                help: qsTr("Code block")
                enabled: !dialog.sendingLocked
                glyphWidth: 16
                glyphHeight: 16
                width: 24
                height: 24
                cornerRadius: 4
                onClicked: {
                    const r = dialog.formatSelection()
                    composeEditor.toggleBlockKind(2, r[0], r[1])
                }
            }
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
                    objectName: "mailComposeEditor"
                    Component.onCompleted: {
                        attach(body.textDocument)
                        // Seed unconditionally, not only
                        // when an html part exists - a plain-text draft must
                        // arm the serialized-body baseline too, or the
                        // dirty check reads the untouched editor as changed.
                        seedFromInitialHtml()
                    }
                    // #1374 restore contract (reference fieldsFromMailDraft
                    // prefers the html part, mail-draft-sync.lib.ts:152): the
                    // plain text lands in the editor and the parsed
                    // formatting re-arms the ledger. An empty html rebinds the
                    // plain seed and drops stale spans on draft switches.
                    function seedFromInitialHtml() {
                        // Arm the sender
                        // baseline with every (re-)seed, like the subject and
                        // body baselines.
                        dialog.senderBaseline = dialog.senderAccountId
                        if (!dialog.initialBodyHtml.length) {
                            body.text = Qt.binding(function () { return dialog.initialBody })
                            composeEditor.loadSpans([])
                            composeEditor.loadBlocks([])
                            dialog.contentTruncated = false
                            dialog.bodyBaseline = dialog.initialBody
                            dialog.subjectBaseline = subject.text
                            dialog.baselineBodyHtml = composeEditor.toHtml()
                            return
                        }
                        const parsed = composeEditor.parseHtml(dialog.initialBodyHtml)
                        body.text = parsed.text
                        composeEditor.loadSpans(parsed.spans)
                        composeEditor.loadBlocks(parsed.blocks ?? [])
                        dialog.contentTruncated = parsed.truncated === true
                        dialog.bodyBaseline = parsed.text
                        dialog.subjectBaseline = subject.text
                        dialog.baselineBodyHtml = composeEditor.toHtml()
                    }
                }
                Connections {
                    target: dialog
                    function onInitialBodyHtmlChanged() { composeEditor.seedFromInitialHtml() }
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
                // The selection is also mirrored onto the editor so the toolbar
                // pressed states (reference activeCommands) answer from the
                // live range without every binding re-passing it.
                onCursorPositionChanged: {
                    composeEditor.setCaret(body.cursorPosition)
                    composeEditor.setSelection(selectionStart, selectionEnd)
                }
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
                onSelectionStartChanged: {
                    rememberSelection()
                    composeEditor.setSelection(selectionStart, selectionEnd)
                }
                onSelectionEndChanged: {
                    rememberSelection()
                    composeEditor.setSelection(selectionStart, selectionEnd)
                }
                onActiveFocusChanged: {
                    if (activeFocus && rememberedEnd > rememberedStart
                            && (selectionStart !== rememberedStart
                                || selectionEnd !== rememberedEnd))
                        select(rememberedStart, rememberedEnd)
                }
            }
        }
        // #1258: draft conflict notice (reference mail-compose.ui.tsx:400-427
        // @ad280b0): status line, collapsed server-copy disclosure (subject +
        // body clamped to three lines like line-clamp-3) and two neutral
        // resolution buttons, shown while the server copy of the composer's
        // saved draft diverges (mail.compose.draftConflict).
        ColumnLayout {
            id: conflictPanel
            Layout.fillWidth: true
            spacing: 8
            property var conflict: dialog.mail.draftConflict
            // #1359: the notice belongs to the composer editing the conflicting
            // draft; a new message or another draft never shows it.
            visible: conflict !== undefined && conflict.uuid !== undefined
                     && String(conflict.uuid) === dialog.draftUuid
            Text {
                objectName: "mailComposeDraftConflictNotice"
                Layout.fillWidth: true
                text: qsTr("This draft was edited in another client.")
                wrapMode: Text.WordWrap
                font.pixelSize: 14
                color: dialog.colors["text-primary"]
            }
            ColumnLayout {
                id: serverDraftDisclosure
                Layout.fillWidth: true
                spacing: 4
                property bool expanded: false
                Text {
                    objectName: "mailComposeServerDraftSummary"
                    text: qsTr("Version on the server")
                    font.pixelSize: 14
                    color: dialog.colors["text-secondary"]
                    Accessible.role: Accessible.Button
                    Accessible.name: text
                    Accessible.onPressAction: serverDraftToggle.toggle()
                    MouseArea {
                        id: serverDraftToggle
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: serverDraftDisclosure.expanded = !serverDraftDisclosure.expanded
                    }
                }
                Text {
                    objectName: "mailComposeServerDraftSubject"
                    Layout.fillWidth: true
                    visible: serverDraftDisclosure.expanded
                    text: String(conflictPanel.conflict.subject ?? "")
                    font.pixelSize: 14
                    color: dialog.colors["text-secondary"]
                }
                Text {
                    objectName: "mailComposeServerDraftBody"
                    Layout.fillWidth: true
                    visible: serverDraftDisclosure.expanded
                    text: String(conflictPanel.conflict.body ?? "")
                    font.pixelSize: 14
                    color: dialog.colors["text-secondary"]
                    wrapMode: Text.WordWrap
                    maximumLineCount: 3
                    elide: Text.ElideRight
                }
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                NativeButton {
                    objectName: "mailComposeKeepLocalDraft"
                    colors: dialog.colors
                    text: qsTr("Keep my version")
                    enabled: !dialog.sendingText && !dialog.mail.draftBusy
                    onClicked: dialog.mail.resolveDraftConflict(dialog.draftUuid, false)
                }
                NativeButton {
                    objectName: "mailComposeUseServerDraft"
                    colors: dialog.colors
                    text: qsTr("Use the server version")
                    enabled: !dialog.sendingText && !dialog.mail.draftBusy
                    onClicked: dialog.mail.resolveDraftConflict(dialog.draftUuid, true)
                }
                Item {
                    Layout.fillWidth: true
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
                    && dialog.attachmentRows.length === 0 && !dialog.mail.draftBusy
                colors: dialog.colors
                text: dialog.sendLabel
                Accessible.description: unsupported.text
                onClicked: dialog.sendText()
            }
            // #1328 Send split chevron (reference .mail-compose-send-menu,
            // mail-compose.ui.tsx:422-475 @ad280b0): width 44, min-height 40,
            // aria-label Send options; disabled while scheduleAllowed is
            // false - dormant until the schedule wire round lands.
            NativeIconButton {
                id: sendMenuButton
                objectName: "mailComposeSendMenu"
                asset: "chevron-down.svg"
                glyphSize: 15
                width: 44
                height: 40
                // RowLayout ignores explicit width/height (#879 family): the
                // reference 44x40 hit box must ride the layout hints.
                Layout.preferredWidth: 44
                Layout.preferredHeight: 40
                cornerRadius: 6
                colors: dialog.colors
                enabled: dialog.scheduleAllowed
                help: qsTr("Send options")
                onClicked: sendOptionsMenu.openFromTrigger(sendMenuButton)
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
            // #1328 footer discard trigger (reference trash button,
            // aria-label mail.compose.discard); danger-only delete lives in
            // the confirm dialog.
            NativeIconButton {
                objectName: "mailComposeDiscard"
                asset: "delete.svg"
                glyphSize: 18
                width: 32
                height: 32
                cornerRadius: 6
                colors: dialog.colors
                enabled: !dialog.sendingLocked
                help: qsTr("Delete draft")
                onClicked: discardDialog.open()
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

        // #1328 link dialog (reference MailComposeLinkDialog @ad280b0):
        // max-w-md 448 px centered; field label + input h-40 rounded-8 px-12
        // text-14; invalid state text-12 danger with focus returned to the
        // input; any keystroke clears it; Insert disabled while blank; Enter
        // submits (mail-compose-dialogs.ui.tsx:22-80).
        Dialog {
            id: linkDialog
            objectName: "mailComposeLinkDialog"
            parent: Overlay.overlay
            anchors.centerIn: parent
            width: Math.min(448, parent ? parent.width - 32 : 448)
            // Explicit content height keeps the wrapping error label out of
            // the popup implicitHeight cycle (Qt binding-loop guard).
            contentHeight: 84 + (linkError.visible ? 20 : 0)
            modal: true
            focus: true
            closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
            title: qsTr("Insert link")
            function openFor() {
                linkInput.text = ""
                linkError.text = ""
                open()
                linkInput.forceActiveFocus()
            }
            function submit() {
                const url = dialog.validatedLink(linkInput.text)
                if (url.length === 0) {
                    linkError.text = qsTr("Enter a valid web or email link.")
                    linkInput.forceActiveFocus()
                    return
                }
                dialog.insertLinkAtSelection(url)
                close()
            }
            contentItem: ColumnLayout {
                spacing: 8
                Label {
                    text: qsTr("Link address")
                    color: dialog.colors["text-secondary"]
                    font.pixelSize: 14
                }
                TextField {
                    id: linkInput
                    objectName: "mailComposeLinkInput"
                    Layout.fillWidth: true
                    Layout.preferredHeight: 40
                    text: ""
                    Accessible.name: qsTr("Link address")
                    color: dialog.colors["text-primary"]
                    placeholderTextColor: dialog.colors["text-secondary"]
                    font.pixelSize: 14
                    leftPadding: 12
                    rightPadding: 12
                    background: Rectangle {
                        radius: 8
                        color: dialog.colors["text-field-bg"]
                        border.width: linkInput.activeFocus ? 2 : 1
                        border.color: linkInput.activeFocus
                                ? dialog.colors.accent : dialog.colors["border-subtle"]
                    }
                    // A keystroke clears the invalid state (reference
                    // invalidLink reset on change).
                    onTextChanged: linkError.text = ""
                    onAccepted: linkDialog.submit()
                    // House per-stop focus ring (#1136 pattern: Qt 6.10 does
                    // not propagate Tab out of a focused Control to the popup).
                    Keys.onTabPressed: linkCancel.forceActiveFocus()
                }
                Label {
                    id: linkError
                    objectName: "mailComposeLinkError"
                    visible: text.length > 0
                    text: ""
                    color: dialog.colors.danger
                    font.pixelSize: 12
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
            }
            footer: RowLayout {
                Item {
                    Layout.fillWidth: true
                    Layout.preferredWidth: 0
                }
                NativeButton {
                    id: linkCancel
                    objectName: "mailComposeLinkCancel"
                    text: qsTr("Cancel")
                    colors: dialog.colors
                    onClicked: linkDialog.close()
                    Keys.onTabPressed: linkInsert.enabled
                            ? linkInsert.forceActiveFocus() : linkInput.forceActiveFocus()
                    Keys.onBacktabPressed: linkInput.forceActiveFocus()
                }
                NativeButton {
                    id: linkInsert
                    objectName: "mailComposeLinkInsert"
                    text: qsTr("Insert")
                    primary: true
                    colors: dialog.colors
                    enabled: linkInput.text.trim().length > 0
                    onClicked: linkDialog.submit()
                    Keys.onTabPressed: linkInput.forceActiveFocus()
                    Keys.onBacktabPressed: linkCancel.forceActiveFocus()
                }
            }
        }

        // #1328 discard confirm (reference MailComposeDiscardDialog: max-w-sm
        // 384 px, ghost Cancel + danger Delete; danger-only delete clears the
        // compose state and closes, Cancel closes only).
        Dialog {
            id: discardDialog
            objectName: "mailComposeDiscardDialog"
            parent: Overlay.overlay
            anchors.centerIn: parent
            width: Math.min(384, parent ? parent.width - 32 : 384)
            // See the link dialog note: pinned content height breaks the
            // wrap-driven implicitHeight binding loop.
            contentHeight: 40
            modal: true
            focus: true
            closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
            title: qsTr("Delete draft")
            contentItem: Label {
                text: qsTr("The text and attachments in this draft will be removed.")
                wrapMode: Text.WordWrap
                color: dialog.colors["text-secondary"]
                font.pixelSize: 14
            }
            footer: RowLayout {
                Item {
                    Layout.fillWidth: true
                    Layout.preferredWidth: 0
                }
                NativeButton {
                    id: discardCancel
                    objectName: "mailComposeDiscardCancel"
                    text: qsTr("Cancel")
                    colors: dialog.colors
                    onClicked: discardDialog.close()
                    Keys.onTabPressed: discardDelete.forceActiveFocus()
                    Keys.onBacktabPressed: discardDelete.forceActiveFocus()
                }
                Button {
                    id: discardDelete
                    objectName: "mailComposeDiscardDelete"
                    text: qsTr("Delete")
                    padding: 8
                    implicitHeight: 40
                    hoverEnabled: true
                    onClicked: {
                        discardDialog.close()
                        dialog.discardCompose()
                    }
                    contentItem: Text {
                        text: discardDelete.text
                        textFormat: Text.PlainText
                        color: dialog.colors["on-accent"]
                        font: discardDelete.font
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                        opacity: discardDelete.enabled ? 1 : 0.5
                    }
                    background: Rectangle {
                        radius: 10
                        color: dialog.colors.danger
                        opacity: discardDelete.enabled ? (discardDelete.down ? 0.8 : 1) : 0.5
                        border.width: discardDelete.visualFocus ? 2 : 0
                        border.color: dialog.colors["on-accent"]
                    }
                    Keys.onTabPressed: discardCancel.forceActiveFocus()
                    Keys.onBacktabPressed: discardCancel.forceActiveFocus()
                }
            }
        }

        // #1328 schedule dialog (reference MailComposeScheduleDialog
        // @ad280b0 + mail-compose.ui.tsx:165-172): max-w-sm 384 px; the
        // DateTimePicker minimum is the next whole minute computed when the
        // dialog opens; submit needs a selection and a future instant. The
        // date grid mirrors the house mini-calendar (chat schedule picker
        // pattern) and the time part is the hour/minute spin pair. Confirm
        // records the instant on the dormant scheduledAtMs sink (design doc:
        // the scheduler wire round consumes it later).
        Dialog {
            id: scheduleDialog
            objectName: "mailComposeScheduleDialog"
            parent: Overlay.overlay
            anchors.centerIn: parent
            width: Math.min(384, parent ? parent.width - 32 : 384)
            modal: true
            focus: true
            closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
            title: qsTr("Schedule send")
            // Pinned height (see the link dialog note): keep the wrap-driven
            // implicitHeight cycle out of the popup. The reference
            // description line (mail.compose.scheduleDescription) is a
            // content header here: Qt 6.10 Dialog has no description
            // property (recorded deviation).
            readonly property int gridRows: Math.ceil(cells.length / 7)
            contentHeight: 140 + gridRows * 30
            // Test seam: a frozen clock pins the whole-minute floor exactly
            // (dormancy contract in the design doc).
            property real nowMsForTest: 0
            property real tickClock: 0
            readonly property real nowMs: nowMsForTest > 0 ? nowMsForTest : tickClock
            readonly property var cells: {
                const first = new Date(month.getFullYear(), month.getMonth(), 1);
                const count = new Date(month.getFullYear(), month.getMonth() + 1, 0).getDate();
                const offset = (first.getDay() - Qt.locale().firstDayOfWeek + 7) % 7;
                return Array.from({length: offset + count}, (_, i) => i < offset ? 0 : i - offset + 1);
            }
            property date month: new Date()
            property real minInstantMs: 0
            property real minDayStartMs: 0
            property bool hasSelection: false
            property real selectedMs: 0
            property int selYear: 0
            property int selMonth: 0
            property int selDay: 0
            property int committedHour: 0
            property int committedMinute: 0
            function freshNow() {
                return nowMsForTest > 0 ? nowMsForTest : Date.now()
            }
            function dayStartMs(ms) {
                const d = new Date(ms)
                return new Date(d.getFullYear(), d.getMonth(), d.getDate()).getTime()
            }
            // Reference showPanel("schedule"): min = floor(now/60s)*60s + 60s.
            function openFor() {
                const now = freshNow()
                minInstantMs = Math.floor(now / 60000) * 60000 + 60000
                minDayStartMs = dayStartMs(minInstantMs)
                const floor = new Date(minInstantMs)
                month = new Date(floor.getFullYear(), floor.getMonth(), 1)
                hasSelection = false
                selectedMs = 0
                selYear = 0
                selMonth = 0
                selDay = 0
                hours.value = floor.getHours()
                minutes.value = floor.getMinutes()
                committedHour = floor.getHours()
                committedMinute = floor.getMinutes()
                open()
            }
            // Reference dayValue: merge the picked day with the current time,
            // clamp onto the floor, and drop wall times the local day skipped.
            function selectDay(day) {
                const merged = new Date(month.getFullYear(), month.getMonth(), day,
                                        hours.value, minutes.value, 0, 0)
                let ms = merged.getTime()
                if (ms < minInstantMs)
                    ms = minInstantMs
                const check = new Date(ms)
                if (check.getFullYear() !== month.getFullYear()
                        || check.getMonth() !== month.getMonth()
                        || check.getDate() !== day)
                    return
                hours.value = check.getHours()
                minutes.value = check.getMinutes()
                committedHour = check.getHours()
                committedMinute = check.getMinutes()
                selYear = month.getFullYear()
                selMonth = month.getMonth()
                selDay = day
                hasSelection = true
                selectedMs = ms
            }
            // The reference DateTimePicker ignores out-of-range time edits;
            // the native spins snap back to the committed instant instead.
            function commitTime() {
                if (!hasSelection)
                    return
                const merged = new Date(selYear, selMonth, selDay,
                                        hours.value, minutes.value, 0, 0)
                const ms = merged.getTime()
                if (ms < minInstantMs || merged.getHours() !== hours.value
                        || merged.getMinutes() !== minutes.value) {
                    if (hours.value !== committedHour)
                        hours.value = committedHour
                    if (minutes.value !== committedMinute)
                        minutes.value = committedMinute
                    return
                }
                committedHour = hours.value
                committedMinute = minutes.value
                selectedMs = ms
            }
            contentItem: ColumnLayout {
                spacing: 6
                Label {
                    text: qsTr("Choose the local date and time.")
                    wrapMode: Text.WordWrap
                    color: dialog.colors["text-secondary"]
                    font.pixelSize: 14
                    Layout.fillWidth: true
                }
                RowLayout {
                    Layout.fillWidth: true
                    ToolButton {
                        text: "‹"
                        Accessible.name: qsTr("Previous month")
                        onClicked: scheduleDialog.month = new Date(
                            scheduleDialog.month.getFullYear(),
                            scheduleDialog.month.getMonth() - 1, 1)
                    }
                    Label {
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        color: dialog.colors["text-primary"]
                        font.pixelSize: 14
                        text: Qt.locale().toString(scheduleDialog.month, "MMMM yyyy")
                    }
                    ToolButton {
                        text: "›"
                        Accessible.name: qsTr("Next month")
                        onClicked: scheduleDialog.month = new Date(
                            scheduleDialog.month.getFullYear(),
                            scheduleDialog.month.getMonth() + 1, 1)
                    }
                }
                GridLayout {
                    Layout.fillWidth: true
                    columns: 7
                    rowSpacing: 0
                    columnSpacing: 1
                    Repeater {
                        model: 7
                        delegate: Label {
                            required property int index
                            Layout.fillWidth: true
                            horizontalAlignment: Text.AlignHCenter
                            color: dialog.colors["text-secondary"]
                            font.pixelSize: 12
                            text: Qt.locale().dayName(
                                (Qt.locale().firstDayOfWeek + index) % 7, Locale.ShortFormat)
                        }
                    }
                    Repeater {
                        model: scheduleDialog.cells
                        delegate: ToolButton {
                            required property int modelData
                            objectName: modelData ? "mailComposeScheduleDay-" + modelData : ""
                            Layout.fillWidth: true
                            implicitHeight: 30
                            text: modelData ? String(modelData) : ""
                            enabled: modelData > 0
                                && new Date(scheduleDialog.month.getFullYear(),
                                            scheduleDialog.month.getMonth(),
                                            modelData).getTime() >= scheduleDialog.minDayStartMs
                            Accessible.ignored: !enabled
                            checked: scheduleDialog.hasSelection
                                && scheduleDialog.selYear === scheduleDialog.month.getFullYear()
                                && scheduleDialog.selMonth === scheduleDialog.month.getMonth()
                                && scheduleDialog.selDay === modelData
                            onClicked: scheduleDialog.selectDay(modelData)
                        }
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    SpinBox {
                        id: hours
                        objectName: "mailComposeScheduleHours"
                        Accessible.name: qsTr("Hours")
                        Layout.fillWidth: true
                        from: 0
                        to: 23
                        editable: true
                        enabled: scheduleDialog.hasSelection
                        onValueChanged: scheduleDialog.commitTime()
                    }
                    Label {
                        text: ":"
                        color: dialog.colors["text-primary"]
                    }
                    SpinBox {
                        id: minutes
                        objectName: "mailComposeScheduleMinutes"
                        Accessible.name: qsTr("Minutes")
                        Layout.fillWidth: true
                        from: 0
                        to: 59
                        editable: true
                        enabled: scheduleDialog.hasSelection
                        onValueChanged: scheduleDialog.commitTime()
                    }
                }
            }
            footer: RowLayout {
                Item {
                    Layout.fillWidth: true
                    Layout.preferredWidth: 0
                }
                NativeButton {
                    id: scheduleCancel
                    objectName: "mailComposeScheduleCancel"
                    text: qsTr("Cancel")
                    colors: dialog.colors
                    onClicked: scheduleDialog.close()
                }
                NativeButton {
                    id: scheduleSubmit
                    objectName: "mailComposeScheduleSubmit"
                    text: qsTr("Schedule send")
                    primary: true
                    colors: dialog.colors
                    enabled: scheduleDialog.hasSelection
                        && scheduleDialog.selectedMs > scheduleDialog.nowMs
                    onClicked: {
                        // Reference onSubmit re-checks date > now (@ad280b0).
                        if (!scheduleDialog.hasSelection
                                || scheduleDialog.selectedMs <= scheduleDialog.nowMs)
                            return
                        dialog.scheduledAtMs = scheduleDialog.selectedMs
                        scheduleDialog.close()
                    }
                }
            }
        }
        // Keeps the future-instant gate honest while the dialog is open
        // (the nowMsForTest seam overrides tickClock in tests).
        Timer {
            interval: 1000
            repeat: true
            running: scheduleDialog.visible
            triggeredOnStart: true
            onTriggered: scheduleDialog.tickClock = scheduleDialog.freshNow()
        }
    }
}
