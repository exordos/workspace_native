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
    // #1240: reference anchors open in the external browser
    // (mail-reader.ui.tsx:122-128 target=_blank); NativeMailPage forwards
    // this to Qt.openUrlExternally.
    signal bodyLinkRequested(string url)
    clip: true
    contentWidth: availableWidth
    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
    onMessageChanged: if (contentItem) contentItem.contentY = 0

    // #1240 helpers: reference paragraph split + rich-text link scan with
    // HTML escaping and pre-wrap newline preservation (richRun). The binding
    // reads reader.message directly so it re-evaluates on every switch.
    property var bodyParagraphs: reader.message !== null ? bodyParagraphList() : []
    function bodyParagraphList() {
        const body = String(reader.message.body ?? qsTr("Message body unavailable"))
        return body.split(/(\r?\n\r?\n)/).filter((_part, index) => index % 2 === 0)
    }
    function richRun(text) {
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
        return escaped
            .replace(/ {2,}(?=<br\/>|$)/g, run => " " + "\u00a0".repeat(run.length - 1))
            .replace(/ {2,}/g, run => "\u00a0".repeat(run.length - 1) + " ")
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
            out += richRun(text.slice(last, match.index))
            const parts = splitLinkTarget(match[1])
            const href = richRun(parts[0])
            out += '<a href="' + href + '">' + href + "</a>" + richRun(parts[1])
            last = match.index + match[1].length
        }
        return pinLeadingSpaces(out + richRun(text.slice(last)))
    }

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
        // #1240: body renders as blank-line paragraphs, matching the
        // reference split on /(\r?\n\r?\n)/ (mail-reader.ui.tsx:105-145)
        // inside a 12 px grid (mail-reader.css:129-139: gap 12, white-space
        // pre-wrap, line-height 1.36). http(s)/mailto URLs in the plain body
        // render as accent-colored underlined anchors opened externally;
        // underline-offset-2 px has no Qt rich-text equivalent (deviation
        // recorded on the issue).
        Column {
            objectName: "mailReaderBody"
            visible: reader.message !== null
            width: reader.availableWidth
            spacing: 12
            Repeater {
                model: reader.bodyParagraphs
                delegate: Text {
                    required property string modelData
                    required property int index
                    objectName: "mailReaderParagraph-" + index
                    width: reader.availableWidth
                    text: reader.richParagraph(modelData)
                    textFormat: Text.StyledText
                    wrapMode: Text.Wrap
                    color: reader.colors["text-primary"]
                    font.pixelSize: 14
                    lineHeight: 1.36
                    linkColor: reader.colors["accent"]
                    onLinkActivated: link => reader.bodyLinkRequested(link.toString())
                }
            }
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
