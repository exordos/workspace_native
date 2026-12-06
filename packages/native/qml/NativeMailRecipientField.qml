pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// #1253: one recipient row of the compose envelope (reference
// mail-compose-recipient-field.ui.tsx @ad280b0): label, combobox input,
// suggestion listbox (max 6 matches), committed chips and the invalid line.
Item {
    id: field
    implicitHeight: envelopeColumn.implicitHeight
    implicitWidth: envelopeColumn.implicitWidth

    required property var colors
    // Object-name seam base: mailComposeToSuggestion-0, mailComposeToError...
    required property string prefix
    // The input keeps its own objectName so existing seams survive
    // (To is "mailComposeRecipients" from #1047).
    required property string inputObjectName
    // Chip seam base: <chipBase>-N / <removeBase>-N (To keeps the shipped
    // "mailComposeRecipient-N" / "mailComposeRemoveRecipient-N" names).
    required property string chipBase
    required property string removeBase
    required property string labelText
    required property string placeholder
    // #1341: the item the floating suggestion list is parented to (the window
    // Overlay), so the float stays inside pointer-deliverable bounds; defaults
    // to this field when unset. NOT the dialog contentItem: the compose
    // dialog defines `contentItem: ColumnLayout`, and a reparented child of a
    // positioner is flowed into the column - the layout overrides any
    // imperative x/y, parking the float after the last row (live walk
    // 2026-12-06: float rendered below the Send footer at y~480).
    property Item floatParent: null
    // Live recipient rows [{email, name?}] owned by the dialog.
    required property var recipientRows
    // Bumped by the dialog on any recipient mutation so usedKeys recomputes
    // (QML var identity is not stable across property reads).
    property int revision: 0
    // Candidate contacts [{email, name?, avatarColor?}]; the native source is
    // the downloaded-mail directory (MailStore::recipientDirectory).
    property var suggestionRows: []
    // Lowercased addresses already committed in ANY field (the reference
    // usedAddresses spans To/Cc/Bcc so suggestions skip them everywhere).
    property var usedKeys: []

    property string query: ""
    property bool invalid: false
    property bool suggestionsShown: false
    property int highlighted: -1
    readonly property bool suggestionsVisible: suggestionsShown && matches.length > 0

    signal addRequested(var rows)
    signal removeRequested(string email)
    signal blurred()
    signal acceptedEmpty()

    function focusInput() {
        inputField.forceActiveFocus()
    }

    function setQuery(value) {
        field.query = value
        inputField.text = value
    }
    // Reference filter at mail-compose-recipient-field.ui.tsx:50-62:
    // case-insensitive name-or-email substring, unused addresses, max 6.
    function computeMatches() {
        const needle = field.query.trim().toLowerCase()
        if (!field.suggestionsShown || needle.length === 0)
            return []
        const out = []
        for (const row of field.suggestionRows) {
            const email = String(row.email ?? "")
            if (email.length === 0 || field.usedKeys.indexOf(email.toLowerCase()) >= 0)
                continue
            const name = row.name === undefined ? "" : String(row.name)
            if (email.toLowerCase().includes(needle)
                    || (name.length > 0 && name.toLowerCase().includes(needle)))
                out.push(row)
            if (out.length >= 6)
                break
        }
        return out
    }
    readonly property var matches: (() => { revision; return computeMatches() })()

    // Chip avatar tone: the reference passes an avatarColor presentation hint
    // through the contact row (mail-compose.types.ts:16); absent hints fall
    // back to blue (mail-compose-recipient-field.ui.tsx:218).
    function avatarTone(row) {
        const tone = row === undefined ? "" : String(row.avatarColor ?? "")
        return tone === "purple" || tone === "green" ? "indicator-" + tone : "indicator-blue"
    }
    function chipText(row) {
        return (row.name !== undefined && String(row.name).length > 0)
                ? String(row.name) : String(row.email)
    }
    function selectRow(row) {
        addRequested([row])
        setQuery("")
        highlighted = -1
        invalid = false
        inputField.forceActiveFocus()
    }
    // Parse "Display Name <addr>" or a bare address (reference
    // mail-draft-recipients.lib.ts:17-24 @ad280b0).
    function parseRow(value) {
        const trimmed = String(value).trim()
        const named = /^(.*?)\s*<([^<>]+)>$/.exec(trimmed)
        const email = (named ? named[2] : trimmed).trim()
        if (!/^[^\s@<>,;"()]+@[^\s@<>,;"().]+(?:\.[^\s@<>,;"().]+)+$/.test(email))
            return null
        let name = named ? named[1].trim() : ""
        if (name.startsWith("\"") && name.endsWith("\"") && name.length > 1)
            name = name.slice(1, -1)
        return name.length > 0 ? {email: email, name: name} : {email: email}
    }
    function commitQuery() {
        const trimmed = field.query.trim()
        if (trimmed.length === 0)
            return
        const row = parseRow(trimmed)
        if (row !== null)
            selectRow(row)
        else
            invalid = true
    }
    // Typed or pasted text: every complete segment before a separator that
    // parses becomes a chip; unparseable residue stays in the query joined
    // with "; " and marks it invalid (reference paste handler :126-143).
    function foldSegments(fullCommit) {
        const parts = field.query.split(/[,;\r\n]+/)
        if (parts.length <= 1 && !fullCommit)
            return
        const head = fullCommit ? parts : parts.slice(0, -1)
        const tail = fullCommit ? "" : parts[parts.length - 1]
        const rows = []
        const unresolved = []
        for (const part of head) {
            const trimmed = part.trim()
            if (trimmed.length === 0)
                continue
            const row = parseRow(trimmed)
            if (row !== null)
                rows.push(row)
            else
                unresolved.push(trimmed)
        }
        if (rows.length > 0)
            addRequested(rows)
        if (unresolved.length > 0)
            invalid = true
        const remainder = unresolved.concat([tail.trim()]).filter(part => part.length > 0)
                .join("; ")
        if (remainder !== field.query)
            setQuery(remainder)
    }
    function moveHighlight(step) {
        if (matches.length === 0)
            return
        highlighted = highlighted < 0
                ? (step > 0 ? 0 : matches.length - 1)
                : (highlighted + step + matches.length) % matches.length
    }

    ColumnLayout {
        id: envelopeColumn
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        spacing: 4
        Text {
            objectName: prefix + "Label"
            text: field.labelText
            color: field.colors["text-muted"]
            font.pixelSize: 12
        }
        NativeField {
            id: inputField
            objectName: inputObjectName
            Layout.fillWidth: true
            implicitHeight: 40
            colors: field.colors
            placeholderText: field.placeholder
            Accessible.name: field.labelText
            Component.onCompleted: text = field.query
            onTextChanged: {
                if (text === field.query)
                    return
                field.query = text
                field.invalid = false
                field.highlighted = -1
                field.suggestionsShown = true
                foldSegments(false)
            }
            onActiveFocusChanged: {
                if (activeFocus) {
                    suggestionsShown = true
                    return
                }
                suggestionsShown = false
                highlighted = -1
                field.blurred()
                if (field.query.trim().length === 0)
                    return
                const pending = parseRow(field.query)
                if (pending !== null) {
                    addRequested([pending])
                    setQuery("")
                } else
                    field.invalid = true
            }
            Keys.onPressed: event => {
                if ((event.key === Qt.Key_Comma || event.key === Qt.Key_Semicolon)
                        && field.query.trim().length > 0) {
                    commitQuery()
                    event.accepted = true
                } else if (event.key === Qt.Key_Backspace && event.modifiers === Qt.NoModifier
                        && field.query.length === 0 && field.recipientRows.length > 0) {
                    // Backspace on an empty query removes the last chip
                    // (reference mail-compose-recipient-field.ui.tsx:118-122).
                    field.removeRequested(String(
                            field.recipientRows[field.recipientRows.length - 1].email))
                    event.accepted = true
                } else if (event.key === Qt.Key_Escape && field.matches.length > 0) {
                    // Escape collapses only when matches exist (reference
                    // mail-compose-recipient-field.ui.tsx:111-117); the
                    // dialog drops CloseOnEscape while the list is open.
                    field.suggestionsShown = false
                    field.highlighted = -1
                    event.accepted = true
                }
            }
            Keys.onDownPressed: event => {
                // ArrowDown re-opens a collapsed list (reference combobox).
                if (!field.suggestionsShown && field.query.trim().length > 0)
                    field.suggestionsShown = true
                if (field.matches.length === 0)
                    return
                moveHighlight(1)
                event.accepted = true
            }
            Keys.onUpPressed: event => {
                if (!field.suggestionsShown && field.query.trim().length > 0)
                    field.suggestionsShown = true
                if (field.matches.length === 0)
                    return
                moveHighlight(-1)
                event.accepted = true
            }
            Keys.onTabPressed: event => {
                // Tab commits a parseable query but keeps moving focus.
                if (parseRow(field.query) !== null)
                    commitQuery()
            }
            onAccepted: {
                if (field.highlighted >= 0 && field.highlighted < field.matches.length)
                    selectRow(field.matches[field.highlighted])
                else if (field.query.trim().length > 0)
                    commitQuery()
                else
                    field.acceptedEmpty()
            }
        }
        Text {
            objectName: prefix + "Error"
            visible: field.invalid
            text: qsTr("Enter a valid email address or choose a contact.")
            font.pixelSize: 12
            color: field.colors["danger"]
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
        }
        ScrollView {
            objectName: prefix + "ChipList"
            visible: field.recipientRows.length > 0
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(chipFlow.implicitHeight, 100)
            contentWidth: availableWidth
            contentHeight: chipFlow.implicitHeight
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
            clip: true
            Flow {
                id: chipFlow
                width: parent.width
                spacing: 8
                Repeater {
                    model: field.recipientRows
                    delegate: Rectangle {
                        id: chip
                        required property var modelData
                        required property int index
                        objectName: chipBase + "Card-" + index
                        width: Math.min(chipFlow.width, 286, chipLabel.implicitWidth + 76)
                        height: 32
                        radius: height / 2
                        color: field.colors["card-bg"]
                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 4
                            anchors.rightMargin: 8
                            spacing: 8
                            Rectangle {
                                objectName: chipBase + "Avatar-" + index
                                Layout.preferredWidth: 24
                                Layout.preferredHeight: 24
                                // Qt 6 box layouts happily crush a plain
                                // Rectangle below its preferred size; the
                                // reference avatar is always 24 px.
                                Layout.minimumWidth: 24
                                Layout.minimumHeight: 24
                                radius: 12
                                color: field.colors[field.avatarTone(chip.modelData)]
                                Accessible.ignored: true
                                Text {
                                    anchors.centerIn: parent
                                    text: field.chipText(chip.modelData).charAt(0).toUpperCase()
                                    color: field.colors["on-accent"]
                                    font.pixelSize: 14
                                    Accessible.ignored: true
                                }
                            }
                            Text {
                                id: chipLabel
                                objectName: chipBase + "-" + index
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                text: field.chipText(chip.modelData)
                                textFormat: Text.PlainText
                                elide: Text.ElideRight
                                color: field.colors["text-primary"]
                                font.pixelSize: 12
                            }
                            Button {
                                id: removeButton
                                objectName: removeBase + "-" + index
                                Layout.preferredWidth: 24
                                Layout.preferredHeight: 24
                                focusPolicy: Qt.TabFocus
                                hoverEnabled: true
                                Accessible.name: qsTr("Remove %1").arg(field.chipText(chip.modelData))
                                padding: 0
                                // #1341: the reference icon control swaps to
                                // `card-bg-active` background and `text-primary`
                                // glyph on hover/pressed
                                // (mail-compose.css @ad280b0:87-91, radius 4).
                                // Drive the standard Button states instead of
                                // freezing the background transparent.
                                background: Rectangle {
                                    radius: 4
                                    color: (removeButton.hovered || removeButton.down)
                                            ? field.colors["card-bg-active"] : "transparent"
                                }
                                contentItem: Text {
                                    text: "\u00d7"
                                    horizontalAlignment: Text.AlignHCenter
                                    verticalAlignment: Text.AlignVCenter
                                    color: (removeButton.hovered || removeButton.down)
                                            ? field.colors["text-primary"]
                                            : field.colors["text-secondary"]
                                    font.pixelSize: 12
                                }
                                onClicked: field.removeRequested(String(chip.modelData.email))
                            }
                        }
                    }
                }
            }
        }
    }
    // The reference listbox floats over the rows below (absolute top-16,
    // z-10 at :189-202); the floating sibling keeps the envelope still.
    // #1341: the float is parented to the window Overlay via floatParent,
    // because a float painted outside its parent's bounds is excluded from
    // Qt's pointer-delivery walk (#944) - the old sibling ScrollView inside
    // this field rendered fine but never received hover or clicks - and the
    // dialog's contentItem cannot host it (it is a ColumnLayout and would
    // flow the float after the footer). mapToItem has no reactive dependency
    // of its own, so the float syncs imperatively (see syncFloatPosition).
    ScrollView {
        id: suggestionList
        objectName: prefix + "SuggestionList"
        parent: field.floatParent !== null ? field.floatParent : field
        visible: field.suggestionsVisible
        width: field.width
        height: Math.min(suggestionColumn.implicitHeight + 8, 176)
        z: 10
        // mapToItem is not a reactive dependency: sync the scene offset on
        // every open and whenever the input geometry shifts (chip growth).
        function syncFloatPosition() {
            const pt = field.mapToItem(parent, 0,
                inputField.y + inputField.height + 8)
            x = pt.x
            y = pt.y
        }
        onVisibleChanged: if (visible) syncFloatPosition()
        onParentChanged: syncFloatPosition()
        Connections {
            target: inputField
            function onYChanged() {
                if (suggestionList.visible)
                    suggestionList.syncFloatPosition()
            }
        }
        padding: 4
        clip: true
        contentWidth: availableWidth
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
        background: Rectangle {
            radius: 8
            color: field.colors["bg-elevated"]
            border.color: field.colors["border-subtle"]
        }
        Column {
            id: suggestionColumn
            width: suggestionList.availableWidth
            Repeater {
                model: field.matches
                delegate: Rectangle {
                    id: suggestionRow
                    required property var modelData
                    required property int index
                    // #1341: hover seam. Reference listbox rows carry
                    // `cursor-pointer hover:bg-card-bg-active`
                    // (shared/ui/listbox/listbox.ui.tsx @ad280b0:173), the
                    // same token as the keyboard `activeValue` highlight.
                    objectName: prefix + "SuggestionRow-" + index
                    width: suggestionColumn.width
                    height: 32
                    radius: 6
                    color: (index === field.highlighted
                            || rowPointer.containsMouse)
                            ? field.colors["card-bg-active"] : "transparent"
                    Row {
                        anchors.fill: parent
                        anchors.leftMargin: 8
                        anchors.rightMargin: 8
                        spacing: 6
                        Text {
                            objectName: prefix + "Suggestion-" + index
                            anchors.verticalCenter: parent.verticalCenter
                            text: suggestionRow.modelData.name !== undefined
                                    && String(suggestionRow.modelData.name).length > 0
                                    ? suggestionRow.modelData.name : suggestionRow.modelData.email
                            textFormat: Text.PlainText
                            color: field.colors["text-primary"]
                            font.pixelSize: 14
                        }
                        Text {
                            objectName: prefix + "SuggestionDesc-" + index
                            visible: suggestionRow.modelData.name !== undefined
                                    && String(suggestionRow.modelData.name).length > 0
                            anchors.verticalCenter: parent.verticalCenter
                            text: suggestionRow.modelData.email
                            textFormat: Text.PlainText
                            color: field.colors["text-secondary"]
                            font.pixelSize: 12
                        }
                    }
                    MouseArea {
                        id: rowPointer
                        objectName: prefix + "SuggestionPointer-" + index
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: field.selectRow(suggestionRow.modelData)
                    }
                }
            }
        }
    }
}
