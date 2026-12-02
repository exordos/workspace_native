pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls

Item {
    id: week
    objectName: "calendarWeekGrid"
    required property var colors
    required property string localeName
    required property var dates
    required property var eventsForDate
    required property var eventColor
    signal eventActivated(var event, var source)
    readonly property int todayColumn: dates.findIndex(date =>
        Qt.formatDate(date, "yyyy-MM-dd") === Qt.formatDate(new Date(), "yyyy-MM-dd"))
    readonly property real gutter: 42
    readonly property real columnWidth: Math.max(1, (width - gutter) / 7)
    readonly property real hourHeight: Math.max(44, (height - header.height - allDayScroll.height) / 10)
    readonly property var days: dates.map(date => arrange(eventsForDate(date), Qt.formatDate(date, "yyyy-MM-dd")))
    readonly property int firstHour: Math.min(8, ...days.map(day => day.timed.length
        ? Math.floor(day.timed[0].start / 60) : 8))

    function minutes(time) {
        const parts = String(time).split(":")
        return Math.max(0, Math.min(1440, (Number(parts[0]) || 0) * 60 + (Number(parts[1]) || 0)))
    }

    // A chain of overlapping intervals shares a column count. Adjacent meetings
    // reuse the full day width as soon as the previous group has ended.
    function arrange(events, date) {
        const allDay = []
        const timed = []
        for (const event of events) {
            if (event.allDay) {
                allDay.push(event)
                continue
            }
            const start = event.day < date ? 0 : minutes(event.start)
            const endDate = event.endUtc ? Qt.formatDate(new Date(event.endUtc), "yyyy-MM-dd")
                                         : (event.lastDay || event.day)
            let end = endDate > date ? 1440 : minutes(event.end)
            if (end <= start && event.day === date && endDate === date && event.startUtc && event.endUtc) {
                // The displayed wall clock repeats an hour when daylight saving time ends.
                const elapsed = (Date.parse(event.endUtc) - Date.parse(event.startUtc)) / 60000
                if (elapsed > 0)
                    end = Math.min(1440, start + elapsed)
            }
            timed.push({event, start, end: Math.max(start + 1, end), lane: 0, lanes: 1})
        }
        timed.sort((a, b) => a.start - b.start || b.end - a.end)
        let first = 0
        while (first < timed.length) {
            const ends = []
            let last = first
            let groupEnd = timed[first].end
            while (last < timed.length && (last === first || timed[last].start < groupEnd)) {
                const item = timed[last++]
                const free = ends.findIndex(end => end <= item.start)
                item.lane = free < 0 ? ends.length : free
                ends[item.lane] = item.end
                groupEnd = Math.max(groupEnd, item.end)
            }
            for (let i = first; i < last; ++i)
                timed[i].lanes = ends.length
            first = last
        }
        return {timed, allDay}
    }

    function reveal(chip, viewport) {
        const top = chip.mapToItem(viewport.contentItem, 0, 0).y
        if (top < viewport.contentY || chip.height >= viewport.height) {
            viewport.contentY = Math.min(top, Math.max(0, viewport.contentHeight - viewport.height))
            if (viewport === scroll) scroll.userAnchored = true
        } else if (top + chip.height > viewport.contentY + viewport.height) {
            viewport.contentY = top + chip.height - viewport.height
            if (viewport === scroll) scroll.userAnchored = true
        }
    }

    // Review on #1007 (finding 4732074646): the page's close-fallback needs an
    // instantiated visible chip. Repeater delegates are invisible to
    // findChild/findChildren (their QObject parent is the creation QQmlContext,
    // the known test-seam trap), so walk the visual children here instead.
    function firstVisibleChip(startItem) {
        const root = startItem === undefined ? week : startItem
        for (let i = 0; i < root.children.length; ++i) {
            const child = root.children[i]
            if (String(child.objectName).indexOf("weekChip-") === 0
                && child.visible && child.width > 0 && child.height > 0)
                return child
            const deep = week.firstVisibleChip(child)
            if (deep)
                return deep
        }
        return null
    }

    component EventChip: Label {
        id: chip
        required property var event
        objectName: "weekChip-" + event.uuid
        text: event.title
        textFormat: Text.PlainText
        elide: Text.ElideRight
        clip: true
        leftPadding: 7
        rightPadding: 4
        topPadding: 3
        verticalAlignment: Text.AlignTop
        color: week.colors["text-primary"]
        activeFocusOnTab: true
        onActiveFocusChanged: if (activeFocus) week.reveal(chip, event.allDay ? allDayScroll : scroll)
        Accessible.role: Accessible.Button
        Accessible.name: event.allDay ? text : event.start + " – " + event.end + " " + text
        Accessible.onPressAction: week.eventActivated(chip.event, chip)
        Keys.onSpacePressed: week.eventActivated(chip.event, chip)
        Keys.onReturnPressed: week.eventActivated(chip.event, chip)
        background: Rectangle {
            radius: 8
            color: Qt.tint(week.colors["bg-elevated"], Qt.alpha(week.eventColor(chip.event.calendar), 0.30))
            border.color: week.colors["text-primary"]
            border.width: chip.activeFocus ? 2 : 0
        }
        FontMetrics { id: chipMetrics; font: chip.font }
        Label {
            objectName: "weekTimeRange"
            visible: !chip.event.allDay && chip.height >= chipMetrics.height + 16
            anchors { left: parent.left; right: parent.right; top: parent.top; topMargin: chipMetrics.height + 3 }
            leftPadding: chip.leftPadding
            rightPadding: chip.rightPadding
            text: chip.event.start + " – " + chip.event.end
            textFormat: Text.PlainText
            elide: Text.ElideRight
            font.pixelSize: 10
            color: week.colors["text-secondary"]
        }
        TapHandler { onTapped: week.eventActivated(chip.event, chip) }
    }

    Row {
        id: header
        x: week.gutter
        Repeater {
            model: 7
            delegate: Label {
                required property int index
                width: week.columnWidth
                height: 36
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
                font.pixelSize: 15
                font.weight: Font.DemiBold
                // The section is fed dates only once visible (#924 gate), so the
                // header must survive the hidden pre-incubation pass with empty dates.
                text: week.dates[index] ? Qt.locale(week.localeName).toString(week.dates[index], "d ddd") : ""
                color: index === week.todayColumn
                    ? week.colors["accent"] : week.colors["text-primary"]
                elide: Text.ElideRight
            }
        }
    }

    Flickable {
        id: allDayScroll
        objectName: "calendarWeekAllDay"
        anchors { top: header.bottom; left: parent.left; right: parent.right }
        height: Math.min(contentHeight, Math.max(0, week.height - header.height) / 3)
        contentWidth: width
        contentHeight: allDayRow.height
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar {}
        Row {
            id: allDayRow
            x: week.gutter
            Repeater {
                model: 7
                delegate: Column {
                    id: heading
                    required property int index
                    width: week.columnWidth
                    Repeater {
                        model: week.days[heading.index] ? week.days[heading.index].allDay : []
                        delegate: EventChip {
                            required property var modelData
                            event: modelData
                            width: heading.width - 2
                            height: 20
                        }
                    }
                }
            }
        }
    }

    Flickable {
        id: scroll
        objectName: "calendarWeekTimeline"
        anchors { top: allDayScroll.bottom; bottom: parent.bottom; left: parent.left; right: parent.right }
        clip: true
        contentWidth: width
        contentHeight: week.hourHeight * 24
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar {}
        function showWorkingDay() {
            userAnchored = false
            programmaticMove = true
            contentY = Math.min(week.firstHour * week.hourHeight, Math.max(0, contentHeight - height))
            programmaticMove = false
        }
        // #986: the working-day default applies on week entry only. Once the
        // user scrolled or moved keyboard focus, the logical top time must
        // survive same-week event replacements that shift the earliest hour.
        // A scrollbar drag writes contentY directly without firing
        // movementStarted (#1013 review), so mark the anchor on any contentY
        // change that does not come from our own programmatic paths instead.
        property bool userAnchored: false
        property bool programmaticMove: false
        onVisibleChanged: if (visible) Qt.callLater(showWorkingDay)
        onContentYChanged: if (!programmaticMove) userAnchored = true
        Connections {
            target: week
            function onDatesChanged() { scroll.showWorkingDay() }
            function onFirstHourChanged() { if (!scroll.userAnchored) scroll.showWorkingDay() }
        }
        Repeater {
            model: 24
            delegate: Item {
                required property int index
                y: index * week.hourHeight
                width: scroll.width
                height: week.hourHeight
                Rectangle { x: week.gutter; width: parent.width - x; height: 1; color: week.colors["border-subtle"] }
                Label {
                    width: week.gutter - 3
                    text: String(parent.index).padStart(2, "0") + ":00"
                    font.pixelSize: 11
                    color: week.colors["text-muted"]
                }
            }
        }
        Row {
            x: week.gutter
            Repeater {
                objectName: "weekColumns"
                model: 7
                delegate: Item {
                    id: column
                    required property int index
                    width: week.columnWidth
                    height: scroll.contentHeight
                    Rectangle {
                        width: 1
                        height: parent.height
                        color: column.index === week.todayColumn ? week.colors["accent"] : week.colors["border-subtle"]
                    }
                    Repeater {
                        model: week.days[column.index] ? week.days[column.index].timed : []
                        delegate: EventChip {
                            required property var modelData
                            event: modelData.event
                            x: 2 + modelData.lane * column.width / modelData.lanes
                            y: modelData.start * week.hourHeight / 60
                            width: Math.max(1, column.width / modelData.lanes - 3)
                            height: Math.max(1, (modelData.end - modelData.start) * week.hourHeight / 60 - 1)
                        }
                    }
                }
            }
        }
    }
}
