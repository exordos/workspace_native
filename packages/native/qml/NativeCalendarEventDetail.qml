pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Calendar event detail card (issue #907, Part of #882,
// docs/NATIVE_DESKTOP_CALENDAR.md "Event detail"). Opened by clicking an
// event row in the day agenda or a week chip; read-only in the UI phase.
// The reference app ships no functional calendar screen (embed placeholder),
// so metrics are pending-Figma and follow native token conventions; the
// close/footer chrome follows the existing native dialog pattern.
//
// Time-zone rule (issue contract): the stored instants are UTC
// (startUtc/endUtc); the card renders them converted to the client zone via
// the JS Date pipeline (new Date parses the ISO instant, Qt.format* prints in
// the local zone), so DST boundaries come out right with no offset math.
Rectangle {
    id: detail
    objectName: "calendarEventDetail"
    radius: 12
    color: detail.colors["bg-elevated"]
    border.color: detail.colors["border-subtle"]
    border.width: 1
    implicitWidth: Math.min(420, Math.max(320, implicitChildrenWidth))
    // A plain Rectangle never auto-sizes from implicit* - bind width
    // explicitly, or the card renders as a 0-wide box with its children
    // floating unclipped (found while reproducing the #907 review finding).
    width: implicitWidth
    implicitHeight: scroller.contentHeight + 32
    // Review on #907: a long server-supplied location used to grow the card
    // past the window, and centering then placed the header (close button)
    // outside the page. Cap the card to the available page height and let the
    // body scroll instead; short events still use the natural implicit height.
    height: Math.min(implicitHeight,
                     Math.max(160, (parent ? parent.height : implicitHeight) - 32))
    clip: true

    required property var colors
    property var event: ({})
    property bool editable: false
    signal closed()
    property bool showParticipants: true
    property bool movable: false
    signal moveRequested()
    signal editRequested()
    signal deleteRequested()

    // Issue #1007: the card owns keyboard focus while it is open. Taking
    // focus on open gives keyboard users a visible indication inside the
    // new UI; Escape dismisses the card (the Close control dismisses it as
    // well) and Tab/Backtab stay inside the card so the agenda behind it
    // cannot be entered or activated while the detail retains focus.
    // Assistive technology gets the event title plus the formatted time as
    // the dialog name.
    Accessible.role: Accessible.Dialog
    Accessible.name: detail.instantText(detail.event) + " " + String(detail.event.title || "")
    onVisibleChanged: if (visible) detail.forceActiveFocus()
    Keys.onEscapePressed: { detail.closed(); event.accepted = true }
    // Review on #1007 (finding 4732074643): the loop must visit the visible
    // editing actions too - a read-only card collapses to [Close], keeping
    // the two-stop shape, while an editable card walks Edit -> (Move) ->
    // Delete -> Close -> root. Qt 6.10 has no explicit per-item tab ordering
    // (no activeFocusNextItem, no Tab attached object), so every stop carries
    // the Keys wiring and delegates to the shared walkers.
    Keys.onTabPressed: { detail.tabFrom(null); event.accepted = true }
    Keys.onBacktabPressed: { detail.backtabFrom(null); event.accepted = true }
    function focusStops() {
        const stops = []
        if (detail.editable) {
            stops.push(detailEditButton)
            if (detailMoveButton.visible)
                stops.push(detailMoveButton)
            stops.push(detailDeleteButton)
        }
        stops.push(detailClose)
        return stops
    }
    // exo-review finding 3 on #1007 (comment 4732150297): the card caps its
    // height to the page and the body scrolls, so a long location pushes the
    // editing actions below the fold. forceActiveFocus() alone would move focus
    // to a control the user cannot see, so every stop is revealed inside the
    // scroller first. ScrollView's contentItem is a Flickable (Qt docs); it is
    // read through a dynamic lookup because Pane types it as QQuickItem.
    function revealInScroller(stop) {
        const flick = scroller.contentItem
        if (!stop || !flick || flick.contentY === undefined)
            return
        const viewport = flick.height
        const total = flick.contentHeight
        if (!(viewport > 0) || !(total > viewport))
            return
        const top = stop.mapToItem(flick, 0, 0).y
        let shift = 0
        if (top < 0)
            shift = top
        else if (top + stop.height > viewport)
            shift = top + stop.height - viewport
        if (shift === 0)
            return
        const limit = Math.max(0, total - viewport)
        flick.contentY = Math.max(0, Math.min(limit, flick.contentY + shift))
    }

    function tabFrom(current) {
        const stops = detail.focusStops()
        if (!current) { detail.revealInScroller(stops[0]); stops[0].forceActiveFocus(); return }
        const i = stops.indexOf(current)
        if (i < 0 || i === stops.length - 1)
            detail.forceActiveFocus() // from Close: wrap back to the card root
        else {
            detail.revealInScroller(stops[i + 1])
            stops[i + 1].forceActiveFocus()
        }
    }
    function backtabFrom(current) {
        const stops = detail.focusStops()
        if (!current) {
            const last = stops[stops.length - 1]
            detail.revealInScroller(last)
            last.forceActiveFocus()
            return
        }
        const i = stops.indexOf(current)
        if (i <= 0)
            detail.forceActiveFocus()
        else {
            detail.revealInScroller(stops[i - 1])
            stops[i - 1].forceActiveFocus()
        }
    }
    // Focus cue for the card root (a plain Rectangle paints no focus visual):
    // a 2 px accent ring while the card or its Close control holds the focus.
    // (QQuickItem has no containsFocus property in Qt 6.10 - verified against
    // QtQuick/plugins.qmltypes - so the two in-card stops are listed.)
    Rectangle {
        objectName: "calendarDetailFocusRing"
        anchors.fill: parent
        radius: detail.radius
        color: "transparent"
        border.width: 2
        border.color: detail.colors["accent"]
        visible: detail.activeFocus || detailClose.activeFocus
                 || detailEditButton.activeFocus || detailMoveButton.activeFocus
                 || detailDeleteButton.activeFocus
    }

    // Fallback width when the rows are all short: keep a readable card.
    readonly property real implicitChildrenWidth: 320

    function isAllDay(ev) {
        return ev.allDay === true
    }
    function instantText(ev) {
        if (isAllDay(ev))
            return Qt.formatDate(new Date(String(ev.day) + "T00:00:00"), "ddd, dd.MM.yyyy")
        const rawStart = String(ev.startUtc || "")
        if (rawStart.length === 0)
            return Qt.formatDate(new Date(String(ev.day) + "T00:00:00"), "ddd, dd.MM.yyyy")
                   + " " + String(ev.start) + " - " + String(ev.end)
        const start = new Date(rawStart)
        const text = Qt.formatDate(start, "ddd, dd.MM.yyyy") + " "
                   + Qt.formatTime(start, "HH:mm")
        const rawEnd = String(ev.endUtc || "")
        if (rawEnd.length === 0)
            return text
        const end = new Date(rawEnd)
        if (Qt.formatDate(end, "yyyy-MM-dd") === Qt.formatDate(start, "yyyy-MM-dd"))
            return text + " - " + Qt.formatTime(end, "HH:mm")
        // #1006: cross-midnight interval - the end needs both its date and
        // clock; Qt.formatDate does not understand time tokens and used to
        // render the literal "HH:mm" here.
        return text + " - " + Qt.formatDate(end, "dd.MM") + " " + Qt.formatTime(end, "HH:mm")
    }

    ScrollView {
        id: scroller
        objectName: "calendarDetailScroller"
        anchors.fill: parent
        anchors.margins: 16
        clip: true
        padding: 0
        contentWidth: availableWidth
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

        ColumnLayout {
            id: contentColumn
            width: scroller.availableWidth
            spacing: 10

        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Label {
                objectName: "calendarDetailTitle"
                // #879 lesson: a fill child beside a sibling needs the zero
                // minimum or its implicit width wins and elide never engages.
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                text: String(detail.event.title || "") .length > 0
                      ? String(detail.event.title) : qsTr("(untitled)")
                // Review on #907: server-supplied strings render as PLAIN
                // text only - AutoText would interpret rich-text markup and
                // could fetch remote images on the viewer's client.
                textFormat: Text.PlainText
                color: detail.colors["text-primary"]
                font.pixelSize: 16
                font.bold: true
                elide: Text.ElideRight
            }
            Button {
                id: detailClose
                objectName: "calendarDetailClose"
                text: "\u00d7"
                flat: true
                Keys.onTabPressed: { detail.tabFrom(detailClose); event.accepted = true }
                Keys.onBacktabPressed: { detail.backtabFrom(detailClose); event.accepted = true }
                onClicked: detail.closed()
            }
        }

        Label {
            objectName: "calendarDetailTime"
            Layout.fillWidth: true
            text: detail.instantText(detail.event)
            textFormat: Text.PlainText
            color: detail.colors["text-muted"]
        }

        // Location row: the contract asks for a graceful empty state.
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 2
            Label {
                objectName: "calendarDetailLocationLabel"
                text: qsTr("Location")
                color: detail.colors["text-muted"]
                font.pixelSize: 12
            }
            Label {
                objectName: "calendarDetailLocation"
                Layout.fillWidth: true
                text: String(detail.event.location || "").length > 0
                      ? String(detail.event.location) : qsTr("No location specified")
                // Plain text only for event-supplied content (#907 review).
                textFormat: Text.PlainText
                color: String(detail.event.location || "").length > 0
                       ? detail.colors["text-primary"] : detail.colors["text-muted"]
                // Text.Wrap, not WordWrap: a URL-like unbreakable token must
                // break within the available width - the scroller keeps
                // horizontal scrolling off, so WordWrap would clip it
                // unreadable (#907 review round 2).
                wrapMode: Text.Wrap
            }
        }

        // Participants: first three names, the rest collapse to "+N more".
        ColumnLayout {
            visible: detail.showParticipants
            Layout.fillWidth: true
            spacing: 2
            Label {
                objectName: "calendarDetailParticipantsHeader"
                text: qsTr("Participants")
                color: detail.colors["text-muted"]
                font.pixelSize: 12
            }
            Repeater {
                objectName: "calendarDetailParticipantRows"
                model: {
                    const people = detail.event.participants || []
                    return people.slice(0, 3)
                }
                delegate: Label {
                    required property var modelData
                    required property int index
                    objectName: "calendarDetailParticipant-" + index
                    Layout.fillWidth: true
                    text: String(modelData)
                    // Plain text only for event-supplied content (#907 review).
                    textFormat: Text.PlainText
                    color: detail.colors["text-primary"]
                    elide: Text.ElideRight
                }
            }
            Label {
                objectName: "calendarDetailParticipantsOverflow"
                visible: (detail.event.participants || []).length > 3
                text: qsTr("+%1 more").arg((detail.event.participants || []).length - 3)
                color: detail.colors["text-muted"]
            }
        }
        Flow {
            visible: detail.editable
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            Layout.preferredWidth: 0
            spacing: 6
            Button {
                id: detailEditButton
                objectName: "calendarDetailEdit"
                text: qsTr("Edit meeting")
                Keys.onTabPressed: { detail.tabFrom(detailEditButton); event.accepted = true }
                Keys.onBacktabPressed: { detail.backtabFrom(detailEditButton); event.accepted = true }
                onClicked: detail.editRequested()
            }
            Button {
                id: detailMoveButton
                objectName: "calendarDetailMove"
                visible: detail.movable
                text: qsTr("Move meeting")
                Keys.onTabPressed: { detail.tabFrom(detailMoveButton); event.accepted = true }
                Keys.onBacktabPressed: { detail.backtabFrom(detailMoveButton); event.accepted = true }
                onClicked: detail.moveRequested()
            }
            Button {
                id: detailDeleteButton
                objectName: "calendarDetailDelete"
                text: qsTr("Delete meeting")
                Keys.onTabPressed: { detail.tabFrom(detailDeleteButton); event.accepted = true }
                Keys.onBacktabPressed: { detail.backtabFrom(detailDeleteButton); event.accepted = true }
                palette.buttonText: detail.colors["danger"]
                onClicked: detail.deleteRequested()
            }
        }
        }
    }
}
