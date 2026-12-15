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
    // 3.3: emitted when a settled user gesture centres a flanking slot; the
    // page shifts selectedDate by whole weeks and the strip re-centres so the
    // dates keep their screen position (the reference recenter handoff).
    signal weekShifted(int weeks)
    readonly property int todayColumn: dates.findIndex(date =>
        Qt.formatDate(date, "yyyy-MM-dd") === Qt.formatDate(new Date(), "yyyy-MM-dd"))
    readonly property real gutter: 42
    readonly property real hourHeight: Math.max(44, (height - header.height - allDayScroll.height) / 10)
    // Issue #1604 (design docs/NATIVE_DESKTOP_CALENDAR_WEEK_SCROLL.md 3.2):
    // the week band is a horizontal strip of five week slots; the active week
    // sits in the centre slot and the flanking slots render the adjacent weeks
    // the page already fetched (3.1). A slot is weekWidth wide; under the
    // reference minimum (606 px of columns) the strip scrolls horizontally
    // instead of squeezing columns.
    readonly property int slotCount: 5
    readonly property int centerSlot: 2
    readonly property real weekWidth: Math.max(width, gutter + 606)
    readonly property real usableColumns: weekWidth - gutter
    // Weekday columns share 1.85 units each, weekend columns 1 unit, with the
    // reference floors 94/68 px. Flooring the weekends first and distributing
    // the rest keeps the seven columns summing to usableColumns exactly
    // (the 606 px minimum is 5*94 + 2*68).
    readonly property real weekendWidth: Math.max(68, usableColumns / 11.25)
    readonly property real weekdayWidth: (usableColumns - 2 * weekendWidth) / 5
    readonly property var stripDates: dates.length ? buildStripDates() : []
    readonly property var stripDays: stripDates.map(date => date
        ? arrange(eventsForDate(date), Qt.formatDate(date, "yyyy-MM-dd")) : null)
    readonly property int firstHour: Math.min(8, ...stripDays.map(day => day && day.timed.length
        ? Math.floor(day.timed[0].start / 60) : 8))
    readonly property int todayGlobal: stripDates.findIndex(date => date
        && Qt.formatDate(date, "yyyy-MM-dd") === Qt.formatDate(new Date(), "yyyy-MM-dd"))

    // #924/#986 interplay: a page-side selectedDate change that comes from a
    // settled strip gesture must NOT re-run the working-day auto-anchor
    // (3.4) - the page flags those shifts here and the timeline guard below
    // consumes the flag exactly once.
    property bool stripDrivenShift: false

    function buildStripDates() {
        const out = []
        for (let slot = 0; slot < slotCount; ++slot) {
            const shift = (slot - centerSlot) * 7
            for (let day = 0; day < 7; ++day)
                out.push(shiftDate(dates[day], shift))
        }
        return out
    }

    function shiftDate(d, days) {
        const r = new Date(d.getTime())
        r.setDate(r.getDate() + days)
        return r
    }

    function isWeekend(date) {
        // The section is fed JS Date values (the page builds them with new Date),
        // so read the weekday through the Date API rather than Qt helpers.
        return date && (date.getDay() === 0 || date.getDay() === 6)
    }

    // The hidden-incubation gate (#924) feeds an empty dates array while the
    // section sits in an inactive StackLayout index; cells then keep uniform
    // widths so the fixed-model delegates are laid out for the real dates.
    function columnWidthFor(date) {
        if (!date)
            return Math.max(1, usableColumns / 7)
        return isWeekend(date) ? weekendWidth : weekdayWidth
    }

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

    // 3.2: one horizontal Flickable carries header, all-day row and timeline
    // side by side; each slot reserves its own gutter space so the sticky
    // gutter overlay below always covers the active slot's hour labels.
    Flickable {
        id: weekStrip
        objectName: "calendarWeekStrip"
        anchors.fill: parent
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        contentWidth: week.slotCount * week.weekWidth
        contentHeight: height
        activeFocusOnTab: true
        // 3.3: the settle oracle fires on drag/flick end OR a 140 ms quiet
        // window on contentX (the SCROLL_END_DELAY analogue, which also covers
        // wheel and trackpad momentum). A settled strip snaps contentX to the
        // nearest slot boundary (the scroll-snap: x analogue); if the centred
        // slot is not the middle one the component hands the shift to the page
        // exactly once per gesture.
        property bool gesturePending: false
        function settle() {
            if (!width || week.weekWidth <= 0 || snapAnimation.running)
                return
            const nearest = Math.max(0, Math.min(week.slotCount - 1,
                Math.round(contentX / week.weekWidth)))
            if (Math.abs(contentX - nearest * week.weekWidth) > 0.5) {
                snapAnimation.to = nearest * week.weekWidth
                snapAnimation.start()
            }
            if (nearest === week.centerSlot) {
                gesturePending = false
                return
            }
            if (!gesturePending)
                return
            gesturePending = false
            week.weekShifted(nearest - week.centerSlot)
        }
        function recenter() {
            if (width > 0) {
                snapAnimation.stop()
                contentX = week.centerSlot * week.weekWidth
            }
        }
        PropertyAnimation {
            id: snapAnimation
            target: weekStrip
            property: "contentX"
            duration: 160
            // Safety net: if a gesture was still pending when the snap ended
            // (the quiet timer fired mid-animation and was skipped), evaluate
            // the parked position now.
            onFinished: if (weekStrip.gesturePending) weekStrip.settle()
        }
        // The quiet timer must not fire while a snap animation is still
        // gliding (#986 flick-settle family): steps do not restart it, settle
        // ignores a running animation, and the animation's onFinished net
        // evaluates the parked value, so settle() only ever reads a stop.
        Timer {
            id: settleTimer
            interval: 140
            onTriggered: weekStrip.settle()
        }
        onContentXChanged: {
            if (!snapAnimation.running)
                settleTimer.restart()
        }
        onDragEnded: { weekStrip.gesturePending = true; settleTimer.restart() }
        onFlickEnded: { weekStrip.gesturePending = true; settleTimer.restart() }
        // 3.5: arrows walk whole weeks while the strip holds focus.
        Keys.onLeftPressed: (mouse) => {
            if (week.stripDates.length) {
                week.stripDrivenShift = true
                week.weekShifted(-1)
                mouse.accepted = true
            }
        }
        Keys.onRightPressed: (mouse) => {
            if (week.stripDates.length) {
                week.stripDrivenShift = true
                week.weekShifted(1)
                mouse.accepted = true
            }
        }
        // Active-week changes (prev/next, mini calendar, date pick, and the
        // handoff of a settled gesture) always land on the centre slot; the
        // re-instantiated dates then keep the screen x they had in the
        // flanking slot.
        Component.onCompleted: Qt.callLater(recenter)
        onWidthChanged: Qt.callLater(recenter)

        Item {
            id: header
            objectName: "calendarWeekHeader"
            width: weekStrip.contentWidth
            height: 36
            Repeater {
                model: week.slotCount
                delegate: Row {
                    id: slotHeader
                    required property int index
                    x: index * week.weekWidth + week.gutter
                    Repeater {
                        model: 7
                        delegate: Label {
                            required property int day
                            readonly property int global: slotHeader.index * 7 + day
                            readonly property var date: week.stripDates[global]
                            width: week.columnWidthFor(date)
                            height: 36
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                            font.pixelSize: 15
                            font.weight: Font.DemiBold
                            // The section is fed dates only once visible (#924 gate), so the
                            // header must survive the hidden pre-incubation pass with empty dates.
                            text: date ? Qt.locale(week.localeName).toString(date, "d ddd") : ""
                            color: global === week.todayGlobal
                                ? week.colors["accent"] : week.colors["text-primary"]
                            elide: Text.ElideRight
                        }
                    }
                }
            }
        }

        Flickable {
            id: allDayScroll
            objectName: "calendarWeekAllDay"
            y: header.height
            width: weekStrip.contentWidth
            height: Math.min(contentHeight, Math.max(0, week.height - header.height) / 3)
            contentWidth: width
            contentHeight: childrenRect.height
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            Repeater {
                model: week.slotCount
                delegate: Row {
                    id: slotAllDay
                    required property int index
                    x: index * week.weekWidth + week.gutter
                    Repeater {
                        model: 7
                        delegate: Column {
                            id: heading
                            required property int day
                            readonly property int global: slotAllDay.index * 7 + day
                            width: week.columnWidthFor(week.stripDates[global])
                            Repeater {
                                model: week.stripDays[heading.global] ? week.stripDays[heading.global].allDay : []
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
        }

        Flickable {
            id: scroll
            objectName: "calendarWeekTimeline"
            y: header.height + allDayScroll.height
            width: weekStrip.contentWidth
            height: Math.max(0, week.height - y)
            clip: true
            contentWidth: width
            contentHeight: week.hourHeight * 24
            boundsBehavior: Flickable.StopAtBounds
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
                function onDatesChanged() {
                    // Any active-week change re-centres the strip in this same
                    // pass, so the re-instantiated dates keep their screen x
                    // (3.3). A strip-driven shift must not re-run the
                    // working-day anchor (3.4); consume the flag exactly once.
                    if (week.stripDrivenShift) {
                        week.stripDrivenShift = false
                        weekStrip.recenter()
                        return
                    }
                    weekStrip.recenter()
                    scroll.showWorkingDay()
                }
                function onFirstHourChanged() { if (!scroll.userAnchored) scroll.showWorkingDay() }
            }
            Repeater {
                model: week.slotCount
                delegate: Item {
                    id: slotBand
                    required property int index
                    x: index * week.weekWidth
                    width: week.weekWidth
                    height: scroll.contentHeight
                    Repeater {
                        model: 24
                        delegate: Rectangle {
                            required property int hour
                            y: hour * week.hourHeight
                            x: week.gutter
                            width: slotBand.width - week.gutter
                            height: 1
                            color: week.colors["border-subtle"]
                        }
                    }
                    Row {
                        x: week.gutter
                        Repeater {
                            objectName: slotBand.index === week.centerSlot ? "weekColumns" : ""
                            model: 7
                            delegate: Item {
                                id: column
                                required property int index
                                readonly property int global: slotBand.index * 7 + index
                                width: week.columnWidthFor(week.stripDates[column.global])
                                height: scroll.contentHeight
                                Rectangle {
                                    width: 1
                                    height: parent.height
                                    color: column.global === week.todayGlobal
                                        ? week.colors["accent"] : week.colors["border-subtle"]
                                }
                                Repeater {
                                    model: week.stripDays[column.global] ? week.stripDays[column.global].timed : []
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
        }
    }

    // 3.2: the hour gutter is a left-pinned overlay above the strip; its labels
    // track the vertical scroll so they stay put while the strip slides under
    // them horizontally.
    Item {
        id: gutterOverlay
        objectName: "calendarWeekGutter"
        x: 0
        y: scroll.y
        width: week.gutter
        height: scroll.height
        clip: true
        Rectangle { anchors.fill: parent; color: week.colors["bg"] }
        Repeater {
            model: 24
            delegate: Label {
                required property int hour
                y: hour * week.hourHeight - scroll.contentY
                width: week.gutter - 3
                text: String(hour).padStart(2, "0") + ":00"
                font.pixelSize: 11
                color: week.colors["text-muted"]
            }
        }
    }

    // The vertical scroll bars live on the week root (not inside the strip) so
    // they stay pinned to the viewport edge while the strip content is 5 slots
    // wide; dragging them writes contentY, which #1013 already marks as a
    // user anchor.
    ScrollBar {
        id: timelineScrollBar
        orientation: Qt.Vertical
        policy: scroll.contentHeight > scroll.height && scroll.height > 0
            ? ScrollBar.AsNeeded : ScrollBar.AlwaysOff
        x: week.width - width
        y: scroll.y
        height: scroll.height
        size: scroll.contentHeight > 0 ? Math.min(1, scroll.height / scroll.contentHeight) : 1
        position: scroll.contentHeight > 0 ? scroll.contentY / scroll.contentHeight : 0
        onPositionChanged: scroll.contentY = position * scroll.contentHeight
    }
    ScrollBar {
        id: allDayScrollBar
        orientation: Qt.Vertical
        policy: allDayScroll.contentHeight > allDayScroll.height
            && allDayScroll.height > 0 ? ScrollBar.AsNeeded : ScrollBar.AlwaysOff
        x: week.width - width
        y: allDayScroll.y
        height: allDayScroll.height
        size: allDayScroll.contentHeight > 0
            ? Math.min(1, allDayScroll.height / allDayScroll.contentHeight) : 1
        position: allDayScroll.contentHeight > 0
            ? allDayScroll.contentY / allDayScroll.contentHeight : 0
        onPositionChanged: allDayScroll.contentY = position * allDayScroll.contentHeight
    }
}
