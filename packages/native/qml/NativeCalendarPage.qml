pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

FocusScope {
    id: page
    objectName: "nativeCalendarPage"

    required property var colors
    property var events: []
    required property var calendarActions
    readonly property var personalCalendars: calendars.filter(row => row.personalWritable)
    readonly property var formCalendars: sampleMode
        ? [{ key: "work", label: qsTr("Work") }, { key: "personal", label: qsTr("Personal") }] : personalCalendars
    required property var calendars
    required property bool sampleMode
    required property var saveSampleMeeting
    required property var deleteSampleMeeting
    signal sampleModeRequested(bool enabled)
    onSampleModeChanged: {
        detailEvent = null
        hiddenCalendars = []
    }
    onCalendarsChanged: {
        if (!sampleMode) {
            const ids = calendars.map(row => row.key)
            hiddenCalendars = hiddenCalendars.filter(id => ids.indexOf(id) >= 0)
        }
    }
    onEventsChanged: {
        if (detailEvent)
            detailEvent = events.find(row => row.uuid === detailEvent.uuid) || null
    }
    property date selectedDate: new Date()
    property string viewMode: "day"
    property bool loading: false
    property bool error: false
    property var hiddenCalendars: []
    property string uiLocale: "en"
    readonly property bool wideLayout: width >= 1060
    // #1478 (docs/NATIVE_DESKTOP_CALENDAR_RESIZABLE_PANELS.md): the reference
    // resize model - a stored preferred width (0 = unset) re-clamped every
    // relayout against viewport-aware bounds (sidebar-width.hook.ts). The
    // stored value round-trips through NativePreferences so widths persist
    // across page re-entry and restarts; window resizes re-clamp automatically
    // because these bindings re-read page width.
    property var preferences: null
    readonly property real panelMinimum: 208
    readonly property real panelMaximum: Math.max(208, Math.min(600, Math.round(width * 0.4)))
    readonly property real sidebarDefaultWidth: Math.max(208, Math.min(260, Math.round(width * 0.1651)))
    // Reference default: "match the fixed right panel width in the messenger".
    readonly property real agendaDefaultWidth: 315
    function clampPanelWidth(value) {
        return Math.min(panelMaximum, Math.max(panelMinimum, Math.round(value)))
    }
    readonly property real sidebarWidth: clampPanelWidth(
        preferences && preferences.calendarSidebarPreferredWidth > 0
            ? preferences.calendarSidebarPreferredWidth : sidebarDefaultWidth)
    readonly property real agendaWidth: clampPanelWidth(
        preferences && preferences.calendarAgendaPreferredWidth > 0
            ? preferences.calendarAgendaPreferredWidth : agendaDefaultWidth)
    readonly property bool dockedDetail: wideLayout && detailEvent !== null
    property bool pastAgenda: false

    function calendarColor(key) {
        const rows = sampleMode ? formCalendars : calendars;
        const index = rows.findIndex(row => row.key === key);
        const tokens = ["indicator-purple", "indicator-blue", "indicator-green",
                        "indicator-red", "indicator-orange", "indicator-yellow"];
        return colors[tokens[Math.max(0, index) % tokens.length]];
    }

    function agendaRows() {
        const first = calDate(shiftDate(selectedDate, pastAgenda ? -6 : 0));
        const last = calDate(shiftDate(selectedDate, pastAgenda ? -1 : 6));
        const rows = visibleEvents(first, last).map(event => {
            const day = String(event.day) < first ? first : String(event.day);
            return Object.assign({}, event, {
                agendaDay: day,
                agendaStart: agendaDayStart(event, day),
                agendaRange: agendaDayRange(event, day)
            });
        });
        rows.sort((a, b) => a.agendaDay.localeCompare(b.agendaDay)
            || a.agendaStart.localeCompare(b.agendaStart));
        const counts = new Map();
        for (const row of rows)
            counts.set(row.agendaDay, (counts.get(row.agendaDay) ?? 0) + 1);
        let previous = "";
        return rows.map(row => {
            const heading = row.agendaDay !== previous;
            previous = row.agendaDay;
            return Object.assign(row, { dayHeading: heading
                ? qsTr("%1 (%2)").arg(agendaDayLabel(row.agendaDay)).arg(counts.get(row.agendaDay)) : "" });
        });
    }

    function agendaDayLabel(day) {
        if (day === calDate(new Date())) return qsTr("Today");
        if (day === calDate(shiftDate(new Date(), 1))) return qsTr("Tomorrow");
        return Qt.locale(uiLocale).toString(new Date(day + "T12:00:00"), "dddd, d MMMM");
    }


    // Localized full date for keyboard-focus announced cell names (#925).
    // Pattern-per-language follows the Main.qml date-label precedent;
    // QLocale is not exposed as a QML type, so enum formats are not
    // reachable from QML.
    function monthLabel(date) {
        const locale = Qt.locale(uiLocale);
        const month = locale.standaloneMonthName(date.getMonth());
        return month.charAt(0).toUpperCase() + month.slice(1) + " " + date.getFullYear();
    }

    function localizedCellDate(d) {
        const pattern = uiLocale === "ru" ? "dddd, d MMMM yyyy" : "dddd, MMMM d, yyyy"
        return Qt.locale(uiLocale).toString(d, pattern)
    }

    function selectionDescription(grid) {
        if (!grid.activeFocus)
            return "";
        return grid.effectiveFocusIndex === grid.selectedGridIndex
            ? qsTr("Selected date") : qsTr("Date not selected");
    }
    // Event detail overlay (#907): the clicked event map, or null when closed.
    property var detailEvent: null
    // Issue #1007: the item that opened the detail overlay. Escape and the
    // Close control restore focus there when the card closes; if the row
    // disappeared (deleted / filtered out), the first visible agenda row
    // takes the focus instead.
    property var detailReturnFocus: null
    function openDetail(source, data) {
        page.detailReturnFocus = source
        page.detailEvent = data
    }
    function closeDetail() {
        const opener = page.detailReturnFocus
        page.detailReturnFocus = null
        page.detailEvent = null
        Qt.callLater(page.restoreAgendaFocus, opener)
    }

    function restoreAgendaFocus(opener) {
        if (!page.visible || page.detailEvent)
            return
        let target = null
        try {
            if (opener && opener.visible && opener.enabled)
                target = opener
        } catch (e) {
            target = null // the opener was destroyed while the card was open
        }
        if (!target)
            target = page.activeViewFocusTarget()
        target.forceActiveFocus()
    }
    // Review on #1007 (finding 4732074646): the fallback must come from the
    // ACTIVE view - the day agenda is hidden in week/month and the agenda
    // index-0 delegate is not necessarily instantiated (scrolled lists dispose
    // it), and focusing a hidden item silently drops the focus to null.
    function activeViewFocusTarget() {
        if (page.viewMode === "week") {
            const chip = calendarWeek.firstVisibleChip()
            if (chip)
                return chip
            return calendarWeek
        }
        if (page.viewMode === "month") {
            const row = monthAgendaList.itemAtIndex(0)
            if (row && row.visible)
                return row
            return monthAgendaList.visible && monthAgendaList.count > 0 ? monthAgendaList : monthGrid
        }
        const row = agendaList.itemAtIndex(0)
        if (row && row.visible)
            return row
        return agendaList
    }

    signal visibleWindowChanged(string from, string to)
    signal retryRequested()

    readonly property int dayMs: 86400000

    function calDate(d) {
        return Qt.formatDate(d, "yyyy-MM-dd");
    }
    function shiftDate(d, days) {
        const r = new Date(d.getTime());
        r.setDate(r.getDate() + days);
        return r;
    }
    function monthStart(d) {
        return new Date(d.getFullYear(), d.getMonth(), 1);
    }
    function weekStart(d) {
        const wd = (d.getDay() + 6) % 7; // Monday first
        return shiftDate(d, -wd);
    }
    function visibleEvents(fromDate, toDate) {
        const out = [];
        for (const ev of events) {
            if (hiddenCalendars.indexOf(String(ev.calendar)) >= 0)
                continue;
            if (String(ev.lastDay || ev.day) >= fromDate && String(ev.day) <= toDate)
                out.push(ev);
        }
        out.sort((a, b) => String(a.start).localeCompare(String(b.start)));
        return out;
    }
    function dayEvents() {
        const day = calDate(selectedDate);
        const list = visibleEvents(day, day);
        // #1006: a meeting that started on an earlier day continues into the
        // selected day, so the agenda orders and labels the SELECTED-DAY
        // interval - the continuation leads the morning meetings instead of
        // hiding behind its original evening clock. The detail card keeps
        // reading the original event, untouched.
        list.sort((a, b) => agendaDayStart(a, day).localeCompare(agendaDayStart(b, day)));
        // Exo-review CI finding: row bindings must only read modelData. If
        // they call page.agendaDay*(modelData, page.calDate(page.selectedDate)),
        // the extra page.selectedDate capture re-evaluates a dying delegate's
        // binding while its required modelData is already cleared, and the
        // TypeError ('day' of undefined) aborts unrelated window cases on
        // failOnWarning. Pre-computing the display strings here keeps the
        // rows' dependency set exactly the pre-#1006 shape (modelData only).
        return list.map(ev => Object.assign({}, ev, {
            agendaStart: agendaDayStart(ev, day),
            agendaRange: agendaDayRange(ev, day)
        }));
    }
    // #1006: the start of the event's intersection with the selected day
    // (both are HH:mm strings, so plain string compare orders them).
    function agendaDayStart(ev, day) {
        return String(ev.day) < day ? "00:00" : String(ev.start);
    }
    // #1006: the Day-agenda range of the event's portion inside the selected
    // day: 00:00 until the event ends on that day, or the whole selected day
    // when the meeting reaches past it.
    function agendaDayRange(ev, day) {
        if (String(ev.day) >= day)
            return String(ev.start) + " - " + String(ev.end);
        return "00:00 - " + (String(ev.lastDay || ev.day) > day ? "24:00" : String(ev.end));
    }
    // #925: whole-day difference between two dates (UTC math, DST-proof),
    // used by the grids to map a date to its cell index.
    function dayDiff(from, to) {
        return Math.round((Date.UTC(to.getFullYear(), to.getMonth(), to.getDate())
                          - Date.UTC(from.getFullYear(), from.getMonth(), from.getDate())) / 86400000);
    }
    function refreshWindow() {
        // Issue #1604 (docs/NATIVE_DESKTOP_CALENDAR_WEEK_SCROLL.md §3.1):
        // Day keeps its ±6-day window around the selection, while Week now
        // feeds the 5-slot strip: the active week plus two weeks on each
        // side - [weekStart - 14d, weekStart + 20d] inclusive, 35 days -
        // mirroring the reference getCalendarGridRanges (CALENDAR_WEEK_BUFFER=2)
        // so the incoming strip's adjacent slots render from the same fetch.
        if (viewMode === "day")
            visibleWindowChanged(calDate(shiftDate(selectedDate, -6)),
                                 calDate(shiftDate(selectedDate, 6)));
        else if (viewMode === "week")
            visibleWindowChanged(calDate(shiftDate(weekStart(selectedDate), -14)),
                                 calDate(shiftDate(weekStart(selectedDate), 20)));
        else {
            // Issue #911: the month grid renders a fixed 42-cell matrix that
            // starts at the leading week of the month, so the requested window
            // must span exactly those 42 cells - the leading/trailing rows
            // show adjacent-month days and events on them are real content.
            // #952 round 2 (finding 4722274186): the window spans the DISPLAYED
            // matrix - a keyboard rove past the matrix edge re-anchors the month,
            // and the newly shown cells must not render without their events.
            // Duplicate requests from a selection-driven re-anchor (which fires
            // both onSelectedDateChanged and onGridAnchorChanged) are dropped by
            // the controller-side in-flight / same-loaded-window guards in
            // requestCalendarWindow, exactly as other refresh seams already.
            // Round 3: recompute the anchor from the grids' plain state here.
            // monthGrid.gridAnchor is a binding that only re-evaluates on the
            // next polish pass, so reading it from onSelectedDateChanged saw a
            // stale month (diagnosed: adjacent-weeks at(2) window). The
            // expression below is gridAnchor's own definition, always fresh.
            const roved = monthGrid.focusDate !== null
                ? new Date(monthGrid.focusDate.getTime())
                : new Date(selectedDate.getTime());
            const monthFirst = monthStart(selectedDate);
            const anchorIdx = dayDiff(monthFirst, roved) + (monthFirst.getDay() + 6) % 7;
            const gridStart = weekStart(anchorIdx < 0 || anchorIdx >= 42
                ? monthStart(roved) : monthFirst);
            const matrixEnd = shiftDate(gridStart, 41);
            // #952 round 3 (finding 4722544596): the month agenda reads the
            // SELECTED date, so when the re-anchored matrix no longer covers
            // the selection (a rove that pulled the grid away from it), the
            // window extends across the gap - the union of two contiguous
            // spans is one span. The same-window controller guard keeps this
            // from adding requests while the selection is inside the matrix.
            const sel = new Date(selectedDate.getTime());
            const winFrom = sel.getTime() < gridStart.getTime() ? sel : gridStart;
            const winTo = sel.getTime() > matrixEnd.getTime() ? sel : matrixEnd;
            visibleWindowChanged(calDate(winFrom), calDate(winTo));
        }
    }
    onSelectedDateChanged: {
        pastAgenda = false;
        miniGrid.browsedMonth = null;
        refreshWindow();
    }
    onViewModeChanged: refreshWindow()

    Rectangle {
        anchors.fill: parent
        color: page.colors["bg"]
    }

    Rectangle {
        anchors.left: parent.left
        y: page.wideLayout ? 0 : header.y + header.height
        width: page.sidebarWidth
        height: parent.height - y
        color: page.colors["sidebar-bg"]
        radius: 8
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // The Calendar toolbar sits above the schedule beside the mini calendar.
        GridLayout {
            id: header
            objectName: "calendarHeader"
            Layout.fillWidth: true
            Layout.leftMargin: page.wideLayout ? page.sidebarWidth + 16 : 12
            Layout.rightMargin: page.dockedDetail ? page.agendaWidth + 12 : 12
            Layout.topMargin: 12
            Layout.bottomMargin: 4
            layoutDirection: Qt.RightToLeft
            columns: page.width - Layout.leftMargin - Layout.rightMargin >= tabRow.implicitWidth + dateNavigation.implicitWidth + columnSpacing ? 2 : 1
            columnSpacing: 8
            rowSpacing: 0

            RowLayout {
                id: tabRow
                Layout.fillWidth: true
                Layout.preferredHeight: 44
                spacing: 1
                Repeater {
                    id: viewTabs
                    objectName: "calendarViewTabs"
                    model: [{ key: "day", label: qsTr("Day") },
                            { key: "week", label: qsTr("Week") },
                            { key: "month", label: qsTr("Month") }]
                    delegate: CalendarButton {
                        id: viewTab
                        objectName: "viewTab" + modelData.key.charAt(0).toUpperCase()
                                    + modelData.key.slice(1)
                        required property var modelData
                        text: modelData.label
                        checkable: true
                        checked: page.viewMode === modelData.key
                        selected: checked
                        onClicked: page.viewMode = modelData.key
                    }
                }
                Item { Layout.fillWidth: true }
            }
            GridLayout {
                id: dateNavigation
                // #961 round 4: the expanded (sample-mode) row never fits a
                // narrow header cell, and this Qt build's box layouts never
                // shrink Controls below their implicit width (measured on
                // 6.10), so a single unwrapped row pushes calendarToday past
                // the window edge. Wrap into two rows when the stable
                // single-row sum of child implicit widths does not fit the
                // header cell; columns > children keeps the exact previous
                // single-row shape.
                readonly property real singleRowNeed:
                    calendarPrevButton.implicitWidth + dateTitle.implicitWidth
                    + calendarNextButton.implicitWidth + sampleToggle.implicitWidth
                    + todayButton.implicitWidth + 4 * columnSpacing
                // exo-review #1015 finding 4731484607: the Sample toggle may
                // reserve the full indicator + label footprint only when the
                // row that actually holds it has room for it; otherwise Qt 6.10
                // box layouts spill the row past the window edge instead of
                // shrinking the control (measured, #961 round 4). columns > 4
                // is the single-row shape (sample mode off, or a narrow header
                // never reached the wrap threshold); the wrapped shape places
                // the toggle in row 2 with create-meeting and Today.
                readonly property real sampleStretch:
                    sampleToggle.indicator.width + sampleToggle.spacing
                readonly property real wrappedRowNeed:
                    sampleToggle.implicitWidth + todayButton.implicitWidth + columnSpacing
                readonly property bool sampleStretchFits: columns > 4
                    ? singleRowNeed + sampleStretch <= header.width
                    : wrappedRowNeed + sampleStretch <= header.width
                columns: singleRowNeed > header.width ? 3 : 5
                columnSpacing: 8
                rowSpacing: 4
                Layout.maximumWidth: header.width
                Layout.preferredHeight: columns > 4 ? 48 : dateNavigation.implicitHeight
                Layout.alignment: Qt.AlignLeft
                CalendarNavigationButton {
                    id: calendarPrevButton
                    objectName: "calendarPrev"
                    help: qsTr("Previous")
                    rotation: 180
                    onClicked: {
                        if (page.viewMode === "day")
                            page.selectedDate = page.shiftDate(page.selectedDate, -1);
                        else if (page.viewMode === "week")
                            page.selectedDate = page.shiftDate(page.selectedDate, -7);
                        else
                            page.selectedDate = new Date(page.selectedDate.getFullYear(),
                                                         page.selectedDate.getMonth() - 1, 1);
                    }
                }
                Label {
                    id: dateTitle
                    objectName: "calendarDateTitle"
                    color: page.colors["text-primary"]
                    text: {
                        if (page.viewMode === "day")
                            return Qt.formatDate(page.selectedDate, "dd.MM.yyyy");
                        if (page.viewMode === "week")
                            return Qt.formatDate(page.weekStart(page.selectedDate), "dd.MM")
                                   + " - "
                                   + Qt.formatDate(page.shiftDate(page.weekStart(page.selectedDate), 6), "dd.MM.yyyy");
                        // #952 round 2 (finding 4722274191): same contract as the
                        // mini-calendar title - the header names the month the
                        // month grid displays, which a keyboard edge re-anchor
                        // moves independently of the selection.
                        return page.monthLabel(monthGrid.gridAnchor);
                    }
                }
                CalendarNavigationButton {
                    id: calendarNextButton
                    objectName: "calendarNext"
                    help: qsTr("Next")
                    onClicked: {
                        if (page.viewMode === "day")
                            page.selectedDate = page.shiftDate(page.selectedDate, 1);
                        else if (page.viewMode === "week")
                            page.selectedDate = page.shiftDate(page.selectedDate, 7);
                        else
                            page.selectedDate = new Date(page.selectedDate.getFullYear(),
                                                         page.selectedDate.getMonth() + 1, 1);
                    }
                }
                // Keep the sample action in the toolbar's keyboard order
                // while the create control is presented in the folder rail.
                CheckBox {
                    id: sampleToggle
                    objectName: "calendarSampleToggle"
                    // exo-review #1015 finding 4731484607: stretch the control
                    // to the full indicator + label footprint whenever the
                    // header has room, so the reserve is only paid from the
                    // elision budget when the header is narrow. The minimum
                    // stays at implicit (the text's natural width), so the
                    // narrow-window pins (ru-700) keep their geometry.
                    Layout.preferredWidth: implicitWidth
                                           + (dateNavigation.sampleStretchFits
                                              ? dateNavigation.sampleStretch : 0)
                    text: qsTr("Sample calendar")
                    enabled: !page.calendarActions.calendarWriting
                    // #1008: pure text metrics - decoupled from layout width,
                    // so the contentItem's implicitWidth below cannot loop.
                    TextMetrics {
                        id: sampleLabelMetrics
                        font: sampleToggle.font
                        text: sampleToggle.text
                    }
                    contentItem: Item {
                        // #1008: the Basic-style CheckBox lays a custom content
                        // over the indicator, so the label glyphs used to start
                        // under the square. Reserving the indicator via Text
                        // padding would inflate the control's implicit width -
                        // Qt 6.10 box layouts never shrink a Control below its
                        // implicit width, and the wider implicit pushes the
                        // pinned Today button out of narrow windows (ru-700
                        // header). The wrapper keeps the implicit width at the
                        // text's natural width; the inner Text pays for the
                        // indicator reserve with its own elision budget.
                        implicitWidth: sampleLabelMetrics.width
                        implicitHeight: sampleLabelMetrics.height
                        Text {
                            id: sampleLabelText
                            objectName: "sampleLabelGlyphs"
                            readonly property real reserve:
                                sampleToggle.indicator.width + sampleToggle.spacing
                            x: sampleToggle.mirrored ? 0 : reserve
                            width: Math.max(0, parent.width - reserve)
                            text: sampleToggle.text
                            font: sampleToggle.font
                            color: sampleToggle.checked ? page.colors["accent"]
                                                        : page.colors["text-primary"]
                            // Elide instead of spill: a wider locale label must
                            // shrink before the pinned calendarToday geometry does.
                            elide: Text.ElideRight
                            anchors.verticalCenter: parent.verticalCenter
                        }
                    }
                    checked: page.sampleMode
                    KeyNavigation.tab: createMeetingButton.visible ? createMeetingButton : todayButton
                    onToggled: {
                        page.sampleModeRequested(checked)
                        if (!checked)
                            page.refreshWindow()
                    }
                }
                CalendarButton {
                    id: todayButton
                    objectName: "calendarToday"
                    text: qsTr("Today")
                    KeyNavigation.tab: miniGrid
                    onClicked: page.selectedDate = new Date()
                }
            }
        }

        // ---- state cards (feed-page card pattern; pending-Figma) ----
        Label {
            objectName: "calendarLoading"
            visible: page.loading && !page.error
            text: qsTr("Loading...")
            color: page.colors["text-muted"]
            padding: 12
        }
        Column {
            objectName: "calendarError"
            visible: page.error
            spacing: 8
            Label {
                text: qsTr("Could not load the calendar.")
                color: page.colors["text-primary"]
                padding: 12
            }
            Button {
                objectName: "calendarRetry"
                text: qsTr("Retry")
                onClicked: page.retryRequested()
            }
        }

        RowLayout {
            id: calendarBody
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 12

            // ---- left rail: mini-calendar + visibility filters ----
            ColumnLayout {
                Layout.preferredWidth: Math.max(0, page.sidebarWidth - 24)
                Layout.maximumWidth: Layout.preferredWidth
                Layout.fillHeight: true
                Layout.margins: 12
                spacing: 8

                Item {
                    Layout.preferredHeight: createMeetingButton.visible && !page.wideLayout
                        ? createMeetingButton.height : 0
                    visible: Layout.preferredHeight > 0
                }
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 1
                    color: page.colors["border-subtle"]
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 4
                    NativeIconButton {
                        objectName: "miniCalendarPrev"
                        colors: page.colors
                        asset: "chevron-right.svg"
                        rotation: 180
                        glyphSize: 16
                        help: qsTr("Previous month")
                        onClicked: miniGrid.browse(-1)
                    }
                    Label {
                        objectName: "miniCalendarTitle"
                        color: page.colors["text-primary"]
                        text: page.monthLabel(miniGrid.gridAnchor)
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        font.weight: Font.DemiBold
                        elide: Text.ElideRight
                    }
                    NativeIconButton {
                        objectName: "miniCalendarNext"
                        colors: page.colors
                        asset: "chevron-right.svg"
                        glyphSize: 16
                        help: qsTr("Next month")
                        onClicked: miniGrid.browse(1)
                    }
                }
                WeekdayHeader {
                    Layout.fillWidth: true
                    cellWidth: miniGrid.cellWidth
                    cellGap: miniGrid.spacing
                }
                // Stable positional model (issue pitfall): delegates read
                // live state through `page`, never through modelData identity.
                Grid {
                    id: miniGrid
                    objectName: "calendarMini"
                    columns: 7
                    spacing: 2
                    readonly property real cellWidth: Math.max(18, Math.floor((page.sidebarWidth - 36) / 7))
                    // #925: the grid is ONE tab stop. Roving keyboard focus is
                    // kept as ONE date (never 42 tab stops), arrow keys roam
                    // it, and Enter/Space runs the same selection action the
                    // pointer uses. The roving state is a date rather than a
                    // matrix index (exo-review #952 findings 4722010291 /
                    // 4722010314): selecting re-anchors focus to the selected
                    // cell, and an arrow move that leaves the 42-cell matrix
                    // re-anchors the displayed month instead of clamping.
                    activeFocusOnTab: true
                    Accessible.role: Accessible.Table // no Grid role in QAccessible::Role (round-3 gate red)
                    // Equivalent accessible mechanism for the roving focus
                    // (finding 4722010298): while the grid holds keyboard
                    // focus it announces the active cell's date as its name;
                    // Qt derives the focused state from the item's own
                    // activeFocus automatically.
                    Accessible.name: miniGrid.activeFocus
                        ? page.localizedCellDate(miniGrid.rovedDate) : ""
                    Accessible.description: page.selectionDescription(miniGrid)
                    property var focusDate: null
                    property var browsedMonth: null
                    readonly property var rovedDate:
                        miniGrid.focusDate ?? miniGrid.browsedMonth ?? page.selectedDate
                    function browse(delta) {
                        const anchor = miniGrid.gridAnchor;
                        miniGrid.browsedMonth = new Date(anchor.getFullYear(), anchor.getMonth() + delta, 1);
                        miniGrid.focusDate = null;
                    }
                    readonly property date gridAnchor: {
                        page.selectedDate; // re-evaluate on selection
                        const roved = miniGrid.rovedDate;
                        const first = miniGrid.browsedMonth ?? page.monthStart(page.selectedDate);
                        const offset = (first.getDay() + 6) % 7;
                        const idx = page.dayDiff(first, roved) + offset;
                        if (idx < 0 || idx >= 42)
                            return page.monthStart(roved);
                        return first;
                    }
                    readonly property int selectedGridIndex: {
                        miniGrid.gridAnchor; // re-evaluate when the grid re-anchors
                        const offset = (miniGrid.gridAnchor.getDay() + 6) % 7;
                        return page.dayDiff(miniGrid.gridAnchor, page.selectedDate) + offset;
                    }
                    readonly property int effectiveFocusIndex: {
                        miniGrid.gridAnchor; // re-evaluate when the grid re-anchors
                        const offset = (miniGrid.gridAnchor.getDay() + 6) % 7;
                        return page.dayDiff(miniGrid.gridAnchor, miniGrid.rovedDate) + offset;
                    }
                    readonly property int focusIndex:
                        miniGrid.focusDate === null ? -1 : miniGrid.effectiveFocusIndex
                    function moveFocus(delta)
                    {
                        miniGrid.focusDate = page.shiftDate(miniGrid.rovedDate, delta);
                    }
                    function selectFocused()
                    {
                        page.selectedDate = miniGrid.rovedDate;
                        miniGrid.focusDate = null; // re-anchor onto the selected cell
                    }
                    onActiveFocusChanged: if (!miniGrid.activeFocus)
                        miniGrid.focusDate = null
                    Keys.onPressed: (event) => {
                        switch (event.key) {
                        case Qt.Key_Left:  miniGrid.moveFocus(-1); break;
                        case Qt.Key_Right: miniGrid.moveFocus(1); break;
                        case Qt.Key_Up:    miniGrid.moveFocus(-7); break;
                        case Qt.Key_Down:  miniGrid.moveFocus(7); break;
                        case Qt.Key_Return:
                        case Qt.Key_Enter:
                        case Qt.Key_Space: miniGrid.selectFocused(); break;
                        default: return;
                        }
                        event.accepted = true;
                    }
                    Repeater {
                        id: miniRepeater
                        objectName: "miniCells"
                        model: Array.from({ length: 42 }, (_, i) => i)
                        delegate: Item {
                            id: miniCell
                            required property int modelData
                            width: miniGrid.cellWidth
                            height: Math.min(28, width)
                            HoverHandler {
                                id: miniHover
                                cursorShape: Qt.PointingHandCursor
                            }
                            readonly property var cellDate: {
                                miniGrid.gridAnchor; // re-evaluate when the grid re-anchors
                                const first = miniGrid.gridAnchor;
                                const offset = (first.getDay() + 6) % 7;
                                return page.shiftDate(first, modelData - offset);
                            }
                            readonly property bool inMonth:
                                cellDate.getMonth() === miniGrid.gridAnchor.getMonth()
                            readonly property bool isToday: page.calDate(cellDate) === page.calDate(new Date())
                            readonly property bool inSelectedWeek: page.viewMode === "week"
                                && page.dayDiff(page.weekStart(page.selectedDate), cellDate) >= 0
                                && page.dayDiff(page.weekStart(page.selectedDate), cellDate) < 7
                            readonly property bool isSelected: page.calDate(cellDate) === page.calDate(page.selectedDate)
                            readonly property bool keyboardFocused: miniGrid.activeFocus
                                && miniGrid.effectiveFocusIndex === modelData
                            Accessible.role: Accessible.Button
                            Accessible.name: page.localizedCellDate(miniCell.cellDate)
                            Accessible.selected: miniCell.isSelected
                            Accessible.onPressAction: page.selectedDate = miniCell.cellDate
                            Rectangle {
                                objectName: "miniCellBg-" + miniCell.modelData
                                anchors.fill: parent
                                radius: 6
                                // #924: hover tint per the #665 interaction-state
                                // pattern, distinct from the selected accent fill.
                                // Qt 6.10 hit-pick: a sibling MouseArea NEVER
                                // receives hover when a label claims the point
                                // (probe-reproduced), so the tint binds the
                                // HoverHandler attached to the cell root.
                                color: miniCell.isSelected ? page.colors["accent"]
                                                           : miniHover.hovered
                                                              ? page.colors["card-bg-active"]
                                                              : miniCell.inSelectedWeek
                                                                 ? page.colors["accent-soft"] : "transparent"
                            }
                            // The ring paints AFTER the selection fill so it
                            // stays visible over it, with a contrasting border
                            // while the focused cell is also the selected one
                            // (exo-review #952 finding 4722010307).
                            Rectangle {
                                objectName: "miniFocusRing"
                                anchors.fill: parent
                                radius: 6
                                color: "transparent"
                                border.width: 2
                                border.color: miniCell.isSelected
                                    ? page.colors["on-accent"] : page.colors["accent"]
                                visible: miniCell.keyboardFocused
                            }
                            Label {
                                anchors.centerIn: parent
                                text: miniCell.cellDate.getDate()
                                color: miniCell.isSelected ? page.colors["on-accent"]
                                                           : (miniCell.inMonth ? page.colors["text-primary"]
                                                                              : page.colors["text-muted"])
                            }
                            MouseArea {
                                anchors.fill: parent
                                onClicked: page.selectedDate = miniCell.cellDate
                            }
                        }
                    }
                }
                ScrollView {
                    id: filterScroll
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    activeFocusOnTab: false
                    clip: true
                    contentWidth: availableWidth
                    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

                    Column {
                        width: filterScroll.availableWidth
                        spacing: 2
                        Repeater {
                            id: filterRows
                            objectName: "calendarFilters"
                            model: page.sampleMode ? [
                                { key: "work", label: qsTr("Work") },
                                { key: "personal", label: qsTr("Personal") }
                            ] : page.calendars
                            delegate: CheckBox {
                                id: filter
                                objectName: "calendarFilter" + modelData.key.charAt(0).toUpperCase()
                                            + modelData.key.slice(1)
                                required property var modelData
                                required property int index
                                // #1449: previous peer row for the divider suppression
                                // rule (a hover/focus hides its own and the next divider).
                                property var prevRow: index > 0 ? filterRows.itemAt(index - 1) : null
                                width: filterScroll.availableWidth
                                height: 36
                                text: modelData.label
                                indicator: Rectangle {
                                    x: filter.leftPadding
                                    y: (filter.height - height) / 2
                                    width: 16
                                    height: 16
                                    radius: 4
                                    color: filter.checked ? page.calendarColor(filter.modelData.key) : "transparent"
                                    border.color: filter.checked ? color : page.colors["text-muted"]
                                    Text {
                                        anchors.centerIn: parent
                                        visible: filter.checked
                                        text: "✓"
                                        color: page.colors["on-accent"]
                                        font.pixelSize: 12
                                    }
                                }
                                background: Rectangle {
                                    radius: 6
                                    color: filter.hovered ? page.colors["sidebar-item-hover"] : "transparent"
                                    border.width: filter.visualFocus ? 1 : 0
                                    border.color: page.colors.accent
                                }
                                contentItem: Text {
                                    leftPadding: filter.mirrored ? 0 : filter.indicator.width + filter.spacing
                                    rightPadding: filter.mirrored ? filter.indicator.width + filter.spacing : 0
                                    text: filter.text
                                    textFormat: Text.PlainText
                                    color: page.colors["text-primary"]
                                    font: filter.font
                                    verticalAlignment: Text.AlignVCenter
                                    elide: Text.ElideRight
                                }
                                // #1449 unified divider scheme (reference
                                // PanelMenuList inset="compact", workspace_ui
                                // a0f5a195 calendar-sidebar.ui.tsx:88): 1 px
                                // border-subtle line above every row except
                                // the first, inset 8; hovering or focusing
                                // this row or the previous one hides it.
                                NativeListDivider {
                                    objectName: "calendarFilterDivider-" + filter.modelData.key
                                    visible: filter.index > 0
                                        && !(filter.hovered || filter.visualFocus
                                             || (filter.prevRow
                                                 && (filter.prevRow.hovered
                                                     || filter.prevRow.visualFocus)))
                                    colors: page.colors
                                    inset: 8
                                }
                                checked: page.hiddenCalendars.indexOf(modelData.key) < 0
                                onToggled: {
                                    const others = page.hiddenCalendars.filter(id => id !== modelData.key)
                                    page.hiddenCalendars = checked ? others : others.concat([modelData.key])
                                }
                            }
                        }
                    }
                }
            }

            // ---- main pane: active view ----
            StackLayout {
                id: mainPane
                objectName: "calendarMainPane"
                Layout.minimumWidth: 0
                Layout.fillWidth: true
                Layout.fillHeight: true
                currentIndex: page.viewMode === "day" ? 0 : (page.viewMode === "week" ? 1 : 2)

                ColumnLayout {
                    AgendaHeader {
                        Layout.fillWidth: true
                        title: qsTr("Events")
                        paged: true
                    }
                    ListView {
                        id: agendaList
                        objectName: "calendarAgenda"
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        spacing: 6
                        model: page.agendaRows()
                        delegate: AgendaEntry {
                            required property var modelData
                            objectName: "calendarAgendaRow-" + modelData.uuid
                            width: agendaList.width
                            entry: modelData
                        }
                        Label {
                            objectName: "calendarEmpty"
                            visible: agendaList.count === 0 && !page.loading && !page.error
                            anchors.centerIn: parent
                            text: page.pastAgenda ? qsTr("No past events in this period.")
                                                  : qsTr("No upcoming events in this period.")
                            color: page.colors["text-muted"]
                        }
                    }
                }

                NativeCalendarWeek {
                    id: calendarWeek
                    colors: page.colors
                    localeName: page.uiLocale
                    eventColor: page.calendarColor
                    // #924 hidden-incubation gate: this section lives in the
                    // StackLayout's inactive index while the page opens on the
                    // day view; delegates incubated while hidden are never laid
                    // out, so feed the dates only once the section is visible.
                    dates: calendarWeek.visible
                        ? Array.from({length: 7}, (_, day) => page.shiftDate(page.weekStart(page.selectedDate), day))
                        : []
                    eventsForDate: date => page.visibleEvents(page.calDate(date), page.calDate(date))
                    onEventActivated: (event, source) => page.openDetail(source, event)
                    // #1604 (3.3): a settled strip gesture or an arrow key on
                    // the strip shifts the active week by whole weeks; the
                    // flag keeps the working-day anchor from re-firing.
                    onWeekShifted: weeks => {
                        calendarWeek.stripDrivenShift = true
                        page.selectedDate = page.shiftDate(page.selectedDate, weeks * 7)
                    }
                }

                // The month grid and its agenda share the visible calendar window.
                Item {
                    id: monthView
                    readonly property bool stacked: !page.wideLayout
                    readonly property real gridWidth: Math.max(0, width - (stacked ? 0 : page.agendaWidth + 16))
                    WeekdayHeader {
                        id: monthWeekdays
                        cellWidth: monthGrid.cellWidth
                        cellGap: monthGrid.spacing
                    }
                    Grid {
                        id: monthGrid
                        objectName: "calendarMonthGrid"
                        anchors.left: parent.left
                        anchors.top: monthWeekdays.bottom
                        anchors.topMargin: 4
                        columns: 7
                        spacing: 4
                        readonly property real cellWidth: Math.max(0, Math.floor((monthView.gridWidth - 6 * spacing) / columns))
                        // #925: same roving-focus keyboard contract as the
                        // mini-calendar (one tab stop, arrows roam, Enter
                        // selects), including the date-based roving state
                        // with selection re-anchor and month-edge re-anchor.
                        activeFocusOnTab: true
                        Accessible.role: Accessible.Table // no Grid role in QAccessible::Role (round-3 gate red)
                        Accessible.name: monthGrid.activeFocus
                            ? page.localizedCellDate(monthGrid.rovedDate) : ""
                        Accessible.description: page.selectionDescription(monthGrid)
                        property var focusDate: null
                        readonly property var rovedDate:
                            monthGrid.focusDate !== null ? monthGrid.focusDate : page.selectedDate
                        readonly property date gridAnchor: {
                            page.selectedDate; // re-evaluate on selection
                            const roved = monthGrid.rovedDate;
                            const first = page.monthStart(page.selectedDate);
                            const offset = (first.getDay() + 6) % 7;
                            const idx = page.dayDiff(first, roved) + offset;
                            if (idx < 0 || idx >= 42)
                                return page.monthStart(roved);
                            return first;
                        }
                        readonly property int selectedGridIndex: {
                            monthGrid.gridAnchor; // re-evaluate when the grid re-anchors
                            const offset = (monthGrid.gridAnchor.getDay() + 6) % 7;
                            return page.dayDiff(monthGrid.gridAnchor, page.selectedDate) + offset;
                        }
                        readonly property int effectiveFocusIndex: {
                            monthGrid.gridAnchor; // re-evaluate when the grid re-anchors
                            const offset = (monthGrid.gridAnchor.getDay() + 6) % 7;
                            return page.dayDiff(monthGrid.gridAnchor, monthGrid.rovedDate) + offset;
                        }
                        readonly property int focusIndex:
                            monthGrid.focusDate === null ? -1 : monthGrid.effectiveFocusIndex
                        function moveFocus(delta)
                        {
                            monthGrid.focusDate = page.shiftDate(monthGrid.rovedDate, delta);
                        }
                        function selectFocused()
                        {
                            page.selectedDate = monthGrid.rovedDate;
                            monthGrid.focusDate = null; // re-anchor onto the selected cell
                        }
                        // #952 round 2 (finding 4722274186): keep the fetched
                        // event window synchronized with the displayed matrix
                        // when an edge rove re-anchors the month grid.
                        onGridAnchorChanged: if (page.viewMode === "month")
                            page.refreshWindow()
                        onActiveFocusChanged: if (!monthGrid.activeFocus)
                            monthGrid.focusDate = null
                        Keys.onPressed: (event) => {
                            switch (event.key) {
                            case Qt.Key_Left:  monthGrid.moveFocus(-1); break;
                            case Qt.Key_Right: monthGrid.moveFocus(1); break;
                            case Qt.Key_Up:    monthGrid.moveFocus(-7); break;
                            case Qt.Key_Down:  monthGrid.moveFocus(7); break;
                            case Qt.Key_Return:
                            case Qt.Key_Enter:
                            case Qt.Key_Space: monthGrid.selectFocused(); break;
                            default: return;
                            }
                            event.accepted = true;
                        }
                        Repeater {
                            id: monthRepeater
                            objectName: "monthCells"
                            // #924 follow-up: the StackLayout incubates this
                            // page while hidden, and Qt never positions
                            // delegates incubated in a hidden ancestor (cells
                            // stay at (0,0), the grid reports 0x0 and the
                            // pointer never reaches them). Incubate on show.
                            model: monthView.visible
                                   ? Array.from({ length: 42 }, (_, i) => i)
                                   : []
                            delegate: Rectangle {
                                id: monthCell
                                required property int modelData
                                objectName: "monthCell-" + modelData
                                width: monthGrid.cellWidth
                                height: monthView.stacked ? Math.min(44, width)
                                    : Math.max(40, Math.floor((monthView.height - monthWeekdays.height - 24) / 6))
                                readonly property var cellDate: {
                                    monthGrid.gridAnchor; // re-evaluate when the grid re-anchors
                                    const first = monthGrid.gridAnchor;
                                    const offset = (first.getDay() + 6) % 7;
                                    return page.shiftDate(first, modelData - offset);
                                }
                                readonly property var dayRows: page.visibleEvents(
                                    page.calDate(cellDate), page.calDate(cellDate))
                                readonly property bool isSelected: page.calDate(cellDate) === page.calDate(page.selectedDate)
                                readonly property bool keyboardFocused: monthGrid.activeFocus
                                    && monthGrid.effectiveFocusIndex === modelData
                                Accessible.role: Accessible.Button
                                Accessible.name: page.localizedCellDate(monthCell.cellDate)
                                Accessible.selected: monthCell.isSelected
                                Accessible.onPressAction: page.selectedDate = monthCell.cellDate
                                HoverHandler {
                                    id: monthHover
                                    cursorShape: Qt.PointingHandCursor
                                }
                                // #924 + exordy finding 4725081117: the selected fill wins
                                // over hover (same precedence as the mini grid),
                                // so the clicked day stays identifiable while the
                                // agenda below already shows its events. The hover
                                // tint stays distinct from both selected and the
                                // event-day fill. Bound to the cell-root HoverHandler
                                // so the tint is stacking-order independent: a probe
                                // sweep on 65f2a914 measured no dead point for the
                                // sibling MouseArea, but the sibling binding breaks
                                // the moment any child moves above it in z-order.
                                color: monthCell.isSelected ? Qt.tint(page.colors["card-bg"], Qt.alpha(page.colors.accent, 0.18))
                                                           : (monthHover.hovered
                                                              ? page.colors["card-bg-active"]
                                                              : page.colors["card-bg"])
                                radius: 4
                                Rectangle {
                                    objectName: "monthFocusRing"
                                    anchors.fill: parent
                                    radius: 4
                                    color: "transparent"
                                    border.width: 2
                                    border.color: page.colors["accent"]
                                    visible: monthCell.keyboardFocused
                                }
                                Label {
                                    anchors.top: parent.top
                                    anchors.left: parent.left
                                    anchors.margins: 4
                                    objectName: "monthCellDate-" + monthCell.modelData
                                    text: monthCell.cellDate.getDate()
                                    color: monthCell.isSelected ? page.colors["accent"]
                                        : (monthCell.cellDate.getMonth() === monthGrid.gridAnchor.getMonth()
                                            ? page.colors["text-primary"] : page.colors["text-muted"])
                                }
                                Column {
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.top: parent.top
                                    anchors.topMargin: 22
                                    anchors.leftMargin: 4
                                    anchors.rightMargin: 4
                                    spacing: 3
                                    Repeater {
                                        model: monthCell.dayRows.slice(0, Math.max(0, Math.min(3,
                                            Math.floor((monthCell.height - 21) / 19))))
                                        delegate: Label {
                                            id: monthEventChip
                                            required property var modelData
                                            objectName: "monthEventChip-" + modelData.uuid
                                            width: Math.max(0, monthCell.width - 8)
                                            height: 16
                                            leftPadding: 4
                                            rightPadding: 4
                                            text: modelData.allDay ? modelData.title
                                                : page.agendaDayStart(modelData, page.calDate(monthCell.cellDate)) + "  " + modelData.title
                                            textFormat: Text.PlainText
                                            color: page.colors["text-primary"]
                                            font.pixelSize: 11
                                            elide: Text.ElideRight
                                            background: Rectangle {
                                                radius: 4
                                                color: page.eventFill(monthEventChip.modelData.calendar, 0.28)
                                            }
                                        }
                                    }
                                }
                                MouseArea {
                                    id: monthCellInput
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    onClicked: page.selectedDate = monthCell.cellDate
                                }
                            }
                        }
                    }
                    Rectangle {
                        anchors.left: monthView.stacked ? parent.left : monthGrid.right
                        anchors.leftMargin: monthView.stacked ? 0 : 16
                        anchors.top: monthView.stacked ? monthGrid.bottom : parent.top
                        anchors.topMargin: monthView.stacked ? 8 : 0
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        color: page.colors["sidebar-bg"]
                        visible: !page.dockedDetail
                        radius: 8
                        ColumnLayout {
                            anchors.fill: parent
                            anchors.margins: 8
                            AgendaHeader {
                                Layout.fillWidth: true
                                title: qsTr("Events")
                                paged: !monthView.stacked
                            }
                            ListView {
                                id: monthAgendaList
                                objectName: "calendarMonthAgenda"
                                Layout.fillWidth: true
                                Layout.fillHeight: true
                                spacing: 4
                                clip: true
                                // #924 follow-up: same hidden-incubation gate as cells.
                                model: monthView.visible
                                    ? (monthView.stacked ? page.dayEvents() : page.agendaRows()) : []
                                delegate: Label {
                                    id: monthAgendaRow
                                    required property var modelData
                                    objectName: "monthAgendaRow-" + modelData.uuid
                                    // exo-review #961: the detail click rides a child
                                    // MouseArea, so the row itself joins the tab chain
                                    // and activates the same detail card from the
                                    // keyboard (the row must stay a Label - #924 pins
                                    // read elide/implicitWidth on this item).
                                    activeFocusOnTab: true
                                    Keys.onReturnPressed: keyEvent => { page.openDetail(monthAgendaRow, monthAgendaRow.modelData); keyEvent.accepted = true }
                                    Keys.onEnterPressed: keyEvent => { page.openDetail(monthAgendaRow, monthAgendaRow.modelData); keyEvent.accepted = true }
                                    Keys.onSpacePressed: keyEvent => { page.openDetail(monthAgendaRow, monthAgendaRow.modelData); keyEvent.accepted = true }
                                    // #924: width bound to the agenda pane, long titles
                                    // elide instead of spilling past the pane edge.
                                    // The #924 window pins read elide/implicitWidth on
                                    // this very item, so the row stays a Label; the
                                    // month-view detail click (#907) rides a MouseArea
                                    // instead of an ItemDelegate wrapper, which would
                                    // move elide off the pinned handle onto contentItem.
                                    width: monthAgendaList.width
                                    // #1006: like the Day agenda, a carried-over
                                    // meeting shows its selected-day start (both
                                    // display strings are pre-computed in dayEvents()
                                    // so this binding reads modelData only).
                                    text: modelData.agendaStart + " " + modelData.title
                                    textFormat: Text.PlainText
                                    elide: Text.ElideRight
                                    color: page.colors["text-primary"]
                                    padding: 8
                                    background: Rectangle {
                                        radius: 6
                                        color: page.eventFill(monthAgendaRow.modelData.calendar, 0.22)
                                    }
                                    MouseArea {
                                        anchors.fill: parent
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: page.openDetail(monthAgendaRow, monthAgendaRow.modelData)
                                    }
                                    // Keyboard focus indicator (the row is a plain
                                    // Label, so nothing else paints an activeFocus cue).
                                    Rectangle {
                                        anchors.fill: parent
                                        visible: monthAgendaRow.activeFocus
                                        color: "transparent"
                                        border.width: 1
                                        border.color: page.colors["accent"]
                                    }
                                }
                            }
                        }
                    }
                }
            }
            Rectangle {
                objectName: "calendarWeekAgenda"
                Layout.preferredWidth: page.agendaWidth
                Layout.fillHeight: true
                visible: page.wideLayout && page.viewMode === "week" && !page.dockedDetail
                color: page.colors["sidebar-bg"]
                radius: 8
                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 8
                    AgendaHeader {
                        Layout.fillWidth: true
                        title: qsTr("Events")
                        paged: true
                    }
                    ListView {
                        id: weekAgenda
                        objectName: "calendarWeekEventList"
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        spacing: 4
                        model: visible ? page.agendaRows() : []
                        delegate: AgendaEntry {
                            required property var modelData
                            objectName: "calendarWeekAgendaRow-" + modelData.uuid
                            width: weekAgenda.width
                            entry: modelData
                        }
                    }
                }
            }

            Item {
                Layout.preferredWidth: Math.max(0, page.agendaWidth - 12)
                Layout.fillHeight: true
                visible: page.dockedDetail && page.viewMode !== "month"
            }
        }
    }

    CalendarButton {
        id: createMeetingButton
        objectName: "calendarCreateMeeting"
        x: 8
        y: page.wideLayout ? 12 : calendarBody.y + 12
        width: Math.max(0, page.sidebarWidth - 16)
        height: implicitHeight
        visible: page.sampleMode || page.personalCalendars.length > 0
        enabled: (!page.loading || page.sampleMode) && !page.calendarActions.calendarWriting
        primary: true
        text: qsTr("Create meeting")
        KeyNavigation.tab: todayButton
        contentItem: Text {
            text: "＋  " + createMeetingButton.text
            color: page.colors["on-accent"]
            font: createMeetingButton.font
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }
        onClicked: meetingForm.openForDate(page.selectedDate)
    }

    NativeCalendarMeetingDialog {
        id: meetingForm
        colors: page.colors
        saveMeeting: page.saveSampleMeeting
        sample: page.sampleMode
        serverActions: page.calendarActions
        calendars: page.formCalendars
        onDeleteRequested: (uuid, title) => deleteConfirmation.ask(uuid, title)
        onSaved: (start, calendar) => {
            page.detailEvent = null
            page.hiddenCalendars = page.hiddenCalendars.filter(id => id !== calendar)
            page.selectedDate = start
        }
        Connections {
            target: page
            function onVisibleChanged() {
                if (page.visible) meetingForm.resumeForSection()
                else meetingForm.hideForSection()
            }
            function onSampleModeChanged() { meetingForm.retire() }
        }
    }

    // #1478 (docs/NATIVE_DESKTOP_CALENDAR_RESIZABLE_PANELS.md): resize
    // handles cloned from the reference shared Sidebar
    // (sidebar.ui.tsx): 8 px wide, straddling the panel border by 4 px,
    // col-resize cursor, slider semantics, and a 2 px accent indicator that
    // lights on hover/press/focus. z above the detail overlay (z 10) so the
    // border stays grabbable while a detail is docked.
    component CalendarPanelResizeHandle: MouseArea {
        id: handle
        required property string side            // "left" | "right"
        required property string accessibleName
        required property real currentWidth
        required property var resizeTo           // JS(value) writing a persisted width
        width: 8
        // The reference handle spans its panel, not the page: it must start at
        // the body row, below the toolbar. A full-height handle sat over the
        // view-tab row at wide week layouts and silently swallowed the Day/
        // Week tab clicks it crossed (CI #1489 shard 2, ru-dark: tab center
        // x landed inside the 8 px band at z 11 and the click never reached
        // the tab).
        y: calendarBody.y
        height: Math.max(0, page.height - calendarBody.y)
        z: 11
        visible: page.wideLayout
        cursorShape: Qt.ColResizeCursor
        hoverEnabled: true
        // The reference handle is a natural tab stop (tabIndex=0), and
        // keyboard-only users must be able to reach both handles, so they
        // join the tab chain (TabFocus + activeFocusOnTab). The placement
        // honours the tab-adjacency pins: the handle instances are declared
        // after every always-present page control, and the remaining page
        // dialogs/overlays (meeting dialog, event detail, delete
        // confirmation) are hidden until opened and add no tab stops while
        // closed, so the two handle stops sit after every pinned pair.
        // Handles hidden by narrow layouts or an absent side column drop
        // out of the chain automatically.
        focusPolicy: Qt.TabFocus
        activeFocusOnTab: true
        Accessible.role: Accessible.Slider
        Accessible.name: accessibleName
        // Qt 6.10 Quick's Accessible attached type has no value-range
        // properties (no minimumValue/maximumValue/currentValue - unlike
        // widgets' QAccessibleValueInterface), so the slider role and name
        // are the portable part; the live width stays readable through the
        // page's sidebarWidth/agendaWidth properties (recorded deviation in
        // docs/NATIVE_DESKTOP_CALENDAR_RESIZABLE_PANELS.md).
        property real startX: 0
        property real startWidth: 0
        onPressed: mouse => {
            startX = mapToItem(page, mouse.x, 0).x
            startWidth = currentWidth
            forceActiveFocus()
        }
        onPositionChanged: mouse => {
            if (!pressed)
                return
            const dx = mapToItem(page, mouse.x, 0).x - startX
            resizeTo(startWidth + (side === "left" ? dx : -dx))
        }
        Keys.onPressed: event => {
            const step = event.modifiers & Qt.ShiftModifier ? 40 : 16
            if (event.key === Qt.Key_Right)
                resizeTo(currentWidth + (side === "left" ? step : -step))
            else if (event.key === Qt.Key_Left)
                resizeTo(currentWidth + (side === "left" ? -step : step))
            else if (event.key === Qt.Key_Home)
                resizeTo(page.panelMinimum)
            else if (event.key === Qt.Key_End)
                resizeTo(page.panelMaximum)
            else
                return
            event.accepted = true
        }
        Rectangle {
            // Reference after: indicator - 2 px accent bar inset 12 px from
            // the top and bottom, opacity 0 -> 1 on hover/press/focus-visible.
            width: 2
            y: 12
            height: Math.max(0, parent.height - 24)
            anchors.horizontalCenter: parent.horizontalCenter
            radius: 1
            color: page.colors["accent"]
            opacity: handle.containsMouse || handle.pressed || handle.activeFocus ? 1 : 0
            Behavior on opacity { NumberAnimation { duration: 120 } }
        }
    }

    CalendarPanelResizeHandle {
        objectName: "calendarSidebarResizeHandle"
        x: page.sidebarWidth - 4
        side: "left"
        accessibleName: qsTr("Resize calendars panel")
        currentWidth: page.sidebarWidth
        resizeTo: function (value) {
            if (page.preferences)
                page.preferences.calendarSidebarPreferredWidth = page.clampPanelWidth(value)
        }
    }

    CalendarPanelResizeHandle {
        objectName: "calendarAgendaResizeHandle"
        // The right panel (week agenda / docked detail) hugs the page's right
        // border; the handle straddles its left edge. Narrow (stacked)
        // layouts have no side column, so the handle never shows there - the
        // reference's viewport <= 880 px rule in native terms. The MONTH
        // view shares the contract: its events column is the same
        // agendaWidth-wide right block (gridWidth subtracts agendaWidth), so
        // the handle must cover it too - day view embeds its agenda in the
        // main pane and keeps no side column.
        x: page.width - page.agendaWidth - 4
        side: "right"
        visible: page.wideLayout && (page.dockedDetail
            || ((page.viewMode === "week" || page.viewMode === "month")
                && !page.dockedDetail))
        accessibleName: qsTr("Resize events panel")
        currentWidth: page.agendaWidth
        resizeTo: function (value) {
            if (page.preferences)
                page.preferences.calendarAgendaPreferredWidth = page.clampPanelWidth(value)
        }
    }

    // Event detail overlay (#907): a later sibling of the layout so it
    // renders above the active view; shown only while an event is selected.
    NativeCalendarEventDetail {
        x: page.dockedDetail ? page.width - width : (page.width - width) / 2
        y: page.dockedDetail ? 0 : (page.height - height) / 2
        width: page.dockedDetail ? page.agendaWidth : Math.min(implicitWidth, page.width - 32)
        docked: page.dockedDetail
        localeName: page.uiLocale
        z: 10
        visible: page.detailEvent !== null
        colors: page.colors
        event: page.detailEvent !== null ? page.detailEvent : ({})
        editable: page.sampleMode || (!!page.detailEvent && !page.loading && !page.calendarActions.calendarWriting
                  && page.personalCalendars.some(row => row.key === page.detailEvent.calendar))
        showParticipants: page.sampleMode
        calendarName: (page.sampleMode ? page.formCalendars : page.calendars)
            .find(row => row.key === page.detailEvent?.calendar)?.label ?? ""
        movable: !page.sampleMode && page.personalCalendars.length > 1
        onMoveRequested: meetingForm.openForDate(page.selectedDate, page.detailEvent, true)
        onEditRequested: meetingForm.openForDate(page.selectedDate, page.detailEvent)
        onDeleteRequested: deleteConfirmation.ask(page.detailEvent.uuid, page.detailEvent.title)
        onClosed: page.closeDetail()
    }

    Dialog {
        id: deleteConfirmation
        objectName: "calendarDeleteConfirmation"
        property string meetingUuid: ""
        property string meetingTitle: ""
        property bool waiting: false
        property bool failed: false
        function ask(uuid, title) {
            waiting = failed = false
            meetingUuid = uuid
            meetingTitle = title
            open()
        }
        title: qsTr("Delete meeting?")
        modal: true
        focus: true
        closePolicy: waiting ? Popup.NoAutoClose : Popup.CloseOnEscape
        anchors.centerIn: parent
        width: Math.min(420, page.width - 32)
        background: Rectangle {
            radius: 12
            color: page.colors["bg-elevated"]
            border.color: page.colors["border-subtle"]
        }
        onOpened: keepButton.forceActiveFocus()
        contentItem: Label {
            text: deleteConfirmation.failed ? qsTr("Could not confirm the change. Try again.")
                : (page.sampleMode ? qsTr("Delete “%1” from the sample calendar?")
                                   : qsTr("Delete “%1” from your calendar?")).arg(deleteConfirmation.meetingTitle)
            color: page.colors["text-primary"]
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            maximumLineCount: 4
            elide: Text.ElideRight
        }
        footer: DialogButtonBox {
            NativeButton {
                id: keepButton
                colors: page.colors
                enabled: !deleteConfirmation.waiting
                objectName: "calendarConfirmCancel"
                text: qsTr("Cancel")
                onClicked: deleteConfirmation.reject()
            }
            NativeButton {
                objectName: "calendarConfirmDelete"
                colors: page.colors
                enabled: !deleteConfirmation.waiting
                text: qsTr("Delete")
                contentItem: Label {
                    text: qsTr("Delete")
                    color: page.colors["danger"]
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
                onClicked: {
                    if (!page.sampleMode) {
                        deleteConfirmation.waiting = page.calendarActions.writeCalendarMeeting(
                            "delete", deleteConfirmation.meetingUuid, {})
                        deleteConfirmation.failed = !deleteConfirmation.waiting
                        return
                    }
                    if (page.deleteSampleMeeting(deleteConfirmation.meetingUuid)) {
                        page.detailEvent = null
                        meetingForm.close()
                    }
                    deleteConfirmation.close()
                }
            }
        }
        Connections {
            target: page
            function onVisibleChanged() { if (!page.visible) deleteConfirmation.close() }
            function onSampleModeChanged() { deleteConfirmation.close() }
        }
    }
    Connections {
        target: page.calendarActions
        function onCalendarSessionReset() {
            meetingForm.retire()
            deleteConfirmation.close()
            page.detailEvent = null
        }
        function onCalendarWriteFinished(accepted, retryUnchanged) {
            if (deleteConfirmation.waiting) {
                deleteConfirmation.waiting = false
                deleteConfirmation.failed = !accepted
                if (accepted) {
                    deleteConfirmation.close()
                    meetingForm.close()
                    page.detailEvent = null
                }
            } else {
                meetingForm.completed(accepted, retryUnchanged)
            }
        }
    }

    function eventFill(calendar, opacity) {
        return Qt.tint(colors["bg-elevated"], Qt.alpha(calendarColor(calendar), opacity));
    }

    component AgendaEntry: ItemDelegate {
        id: agendaRow
        required property var entry
        // exo-review #961 round: the day-agenda rows were not on
        // the tab chain either - same keyboard contract as the
        // month/week rows.
        activeFocusOnTab: true
        Keys.onReturnPressed: keyEvent => { page.openDetail(agendaRow, agendaRow.entry); keyEvent.accepted = true }
        Keys.onEnterPressed: keyEvent => { page.openDetail(agendaRow, agendaRow.entry); keyEvent.accepted = true }
        Keys.onSpacePressed: keyEvent => { page.openDetail(agendaRow, agendaRow.entry); keyEvent.accepted = true }
        onClicked: page.openDetail(agendaRow, agendaRow.entry)
        implicitHeight: eventHeading.visible ? 84 : 52
        padding: 8
        background: Rectangle {
            y: eventHeading.visible ? 32 : 0
            width: agendaRow.width
            height: agendaRow.height - y
            radius: 8
            color: page.eventFill(agendaRow.entry.calendar, agendaRow.hovered ? 0.34 : 0.22)
            border.width: agendaRow.visualFocus ? 1 : 0
            border.color: page.calendarColor(agendaRow.entry.calendar)
        }
        contentItem: Item {
            Label {
                anchors.bottom: parent.bottom
                text: agendaRow.entry.allDay ? qsTr("All day") : agendaRow.entry.agendaRange
                color: page.colors["text-secondary"]
                font.pixelSize: 12
            }
            Label {
                anchors.bottom: parent.bottom
                anchors.bottomMargin: 18
                width: parent.width
                text: agendaRow.entry.title
                textFormat: Text.PlainText
                color: page.colors["text-primary"]
                elide: Text.ElideRight
            }
            Label {
                id: eventHeading
                visible: text.length > 0
                text: agendaRow.entry.dayHeading
                color: page.colors["text-secondary"]
                font.pixelSize: 13
            }
        }
    }

    component CalendarButton: NativeButton {
        id: control
        property bool selected: false
        colors: page.colors
        implicitHeight: 38
        implicitWidth: Math.max(80, Math.ceil(labelMetrics.width) + 2 * horizontalPadding + 2)
        TextMetrics {
            id: labelMetrics
            text: control.text
            font: control.font
        }
        background: Rectangle {
            radius: 7
            color: control.primary ? page.colors.accent : control.selected || control.hovered
                ? page.colors["card-bg-active"] : page.colors["card-bg"]
            opacity: control.enabled ? 1 : 0.5
            border.width: control.visualFocus ? 1 : 0
            border.color: page.colors.accent
        }
    }

    component CalendarNavigationButton: NativeIconButton {
        id: navigationButton
        colors: page.colors
        asset: "chevron-right.svg"
        glyphSize: 18
        implicitWidth: 44
        implicitHeight: 38
        background: Rectangle {
            radius: 7
            color: navigationButton.hovered ? page.colors["card-bg-active"] : page.colors["card-bg"]
            border.width: navigationButton.visualFocus ? 1 : 0
            border.color: page.colors.accent
        }
    }

    component AgendaHeader: ColumnLayout {
        required property string title
        property bool paged: false
        spacing: 8
        Label {
            text: parent.title
            color: page.colors["text-primary"]
            font.weight: Font.DemiBold
            padding: 4
        }
        RowLayout {
            visible: parent.paged
            spacing: 1
            CalendarButton {
                objectName: "calendarAgendaUpcoming"
                text: qsTr("Upcoming")
                Accessible.checkable: true
                Accessible.checked: selected
                selected: !page.pastAgenda
                onClicked: page.pastAgenda = false
            }
            CalendarButton {
                objectName: "calendarAgendaPast"
                text: qsTr("Past")
                Accessible.checkable: true
                Accessible.checked: selected
                selected: page.pastAgenda
                onClicked: page.pastAgenda = true
            }
        }
    }

    component WeekdayHeader: Row {
        id: weekdayHeader
        required property real cellWidth
        required property real cellGap
        height: 24
        spacing: cellGap
        Repeater {
            model: 7
            delegate: Label {
                required property int index
                width: weekdayHeader.cellWidth
                height: weekdayHeader.height
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
                text: Qt.locale(page.uiLocale).toString(page.shiftDate(page.weekStart(new Date()), index), "ddd")
                color: page.colors["text-secondary"]
                font.pixelSize: 13
            }
        }
    }

}
