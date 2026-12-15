pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.impl as ControlsImpl
import QtQuick.Effects
import QtQuick.Layouts

ScrollView {
    id: reader
    required property var colors
    property var message: null
    property string sampleNotice: ""
    readonly property string htmlBody: String(reader.message?.bodyHtml ?? "")
    // The HTML reader opens a bounded Chromium data URL. Leave headroom
    // even for percent-escaped multibyte input and keep the plain fallback.
    readonly property bool canRenderHtml: htmlBody.length > 0 && htmlBody.length <= 160 * 1024
    property int htmlRevision: 0
    // #1603: reader-owned view state per the reference useReaderBody hook
    // (mail-reader.ui.tsx:157-192) - reset whenever a different message or
    // body mounts, exactly where htmlRevision ticks.
    property bool plainViewRequested: false
    // #1603 contract update (reference 09a071d4): external images auto-load -
    // the reference removed its consent control and always allows the image
    // origins in the document CSP. The native equivalent is the SSRF-guarded
    // MailRemoteImages fetch, pumped automatically the moment the rendered
    // document reports its external references. The guarded dispatch fires
    // at most once per message; view-toggle round trips re-render from the
    // cached remote rasters without a second request.
    property bool externalFetchStarted: false
    function pumpExternalFetch() {
        if (reader.externalFetchStarted || !reader.message)
            return
        const body = htmlReader.item
        if (!body)
            return
        const urls = body.externalUrls
        if (!urls || urls.length === 0)
            return
        reader.externalFetchStarted = true
        reader.mail.loadRemoteImages(reader.message.uuid, urls)
    }
    // #1191: a folder refresh re-publishes the open message as a new DTO
    // (the store keeps the uuid, the page re-derives the row object on every
    // mailChanged). The reading position belongs to the open message, not to
    // the DTO write: reset only when the message identity or its body
    // actually changes, so a refresh with the same message keeps the place.
    property string openMessageUuid: ""
    property string openBodyText: ""
    property string openBodyHtml: ""
    required property var mail
    signal backRequested()
    signal editDraftRequested(var message)
    // #1242: the reference footer hands the response draft to the compose
    // surface (mail-reader.ui.tsx:257-282 + mail-drafts.model.ts:510-520).
    signal responseRequested(var draft)
    // #1240: reference anchors open in the external browser
    // (mail-reader.ui.tsx:122-128 target=_blank); NativeMailPage forwards
    // this to Qt.openUrlExternally.
    signal bodyLinkRequested(string url)
    // #1241: a card click forwards the reference download flow
    // (mail-reader-props.hook.ts:112-173) to the page, which owns the
    // controller transport that performs the metadata + download calls.
    signal attachmentDownloadRequested(var message, var attachment)
    // File uuids the controller marked unavailable (403/404 download results)
    // for the OPEN message, union semantics of the reference unavailable set
    // (mail-reader-props.hook.ts:150-160). The page republishes the controller
    // state here so card bindings refresh on the controller's changed signal.
    property var unavailableFileUuids: []
    // #1411: keyboard focus must reveal its link. When activeFocus lands on a
    // link proxy outside the viewport, scroll the minimum distance that puts
    // the proxy fully inside; an already-visible proxy keeps the offset (the
    // reference browser reveals focused anchors the same way). The focus ring
    // is drawn inside the proxy box, so the proxy rect covers the outline too.
    function revealInViewport(proxy) {
        const flick = contentItem
        if (!flick || flick.contentHeight <= availableHeight)
            return
        const origin = proxy.mapToItem(flick.contentItem, 0, 0)
        const viewTop = flick.contentY
        const viewBottom = viewTop + availableHeight
        if (origin.y + proxy.height > viewBottom)
            flick.contentY = Math.min(origin.y + proxy.height - availableHeight,
                                      flick.contentHeight - availableHeight)
        else if (origin.y < viewTop)
            flick.contentY = Math.max(0, origin.y)
    }
    clip: true
    contentWidth: availableWidth
    // The default auto-binding of the flick content size only covers a
    // SINGLE contentData child; the #1431 wheel band adds a second one, so
    // the size is published explicitly instead of silently staying unset.
    contentHeight: readerColumn.height
    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
    // #1431: wheel forwarded by the bodyWheelBand overlay (only ever armed
    // for documents with no internal scroll range, so nothing competes with
    // web scrolling here). Move the reader viewport over the clamped pane; the
    // ScrollView flick keeps its own bounds, this clamps deterministically
    // for the test's exact fold oracle.
    function forwardBodyWheel(angleDeltaY) {
        // The ScrollView's own flickable is the scrollable one: its
        // contentItem is only the viewport (contentHeight there is -1).
        const flick = reader.flickItem ?? reader.contentItem
        const max = Math.max(0, flick.contentHeight - flick.height)
        flick.contentY = Math.max(0, Math.min(max, flick.contentY - angleDeltaY))
    }
    onMessageChanged: {
        const uuid = message ? String(message.uuid ?? "") : ""
        // Compare the text and HTML bodies separately: any delimiter in a
        // joined key is also legal inside either body, so ("a" D "b", "c")
        // and ("a", "b" D "c") would alias and hide a real body swap.
        const bodyText = uuid.length === 0 ? "" : String(message.body ?? "")
        const bodyHtml = uuid.length === 0 ? "" : String(message.bodyHtml ?? "")
        if (uuid === openMessageUuid && bodyText === openBodyText
                && bodyHtml === openBodyHtml)
            return
        // Review round on 15c8c157 (finding 3): a folder refresh can
        // re-publish the open message with an updated plain part while the
        // identity and the HTML body stay byte-identical. Re-running the
        // reset in that case restarts the guarded pump, and
        // MailRemoteImages::start() retires the rasters the store already
        // holds - refetching every external URL a second time. The plain
        // view updates through the DTO binding, so a text-only write needs
        // no revision and no pump reset; the reset stays for identity or
        // HTML changes only.
        const htmlUnchanged = uuid === openMessageUuid && bodyHtml === openBodyHtml
        openMessageUuid = uuid
        openBodyText = bodyText
        openBodyHtml = bodyHtml
        if (htmlUnchanged)
            return
        ++htmlRevision
        // #1603: a fresh message mounts a fresh reader state in the reference;
        // the auto-load pump and view choice never carry across the swap.
        plainViewRequested = false
        externalFetchStarted = false
        if (contentItem)
            contentItem.contentY = 0
    }

    // #1240 helpers: reference paragraph split + rich-text link scan with
    // HTML escaping and pre-wrap newline preservation (richRun). The binding
    // reads reader.message directly so it re-evaluates on every switch.
    property var bodyParagraphs: reader.message !== null ? bodyParagraphList() : []
    function bodyParagraphList() {
        const body = String(reader.message.body ?? qsTr("Message body unavailable"))
        return body.split(/(\r?\n\r?\n)/).filter((_part, index) => index % 2 === 0)
    }

    // #1242: reference response math (mail-draft-response.lib.ts @ad280b0).
    // Reply targets the sender; reply-all folds the original recipients plus
    // cc in and dedupes; forward starts empty. The reference drops our own
    // mailbox address from the reply-all list before counting; the native DTO
    // carries no own-address yet, so the gate is computed on the raw DTO
    // lists - for any message where the reader is in to or cc that yields the
    // same verdict (deviation recorded in docs/mail-reader-response-footer.md).
    property var bodySelections: ({})
    function noteSelection(index, text) {
        const next = Object.assign({}, reader.bodySelections)
        const value = String(text ?? "")
        if (value === "")
            delete next[index]
        else
            next[index] = value
        reader.bodySelections = next
    }
    function responseRecipients(mode) {
        const sender = String(reader.message?.sender ?? "")
        if (mode === "forward")
            return []
        const to = [sender]
        if (mode === "replyAll") {
            for (const address of reader.message?.recipients ?? []) {
                const value = String(address).trim()
                if (value !== "" && !to.includes(value))
                    to.push(value)
            }
            for (const address of reader.message?.cc ?? []) {
                const value = String(address).trim()
                if (value !== "" && !to.includes(value))
                    to.push(value)
            }
        }
        return to
    }
    readonly property bool canReplyAll: {
        if (reader.message === null)
            return false
        const cc = reader.message.cc ?? []
        const to = reader.message.recipients ?? []
        return cc.length > 0 || to.length > 1
    }
    readonly property var responseModes: {
        const modes = ["reply", "replyAll", "forward"]
        return reader.canReplyAll ? modes : modes.filter(mode => mode !== "replyAll")
    }
    function responseLabel(mode) {
        if (mode === "replyAll")
            return qsTr("Reply to all")
        return mode === "forward" ? qsTr("Forward") : qsTr("Reply")
    }
    function responseSubject(mode) {
        const subject = String(reader.message?.subject ?? "")
        const prefix = mode === "forward" ? "Fwd:" : "Re:"
        // Qt's QML JS engine has no ES2019 trimEnd - strip with a regex.
        return subject.toLowerCase().startsWith(prefix.toLowerCase())
            ? subject : (prefix + " " + subject).replace(/\s+$/, "")
    }
    // Reference quote: the selection inside the body when non-empty, else the
    // full body (mail-reader.ui.tsx selectedQuote()). Qt 6.10 on this host
    // does not expose selectByMouse on the plain Text used by the body
    // delegates once any QtQuick submodule is imported alongside QtQuick, so
    // user selection cannot arm yet (tracked by the selectable-body sub-issue);
    // bodySelections is the test seam standing in for the DOM selection and
    // any live Text.selectedText is preferred when the delegates expose one.
    // Qt's composer is plain text, so the blockquote renders as "> " prefixed
    // lines instead of <blockquote> HTML (deviation recorded in the design doc).
    function responseQuote() {
        const live = []
        for (let index = 0; index < reader.bodyParagraphs.length; ++index) {
            const item = bodyRepeater.itemAt(index)
            const text = item ? String(item.selectedText ?? "") : ""
            if (text.trim() !== "")
                live.push(text)
        }
        let selection = live.join("\n").trim()
        if (selection === "") {
            const parts = []
            for (let index = 0; index < reader.bodyParagraphs.length; ++index) {
                const text = reader.bodySelections[index]
                if (text !== undefined)
                    parts.push(text)
            }
            selection = parts.join("\n").trim()
        }
        const source = selection !== "" ? selection
            : String(reader.message?.body ?? "").trim()
        if (source === "")
            return ""
        return "\n\n" + source.split(/\r?\n/).map(line => "> " + line).join("\n")
    }
    function respond(mode) {
        reader.responseRequested({
            "uuid": "",
            "recipients": reader.responseRecipients(mode),
            "subject": reader.responseSubject(mode),
            "body": reader.responseQuote()
        })
    }
    function richRun(text, atLineEnd) {
        const escaped = text.replace(/&/g, "&amp;").replace(/</g, "&lt;")
            .replace(/>/g, "&gt;").replace(/\r\n|\r|\n/g, "<br/>")
        // pre-wrap (mail-reader.css:129-139): Qt rich text collapses HTML
        // whitespace, so a multi-space run is pinned as no-break spaces -
        // but its LAST space stays a real space, keeping the wrap
        // opportunity at the word boundary that pre-wrap also offers
        // (fix round 2: an all-nbsp run glued the paragraph into one
        // unbreakable span that only wrapped mid-word).
        // Fix round 3 (#1261 finding 4795409328): a run that ENDS a line or
        // the paragraph was written as (n-1) nbsp + a final collapsible
        // space, and the layout discards that trailing space at line end.
        // Line-final runs lead with the real space instead - the wrap
        // opportunity moves before the run (an oversized run still wraps),
        // and the nbsp tail is never strippable. Mid-paragraph runs keep
        // the round-2 shape.
        // Fix round 4 (#1260 findings 1+2): a single linear pass decides
        // every run from the character that follows it in the FULL
        // paragraph: the run is line-final only before a real <br/> or at
        // the true paragraph end (atLineEnd, true only for richParagraph's
        // final slice, so a run adjacent to a link stays mid-paragraph and
        // the wrap opportunity survives before the link). The previous
        // lookahead regex rescanned every suffix of a long sender-
        // controlled run followed by text - quadratic work on the UI
        // thread - and its $ anchor fired on link-adjacent slices.
        return escaped.replace(/ {2,}/g, (run, offset, whole) => {
            const next = whole.charAt(offset + run.length)
            const lineFinal = next === "<" || (atLineEnd === true && next === "")
            return lineFinal
                ? " " + "\u00a0".repeat(run.length - 1)
                : "\u00a0".repeat(run.length - 1) + " "
        })
    }
    function pinLeadingSpaces(html) {
        // A single space that opens a paragraph or a wrapped line survives
        // pre-wrap too; apply at paragraph level so link-adjacent word
        // separators keep their normal collapsing and wrapping.
        return html.replace(/^ /, "\u00a0").replace(/(<br\/>) /g, "$1\u00a0")
    }
    function splitLinkTarget(url) {
        // GFM autolink trailing rule (marked parity for the chat pipeline):
        // sentence punctuation and unbalanced closing delimiters stay out of
        // the destination while remaining in the displayed text. Delimiter
        // counts are taken once up front and decremented while peeling, so
        // the cost stays linear even for a hostile run of unmatched closing
        // delimiters (fix round 2: rescanning the remainder per peel did
        // quadratic work on the UI thread when the message was opened).
        let end = url.length
        let roundOpen = 0, roundClose = 0, squareOpen = 0, squareClose = 0
        let braceOpen = 0, braceClose = 0
        for (let i = 0; i < end; ++i) {
            const ch = url.charAt(i)
            if (ch === "(")
                ++roundOpen
            else if (ch === ")")
                ++roundClose
            else if (ch === "[")
                ++squareOpen
            else if (ch === "]")
                ++squareClose
            else if (ch === "{")
                ++braceOpen
            else if (ch === "}")
                ++braceClose
        }
        while (end > 0) {
            const last = url.charAt(end - 1)
            let peel = /[.,;:!?'"]/.test(last)
            if (!peel && last === ")")
                peel = roundClose > roundOpen
            if (!peel && last === "]")
                peel = squareClose > squareOpen
            if (!peel && last === "}")
                peel = braceClose > braceOpen
            if (!peel)
                break
            if (last === "(")
                --roundOpen
            else if (last === ")")
                --roundClose
            else if (last === "[")
                --squareOpen
            else if (last === "]")
                --squareClose
            else if (last === "{")
                --braceOpen
            else if (last === "}")
                --braceClose
            --end
        }
        return [url.slice(0, end), url.slice(end)]
    }
    function richParagraph(text) {
        const linkRe = /((?:https?:\/\/|mailto:)[^\s<>"']+)/gi
        let out = ""
        let last = 0
        let match
        while ((match = linkRe.exec(text)) !== null) {
            out += richRun(text.slice(last, match.index), false)
            const parts = splitLinkTarget(match[1])
            const href = richRun(parts[0], false)
            out += '<a href="' + href + '">' + href + "</a>" + richRun(parts[1], false)
            last = match.index + match[1].length
        }
        return pinLeadingSpaces(out + richRun(text.slice(last), true))
    }

    // #1268: the rendered link ranges of a plain paragraph, computed with the
    // SAME rule richParagraph() uses to wrap anchors. Offsets match 1:1: an
    // anchor displays exactly its own target text, so the StyledText document
    // has the same characters at the same positions as the source string.
    // Qt 6.10 Text cannot host per-link focus, so the delegate places an
    // invisible keyboard proxy over each returned range.
    function linkSpans(text) {
        const linkRe = /((?:https?:\/\/|mailto:)[^\s<>"']+)/gi
        // Geometry contract (#1420 witness): the paragraph (Text.StyledText)
        // and the layout mirror (QTextDocument RichText) both collapse a run
        // of 2+ spaces into ONE space at layout time - so caret positions
        // must be expressed in the COLLAPSED space. Raw offsets would index
        // past the laid-out document as soon as a body carries multi-space
        // runs, and linkBox() would answer 0x0 forever: the link's focus
        // ring never materializes. URLs themselves contain no spaces, so
        // searching the collapsed text yields the same spans at their
        // rendered positions.
        const collapsed = text.replace(/ {2,}/g, " ")
        const out = []
        let match
        while ((match = linkRe.exec(collapsed)) !== null) {
            const url = splitLinkTarget(match[1])[0]
            out.push({start: match.index, end: match.index + url.length, url: url})
        }
        return out
    }

    // #1268: a hidden TextEdit mirrors the paragraph Text layout so the
    // proxies get caret geometry (QQuickText exposes no positionToRectangle;
    // the chat body solved the same problem this way at Main.qml mediaLayoutProbe
    // #110/#460). The mirror carries the same font, width and wrap as the
    // Text, so both lay out the SAME number of lines; the caret rectangles
    // it answers are mapped onto the rendered rows by the paragraph/probe
    // height ratio (linkBox scale argument). #1419: the old HTML fixed step
    // of 14 px x 1.36 pinned the probe pitch to pixelSize x 1.36 while the
    // Text multiplies the font's natural line box by its lineHeight 1.36,
    // so deep links drifted ~6 px per line off their rendered rows - the
    // ratio mapping removes the pitch dependence entirely. The mirror text
    // stays plain-escaped: both engines (Text.StyledText for the paragraph,
    // QTextDocument RichText here) collapse runs of 2+ whitespace the same
    // way, which is what keeps the two documents line-identical (#1420
    // witness: pinning nbsp in the mirror instead lays out 11 rows against
    // the paragraph's 7 - QQuickText normalizes nbsp runs away).
    function layoutProbeHtml(text) {
        const escaped = text.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;")
        return escaped.replace(/\n/g, "<br/>")
    }

    // Bounding box of [start, end) inside a laid-out text probe. The caret
    // rectangle is walked per position so a link wrapped over lines is
    // covered by one box (equivalent to the browser's bounding client rect).
    // The vertical axis is mapped onto the rendered paragraph with `scale`
    // (paragraph height / probe height); horizontal offsets are pitch-free.
    function linkBox(target, start, end, scale) {
        // Sibling binding order can run this before the probe's text lands;
        // answer an empty box and let the dependency witness re-evaluate.
        if (end > target.length)
            return {x: 0, y: 0, w: 0, h: 0}
        const k = scale > 0 ? scale : 1
        let minX = Number.MAX_VALUE
        let minY = Number.MAX_VALUE
        let maxX = -Number.MAX_VALUE
        let maxY = -Number.MAX_VALUE
        for (let p = start; p <= end; ++p) {
            const r = target.positionToRectangle(p)
            if (r.x < minX)
                minX = r.x
            if (r.y < minY)
                minY = r.y
            if (r.x + r.width > maxX)
                maxX = r.x + r.width
            if (r.y + r.height > maxY)
                maxY = r.y + r.height
        }
        return {x: minX, y: minY * k, w: maxX - minX, h: (maxY - minY) * k}
    }

    // #1239: reference author block fields (mail-reader.ui.tsx:159-166).
    // The workspace hook always maps sender.name to "" (mail-reader-props.
    // hook.ts:73-76), so the displayed name is the raw from_address and the
    // separate email span never renders.
    readonly property string senderName: String(reader.message?.sender ?? "")
    // Recipients join: the server DTO carries the localized list (C++
    // QLocale::createSeparatedList, the Intl.ListFormat equivalent); preview
    // rows join here with the same Qt API.
    readonly property string recipientsJoined: {
        const m = reader.message
        if (m === null)
            return ""
        const stored = String(m.recipientsJoined ?? "")
        if (stored.length > 0)
            return stored
        const rows = (m.recipients ?? []).map(String)
        try {
            return Qt.locale().createSeparatedList(rows)
        } catch (error) {
            return rows.join(", ")
        }
    }
    // Date cell: formatDateJoined style ({year numeric, month short, day
    // numeric}) from the DTO; when sent_at was absent the reference renders
    // the mail.reader.recordedAt variant instead (mail-reader.ui.tsx:207).
    // Preview rows carry a pre-formatted date label and no timestamp.
    readonly property string dateCellText: {
        const m = reader.message
        if (m === null)
            return ""
        const joined = String(m.joinedDate ?? "")
        if (joined.length > 0)
            return m.hasSentAt ? joined : qsTr("Saved in Workspace: %1").arg(joined)
        return String(m.date ?? "") || String(m.time ?? "")
    }

    // #1241: attachment card metadata ported from attachment-card-meta.lib.ts
    // (measured at workspace_ui ad280b02). The details line shows the FORMAT
    // label (uppercased file extension, else the content-type map, else
    // "FILE") plus the optional size; the icon tile follows the media kind.
    // Deviation recorded in docs/NATIVE_DESKTOP_MAIL_ATTACHMENT_CHIPS.md: the
    // size string is the DTO's QLocale::formattedDataSize (the shipped
    // compose-card precedent) rather than the reference's raw formatter.
    readonly property var attachmentRows:
        reader.message !== null ? (reader.message.attachments ?? []) : []
    readonly property var formatByContentType: ({
        "application/pdf": "PDF",
        "application/zip": "ZIP",
        "application/x-zip-compressed": "ZIP",
        "application/vnd.rar": "RAR",
        "application/x-rar-compressed": "RAR",
        "application/x-7z-compressed": "7Z",
        "application/gzip": "GZ",
        "application/msword": "DOC",
        "application/vnd.openxmlformats-officedocument.wordprocessingml.document": "DOCX",
        "application/vnd.ms-excel": "XLS",
        "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet": "XLSX",
        "application/vnd.ms-powerpoint": "PPT",
        "application/vnd.openxmlformats-officedocument.presentationml.presentation": "PPTX",
        "text/plain": "TXT",
        "text/csv": "CSV"
    })
    readonly property var imageExtensions: ["avif", "bmp", "gif", "heic", "jpeg", "jpg", "png", "svg", "webp"]
    readonly property var videoExtensions: ["avi", "m4v", "mov", "mp4", "mpeg", "mpg", "webm"]
    function fileExtension(name) {
        const trimmed = String(name ?? "").trim()
        const lastDot = trimmed.lastIndexOf(".")
        if (lastDot <= 0 || lastDot === trimmed.length - 1)
            return ""
        const extension = trimmed.slice(lastDot + 1).trim().toLowerCase()
        return /^[a-z0-9]{1,16}$/.test(extension) ? extension : ""
    }
    function attachmentDisplayName(row) {
        const name = String(row.fileName ?? "")
        return name.length > 0 ? name : qsTr("Attachment %1").arg(Number(row.fallbackNumber ?? 1))
    }
    function attachmentContentType(row) {
        return String(row.contentType ?? "").split(";")[0].trim().toLowerCase()
    }
    function attachmentFormatLabel(row) {
        const extension = reader.fileExtension(reader.attachmentDisplayName(row))
        if (extension.length > 0)
            return extension.toUpperCase().slice(0, 4)
        const mapped = reader.formatByContentType[reader.attachmentContentType(row)]
        return mapped ?? "FILE"
    }
    function attachmentDetails(row) {
        const formatLabel = reader.attachmentFormatLabel(row)
        const size = String(row.displaySize ?? "")
        return size.length > 0 ? formatLabel + " \u00b7 " + size : formatLabel
    }
    function attachmentIcon(row) {
        const contentType = reader.attachmentContentType(row)
        if (contentType.startsWith("image/"))
            return "images.svg"
        if (contentType.startsWith("video/"))
            return "videos.svg"
        if (contentType !== "" && contentType !== "application/octet-stream")
            return "files.svg"
        const extension = reader.fileExtension(reader.attachmentDisplayName(row))
        if (reader.imageExtensions.includes(extension))
            return "images.svg"
        if (reader.videoExtensions.includes(extension))
            return "videos.svg"
        return "files.svg"
    }
    // House plural style (Main.qml:453): the en forms are selected here, the
    // ru catalog supplies the three Slavic forms per qsTr call.
    readonly property string attachmentCountLabel: {
        const count = reader.attachmentRows.length
        return count === 1 ? qsTr("%n attachment", "", count)
                           : qsTr("%n attachments", "", count)
    }
    function attachmentUnavailable(fileUuid) {
        return (reader.unavailableFileUuids ?? []).indexOf(String(fileUuid ?? "")) >= 0
    }

    ColumnLayout {
        id: readerColumn
        width: reader.availableWidth
        spacing: 12

        ReaderLine {
            objectName: "mailReaderSampleNotice"
            visible: reader.sampleNotice.length > 0
            text: reader.sampleNotice
            color: reader.colors["text-primary"]
        }

        NativeMailActions {
            Layout.fillWidth: true
            reader: true
            showBack: true
            mail: reader.mail
            message: reader.message
            colors: reader.colors
            onBackRequested: reader.backRequested()
            onEditDraftRequested: draft => reader.editDraftRequested(draft)
        }

        // #1239: subject row per reference mail-reader.css:34-57 - min-height
        // 33, gap 8, margin-bottom 20 (8 on top of the 12 column spacing).
        // #1450: at a0f5a195 the reference removed the header back button;
        // the back control now heads the reader action toolbar
        // (NativeMailActions, mail-actions.ui.tsx:119-137).
        RowLayout {
            objectName: "mailReaderSubjectRow"
            Layout.fillWidth: true
            Layout.minimumHeight: 33
            Layout.bottomMargin: 8
            spacing: 8
            Text {
                objectName: "mailReaderTitle"
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignVCenter
                text: reader.message?.subject ?? ""
                color: reader.colors["text-primary"]
                font.pixelSize: 22
                lineHeight: 1.18
                font.weight: Font.DemiBold
                wrapMode: Text.Wrap
                textFormat: Text.PlainText
            }
        }

        // #1239: author grid per reference mail-reader.css:78-121 - columns
        // 32px / minmax(0,1fr) / auto over two rows ("avatar name .",
        // "avatar addresses date"), column-gap 8, row-gap 4, min-height 37,
        // line-height 1.16. The avatar is the reference Avatar sm
        // (avatar.tsx:61 - bg-bg + border-border-subtle, 12px semibold
        // initial).
        RowLayout {
            id: authorRow
            objectName: "mailReaderAuthorRow"
            visible: reader.message !== null
            Layout.fillWidth: true
            Layout.minimumHeight: 37
            spacing: 8
            Rectangle {
                objectName: "mailReaderAvatar"
                Layout.preferredWidth: 32
                Layout.preferredHeight: 32
                Layout.alignment: Qt.AlignVCenter
                radius: 16
                color: reader.colors["bg"]
                border.width: 1
                border.color: reader.colors["border-subtle"]
                Text {
                    anchors.centerIn: parent
                    text: reader.senderName.trim().charAt(0).toUpperCase()
                    textFormat: Text.PlainText
                    color: reader.colors["text-primary"]
                    font.pixelSize: 12
                    font.weight: Font.DemiBold
                }
            }
            ColumnLayout {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                spacing: 4
                ReaderLine {
                    objectName: "mailReaderFrom"
                    text: reader.senderName
                    font.pixelSize: 14
                    lineHeight: 1.16
                    font.weight: Font.DemiBold
                    color: reader.colors["text-primary"]
                }
                ReaderLine {
                    objectName: "mailReaderTo"
                    visible: (reader.message?.recipients ?? []).length > 0
                    text: qsTr("To: %1").arg(reader.recipientsJoined)
                    font.pixelSize: 14
                    lineHeight: 1.16
                    color: reader.colors["text-secondary"]
                }
            }
            // #1603 contract update (reference 09a071d4): the format toggle
            // lives in the date row ahead of the timestamp (mail-reader.ui.tsx
            // :319-327 MessageFormatToggle, mail-reader.css __date flex row,
            // gap 8). 28x28 ghost button: bg-bg-elevated, hover
            // bg-card-bg-active, text-text-primary; "Tx" text glyph (text-sm
            // font-semibold) while HTML shows, 16x16 code-bracket svg stroke
            // 1.4 while plain text shows; tooltip + aria-label follow locale.
            RowLayout {
                id: mailReaderDateRow
                objectName: "mailReaderDateRow"
                Layout.alignment: Qt.AlignVCenter
                spacing: 8
                Button {
                    id: formatToggleButton
                    objectName: "mailReaderViewToggle"
                    visible: reader.canRenderHtml
                    Layout.preferredWidth: 28
                    Layout.preferredHeight: 28
                    Layout.minimumWidth: 28
                    Layout.minimumHeight: 28
                    padding: 0
                    hoverEnabled: true
                    Accessible.role: Accessible.Button
                    Accessible.name: reader.plainViewRequested
                        ? qsTr("Show HTML") : qsTr("Show plain text")
                    ToolTip.visible: hovered
                    ToolTip.text: Accessible.name
                    background: Rectangle {
                        radius: 8
                        color: formatToggleButton.hovered
                            ? reader.colors["card-bg-active"]
                            : reader.colors["bg-elevated"]
                    }
                    contentItem: Item {
                        implicitWidth: 16
                        implicitHeight: 16
                        Text {
                            objectName: "mailReaderViewToggleGlyphTx"
                            anchors.centerIn: parent
                            visible: !reader.plainViewRequested
                            text: "Tx"
                            textFormat: Text.PlainText
                            color: reader.colors["text-primary"]
                            font.pixelSize: 14
                            font.weight: Font.DemiBold
                        }
                        Canvas {
                            objectName: "mailReaderViewToggleGlyphIcon"
                            anchors.centerIn: parent
                            width: 16
                            height: 16
                            visible: reader.plainViewRequested
                            // reference svg 16x16, stroke-width 1.4, round
                            // caps: "M4 5 1 8l3 3m8-6 3 3-3 3M9.5 2l-3 12"
                            // - two chevrons plus a slash, drawn with the
                            // house explicit-path Canvas idiom (Main.qml
                            // spinner precedent: no PathSvg/strokeShape).
                            readonly property string strokeColor:
                                reader.colors["text-primary"]
                            onStrokeColorChanged: requestPaint()
                            onPaint: {
                                const ctx = getContext("2d")
                                ctx.reset()
                                ctx.strokeStyle = strokeColor
                                ctx.lineWidth = 1.4
                                ctx.lineCap = "round"
                                ctx.lineJoin = "round"
                                ctx.beginPath()
                                ctx.moveTo(4, 5)
                                ctx.lineTo(1, 8)
                                ctx.lineTo(4, 11)
                                ctx.moveTo(12, 5)
                                ctx.lineTo(15, 8)
                                ctx.lineTo(12, 11)
                                ctx.moveTo(9.5, 2)
                                ctx.lineTo(6.5, 14)
                                ctx.stroke()
                            }
                        }
                    }
                    onClicked: reader.plainViewRequested = !reader.plainViewRequested
                }
                Text {
                    objectName: "mailReaderDate"
                    Layout.alignment: Qt.AlignVCenter
                    text: reader.dateCellText
                    color: reader.colors["text-secondary"]
                    font.pixelSize: 14
                    textFormat: Text.PlainText
                }
            }
        }
        Rectangle {
            id: dividerLine
            visible: reader.message !== null
            Layout.fillWidth: true
            Layout.preferredHeight: 1
            color: reader.colors["border-subtle"]
        }
        ReaderLine {
            id: oversizedNotice
            objectName: "mailReaderOversizedNotice"
            // #1037: the oversized imports lose their attachments server-side and
            // the DTO marks that read-only; absent means false.
            visible: reader.message !== null && reader.message.attachmentsNotLoaded === true
            text: qsTr("Attachments were not loaded for this oversized message.")
        }
        // #1603: reference imageFallback notices (unchanged by the 09a071d4
        // contract update): images-only content while the rasters are still
        // in flight or failed, then the no-plain-text fallback once they land.
        ReaderLine {
            objectName: "mailReaderImagesOnlyNotice"
            // Review round on 2f382462 (finding 3): the reference drives the
            // fallback from the message's ACTUAL text part plus image
            // presence (mail-reader.ui.tsx:174), not from text the reader
            // derived from the html. hasTextPart on the DTO records whether
            // a real text part existed at parse time.
            visible: htmlReader.visible && htmlReader.item
                && reader.message && reader.message.hasTextPart !== true
                && htmlReader.item.bodyOnlyImages && htmlReader.item.bodyPlaceholderCount > 0
            text: qsTr("This email contains only images, which are blocked.")
        }
        ReaderLine {
            objectName: "mailReaderNoPlainTextNotice"
            // The store derives a plain fallback from the html body when the
            // message carries no text part, and each html <img> falls out as
            // an OBJECT REPLACEMENT char. The reference checks the ACTUAL
            // plain part for emptiness (mail-reader-html.lib.ts imageFallback),
            // so the DTO's hasTextPart gates this line and html-derived text
            // can no longer suppress it (finding 3 on 2f382462). An html body
            // that carries its own text shows the notice even while rasters
            // are still in flight: the text part never existed.
            visible: htmlReader.visible && htmlReader.item
                && reader.message && reader.message.hasTextPart !== true
                && htmlReader.item.bodyHasImages
                && (!htmlReader.item.bodyOnlyImages
                    || htmlReader.item.bodyPlaceholderCount === 0)
            text: qsTr("This email has no plain-text content.")
        }
        Loader {
            id: htmlReader
            objectName: "mailReaderHtmlLoader"
            // #1423: the clamp below feeds on the layout-assigned offsets.
            // Gate activation on the settled header layout so the WebEngine
            // view is created at its final height: creating it first and
            // resizing during document load leaves the software-rendered
            // surface blank (reproduced in the window harness). The gate
            // reads the author row (always laid out), not the Loader's own
            // y, which stays 0 while the Loader itself is invisible.
            active: reader.canRenderHtml && !reader.plainViewRequested && authorRow.y > 1
            source: active ? Qt.resolvedUrl("NativeMailHtmlBody.qml") : ""
            visible: status === Loader.Ready && item && item.rendered
            Layout.fillWidth: true
            // #1423: Qt WebEngine consumes wheel events over the bounded
            // surface even when the document cannot scroll internally, so
            // unlike the reference in-flow article there is a dead scroll
            // zone above the attachments trigger. Measured on the window
            // harness: header-column wheel scrolls the reader flick (0..-134),
            // wheel over the surface contributes zero pixels. The reader must
            // therefore not push the trigger below the fold: after the 540 /
            // 0.72 visual caps, also subtract the pane offset and the tail
            // blocks (attachments trigger, response row) so every message's
            // trigger sits inside the viewport at rest. The 220 floor keeps
            // a usable pane on short windows (small-screen fallback: header
            // wheel still reaches the tail). The offset is summed from the
            // header items' own input-driven sizes (not the layout-assigned
            // Loader y): a binding that feeds on layout output re-resolves
            // after document load and the mid-load resize leaves the
            // software-rendered surface blank (reproduced in the harness).
            readonly property real topOffset: authorRow.y + authorRow.height
                + readerColumn.spacing
                + (dividerLine.visible ? dividerLine.height + readerColumn.spacing : 0)
                + (oversizedNotice.visible ? oversizedNotice.height + readerColumn.spacing : 0)
            Layout.preferredHeight: Math.max(220, Math.min(
                540,
                reader.availableHeight * 0.72,
                reader.availableHeight - topOffset
                    - (attachmentsBlock.visible ? attachmentsBlock.implicitHeight + readerColumn.spacing : 0)
                    - (responsesRow.visible
                       ? responsesRow.implicitHeight + responsesRow.Layout.topMargin + readerColumn.spacing : 0)))
            onLoaded: {
                item.linkRequested.connect(reader.bodyLinkRequested)
                item.externalUrlsChanged.connect(
                    function () { reader.pumpExternalFetch() })
                // A re-instantiated body can already carry the reported set
                // (back/forward over the plain view), so pump right away.
                reader.pumpExternalFetch()
            }
            Binding {
                target: htmlReader.item
                property: "markup"
                value: reader.htmlBody
                when: htmlReader.status === Loader.Ready
            }
            Binding {
                target: htmlReader.item
                property: "revision"
                value: reader.htmlRevision
                when: htmlReader.status === Loader.Ready
            }
            Binding {
                target: htmlReader.item
                property: "inlineImages"
                value: reader.mail.inlineImageData ?? ({})
                when: htmlReader.status === Loader.Ready
            }
            Binding {
                target: htmlReader.item
                property: "remoteImages"
                value: reader.mail.remoteImageData ?? ({})
                when: htmlReader.status === Loader.Ready
            }
            Binding {
                target: htmlReader.item
                property: "placeholderText"
                value: qsTr("Image")
                when: htmlReader.status === Loader.Ready
            }
        }
        // #1240: body renders as blank-line paragraphs, matching the
        // reference split on /(\r?\n\r?\n)/ (mail-reader.ui.tsx:105-145)
        // inside a 12 px grid (mail-reader.css:129-139: gap 12, white-space
        // pre-wrap, line-height 1.36). http(s)/mailto URLs in the plain body
        // render as accent-colored underlined anchors opened externally;
        // underline-offset-2 px has no Qt rich-text equivalent (deviation
        // recorded on the issue).
        Column {
            objectName: "mailReaderBody"
            visible: reader.message !== null && !htmlReader.visible
            Layout.fillWidth: true
            spacing: 12
            Repeater {
                id: bodyRepeater
                model: reader.bodyParagraphs
                delegate: Item {
                    required property string modelData
                    required property int index
                    id: paragraphRoot
                    width: parent.width
                    height: bodyParagraph.height
                    Text {
                        id: bodyParagraph
                        objectName: "mailReaderParagraph-" + index
                        width: parent.width
                        text: reader.richParagraph(modelData)
                        textFormat: Text.StyledText
                        wrapMode: Text.Wrap
                        color: reader.colors["text-primary"]
                        font.pixelSize: 14
                        lineHeight: 1.36
                        linkColor: reader.colors["accent"]
                        onLinkActivated: link => reader.bodyLinkRequested(link.toString())
                    }
                    // Hidden geometry mirror of the paragraph (see
                    // layoutProbeHtml): supplies caret rectangles to the
                    // link proxies; never painted, never focused.
                    TextEdit {
                        id: bodyLayoutProbe
                        objectName: "mailReaderLayoutProbe-" + index
                        visible: false
                        readOnly: true
                        activeFocusOnTab: false
                        Accessible.ignored: true
                        width: parent.width
                        text: reader.layoutProbeHtml(modelData)
                        textFormat: TextEdit.RichText
                        wrapMode: TextEdit.Wrap
                        font.pixelSize: 14
                        color: "transparent"
                    }
                    // #1268: keyboard proxies over each rendered link. They
                    // hold NO MouseArea, so pointer events keep falling to the
                    // Text below (mouse activation stays byte-identical); the
                    // proxy itself is a tab stop that dispatches its own URL
                    // through the same bodyLinkRequested seam, with a visible
                    // ring keyed on activeFocus (#1114 rule, not visualFocus).
                    Repeater {
                        model: reader.linkSpans(modelData)
                        delegate: Item {
                            id: linkProxy
                            required property var modelData
                            required property int index
                            objectName: "mailReaderLink-" + paragraphRoot.index + "-" + index
                            // positionToRectangle answers against the laid-out
                            // probe document, which settles one pass after
                            // delegate incubation: the live layout box belongs
                            // in the dependency list (#944 runShift pattern) or
                            // the box freezes at the un-laid-out offset.
                            readonly property real layoutWitness:
                                bodyLayoutProbe.width + bodyLayoutProbe.contentHeight
                                    + bodyLayoutProbe.length + bodyParagraph.height
                            readonly property real probeScale:
                                bodyLayoutProbe.height > 0
                                    ? bodyParagraph.height / bodyLayoutProbe.height : 1.0
                            property var box: (0 * layoutWitness,
                                reader.linkBox(bodyLayoutProbe,
                                    linkProxy.modelData.start, linkProxy.modelData.end,
                                    probeScale))
                            x: box.x
                            y: box.y
                            width: Math.max(0, box.w)
                            height: Math.max(0, box.h)
                            activeFocusOnTab: true
                            // #1411: focus reveals - a proxy outside the
                            // viewport scrolls into view the moment focus
                            // lands on it (minimum-delta reveal).
                            onActiveFocusChanged: if (linkProxy.activeFocus)
                                reader.revealInViewport(linkProxy)
                            Accessible.role: Accessible.Link
                            Accessible.name: linkProxy.modelData.url
                            Keys.onReturnPressed: (event) => {
                                reader.bodyLinkRequested(linkProxy.modelData.url)
                                event.accepted = true
                            }
                            Keys.onEnterPressed: (event) => {
                                reader.bodyLinkRequested(linkProxy.modelData.url)
                                event.accepted = true
                            }
                            Keys.onSpacePressed: (event) => {
                                reader.bodyLinkRequested(linkProxy.modelData.url)
                                event.accepted = true
                            }
                            Rectangle {
                                objectName: "mailReaderLinkRing-"
                                    + paragraphRoot.index + "-" + index
                                anchors.fill: parent
                                radius: 3
                                color: "transparent"
                                border.width: 2
                                border.color: reader.colors["accent"]
                                visible: linkProxy.activeFocus
                            }
                        }
                    }
                }
            }
        }
        // #1241: attachments render behind a collapsible trigger following the
        // reference <details>/<summary> (mail-reader.ui.tsx:224-255): the list
        // stays collapsed until the trigger is activated; the trigger is an
        // inline-flex row, min-height 32, padding 4x8, radius 8, bg-elevated
        // with hover card-bg (mail-reader.css:143-184); the cards form ONE
        // non-wrapping row with gap 10 that scrolls horizontally
        // (AttachmentCardList, attachment-card.ui.tsx:412-424).
        ColumnLayout {
            id: attachmentsBlock
            objectName: "mailReaderAttachmentsBlock"
            visible: reader.attachmentRows.length > 0
            Layout.fillWidth: true
            spacing: 8 // reference margin-top 8 (mail-reader.css:176-179)

            Button {
                id: attachmentsTrigger
                objectName: "mailReaderAttachmentsTrigger"
                checkable: true
                hoverEnabled: true
                leftPadding: 8
                rightPadding: 8
                topPadding: 4
                bottomPadding: 4
                Layout.preferredHeight: Math.max(32, implicitHeight)
                Accessible.name: reader.attachmentCountLabel
                contentItem: Row {
                    spacing: 6
                    ControlsImpl.ColorImage {
                        anchors.verticalCenter: parent.verticalCenter
                        source: "qrc:/workspace/icons/attach.svg"
                        sourceSize.width: 18
                        sourceSize.height: 18
                        width: 18
                        height: 18
                        color: reader.colors["text-primary"]
                    }
                    Text {
                        objectName: "mailReaderAttachmentsLabel"
                        anchors.verticalCenter: parent.verticalCenter
                        text: reader.attachmentCountLabel
                        color: reader.colors["text-primary"]
                        font.pixelSize: 14
                        textFormat: Text.PlainText
                    }
                    ControlsImpl.ColorImage {
                        objectName: "mailReaderAttachmentsChevron"
                        anchors.verticalCenter: parent.verticalCenter
                        source: "qrc:/workspace/icons/chevron-down.svg"
                        width: 12
                        height: 6
                        sourceSize.width: 12
                        sourceSize.height: 6
                        color: reader.colors["text-primary"]
                        // The reference rotates its 6x6 border glyph 45 deg
                        // closed / 225 deg open (mail-reader.css:162-173) so it
                        // points down-right, then up-left; the chevron glyph
                        // reaches the same directions at -45 / 135 deg.
                        rotation: attachmentsTrigger.checked ? 135 : -45
                    }
                }
                background: Rectangle {
                    radius: 8
                    color: attachmentsTrigger.hovered || attachmentsTrigger.down
                        ? reader.colors["card-bg"] : reader.colors["bg-elevated"]
                    // Reference focus-visible outline (2px accent, offset 2);
                    // Qt has no outline-offset, so the stroke sits on the edge.
                    border.width: attachmentsTrigger.visualFocus ? 2 : 0
                    border.color: reader.colors["accent"]
                }
            }

            Flickable {
                id: attachmentFilesFlick
                objectName: "mailReaderAttachmentFiles"
                visible: attachmentsTrigger.checked
                Layout.fillWidth: true
                Layout.preferredHeight: attachmentCardRow.implicitHeight + 6
                contentWidth: Math.max(width, attachmentCardRow.implicitWidth + 6)
                boundsBehavior: Flickable.StopAtBounds
                clip: true
                Row {
                    id: attachmentCardRow
                    x: 3
                    y: 3
                    spacing: 10
                    Repeater {
                        // Delegates incubate only once the row is open (Qt 6.10
                        // can leave delegates incubated under a hidden
                        // ancestor unplaced), mirroring the reference <details>
                        // only building its content while open.
                        model: attachmentsTrigger.checked ? reader.attachmentRows : []
                        delegate: Button {
                            id: attachmentCard
                            required property var modelData
                            required property int index
                            objectName: "mailReaderAttachmentCard-" + index
                            property bool unavailable: reader.attachmentUnavailable(modelData.fileUuid)
                            enabled: !unavailable
                            hoverEnabled: true
                            padding: 8 // attachment-card p-2
                            height: 58 // attachment-card.ui.tsx h-[58px]
                            // w-60 + max-w-full: clamp against the Flickable's
                            // layout width, never the Row's implicit width -
                            // that forms a width circularity that freezes every
                            // card at 0 px in Qt 6.10.
                            width: Math.min(240, attachmentFilesFlick.width)
                            Accessible.name: reader.attachmentDisplayName(modelData)
                            contentItem: Row {
                                spacing: 12
                                Rectangle {
                                    width: 40
                                    height: 40
                                    radius: 8
                                    color: reader.colors["bg"] // AttachmentFilePreview bg-bg
                                    ControlsImpl.ColorImage {
                                        anchors.centerIn: parent
                                        width: 18
                                        height: 18
                                        source: "qrc:/workspace/icons/"
                                            + reader.attachmentIcon(attachmentCard.modelData)
                                        color: reader.colors["text-muted"]
                                    }
                                }
                                Column {
                                    // Reference text column w-[134px] flex-1
                                    // min-w-0: grows into the space between the
                                    // 40 px tile and the card's right padding.
                                    width: attachmentCard.availableWidth - 40 - 12
                                    spacing: 2
                                    Text {
                                        objectName: "mailReaderAttachmentName-" + attachmentCard.index
                                        width: parent.width
                                        elide: Text.ElideRight
                                        text: reader.attachmentDisplayName(attachmentCard.modelData)
                                        color: reader.colors["text-primary"]
                                        font.pixelSize: 12
                                        font.weight: Font.Medium
                                        lineHeight: 14 / 12
                                        textFormat: Text.PlainText
                                    }
                                    Text {
                                        objectName: "mailReaderAttachmentDetails-" + attachmentCard.index
                                        visible: !attachmentCard.unavailable
                                        width: parent.width
                                        elide: Text.ElideRight
                                        text: reader.attachmentDetails(attachmentCard.modelData)
                                        color: reader.colors["text-muted"]
                                        font.pixelSize: 12
                                        lineHeight: 15 / 12
                                        textFormat: Text.PlainText
                                    }
                                    Text {
                                        objectName: "mailReaderAttachmentUnavailable-" + attachmentCard.index
                                        visible: attachmentCard.unavailable
                                        width: parent.width
                                        elide: Text.ElideRight
                                        // attachment-card.ui.tsx error branch:
                                        // details is the text-danger message.
                                        text: qsTr("Attachment unavailable")
                                        color: reader.colors["danger"]
                                        font.pixelSize: 12
                                        lineHeight: 15 / 12
                                        textFormat: Text.PlainText
                                    }
                                }
                            }
                            background: Rectangle {
                                // attachment-card.ui.tsx:99-105: default tone
                                // rounded-lg border-border-subtle, error tone
                                // rounded-xl border-danger, both bg-composer-outer.
                                // #1291: focus-visible:ring-2 ring-accent-soft
                                // (attachment-card.ui.tsx:118); same treatment
                                // as the trigger above - Qt has no outline
                                // offset, so the 2 px stroke sits on the edge.
                                radius: attachmentCard.unavailable ? 12 : 8
                                color: reader.colors["composer-outer"]
                                border.width: attachmentCard.visualFocus ? 2 : 1
                                border.color: attachmentCard.visualFocus
                                    ? reader.colors["accent-soft"]
                                    : attachmentCard.unavailable
                                        ? reader.colors["danger"]
                                        : reader.colors["border-subtle"]
                            }
                            onClicked: reader.attachmentDownloadRequested(
                                reader.message, attachmentCard.modelData)
                        }
                    }
                }
            }
        }
        // #1242: reference response footer (mail-reader.ui.tsx:257-282,
        // mail-reader.css:186-210 @ad280b0): row gap 8; respond buttons
        // min-width 60, padding 0 15px, icon+label gap 10, 22px icon in a
        // 28px box, bg-bg-elevated with bg-card-bg hover, weight 500. The
        // native reader shows one message at a time, which is the reference
        // last-child case (margin-inline-start reset to 0) - left aligned.
        RowLayout {
            id: responsesRow
            objectName: "mailReaderResponses"
            visible: reader.message !== null && !!reader.mail?.live
            Layout.topMargin: 12
            spacing: 8
            Repeater {
                model: reader.responseModes
                delegate: NativeButton {
                    id: respondButton
                    required property string modelData
                    required property int index
                    objectName: "mailReaderRespond-" + modelData
                    colors: reader.colors
                    text: ""
                    Layout.minimumWidth: 60
                    implicitWidth: Math.max(60, respondRow.implicitWidth + 30)
                    hoverEnabled: true
                    horizontalPadding: 15
                    Accessible.name: reader.responseLabel(modelData)
                    contentItem: Row {
                        id: respondRow
                        objectName: "mailReaderRespondRow-" + respondButton.modelData
                        spacing: 10
                        anchors.verticalCenter: parent.verticalCenter
                        Image {
                            width: 28
                            height: 28
                            source: "qrc:/workspace/icons-masked/"
                                + (respondButton.modelData === "forward" ? "forward" : "reply") + ".svg"
                            sourceSize.width: 22
                            sourceSize.height: 22
                            fillMode: Image.PreserveAspectFit
                            layer.enabled: true
                            layer.effect: MultiEffect {
                                colorization: 1.0
                                colorizationColor: reader.colors["text-primary"]
                            }
                        }
                        Text {
                            objectName: "mailReaderRespondLabel-" + respondButton.modelData
                            anchors.verticalCenter: parent.verticalCenter
                            text: reader.responseLabel(respondButton.modelData)
                            color: reader.colors["text-primary"]
                            font.pixelSize: 14
                            font.weight: Font.Medium
                        }
                    }
                    background: Rectangle {
                        radius: 10
                        color: respondButton.hovered ? respondButton.colors["card-bg"]
                                                     : respondButton.colors["bg-elevated"]
                        opacity: respondButton.down ? 0.8 : 1
                        border.width: respondButton.visualFocus ? 2 : 1
                        border.color: respondButton.visualFocus
                            ? respondButton.colors.accent : respondButton.colors["border-subtle"]
                    }
                    onClicked: reader.respond(modelData)
                }
            }
        }
    }

    component ReaderLine: Text {
        visible: reader.message !== null
        Layout.fillWidth: true
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        color: reader.colors["text-muted"]
        font.pixelSize: 13
    }

    // #1431: wheel forwarding band. Chromium's render delegate consumes
    // every wheel event that lands on the WebEngine surface before any
    // in-view QML item can observe it (measured x2 on the gate tree: a child
    // MouseArea and the view's own Item.wheel signal both fired zero times),
    // so a dead scroll zone over the body can only be recovered from OUTSIDE
    // the view. This overlay therefore hugs only the document-empty strip
    // below the measured content bottom, which keeps body text selection and
    // link clicks exactly as they were, and it arms only once the probe has
    // confirmed the document has no internal scroll range at all.
    MouseArea {
        id: bodyWheelBand
        objectName: "mailHtmlBodyWheelBand"
        readonly property real surfaceBottom: htmlReader.y + htmlReader.height
        readonly property int contentBottomPx:
            htmlReader.item ? htmlReader.item.bodyContentBottomPx : -1
        // A zero-height band must never swallow input; the strip is empty
        // only while the rendered content stops above the surface bottom.
        enabled: htmlReader.visible && htmlReader.status === Loader.Ready
            && htmlReader.item.bodyFitsSurface && contentBottomPx >= 0
            && surfaceBottom > htmlReader.y + contentBottomPx + 1
        x: htmlReader.x
        y: htmlReader.y + Math.max(0, Math.min(contentBottomPx, htmlReader.height))
        width: htmlReader.width
        height: enabled ? Math.max(0, surfaceBottom - y) : 0
        acceptedButtons: Qt.NoButton
        onWheel: wheel => {
            if (wheel.angleDelta.y === 0)
                return
            wheel.accepted = true
            reader.forwardBodyWheel(wheel.angleDelta.y)
        }
    }
}
