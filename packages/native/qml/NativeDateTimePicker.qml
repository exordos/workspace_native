pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Shared date + time picker (subtask A of #1518).
// Reference: workspace_ui fa6eb9f6 packages/web/src/shared/ui/date-time-picker.
// The value-merge contract (timeBound / dayValue / mergeDateAndTime) is
// reproduced verbatim in the helpers below; docs/NATIVE_DESKTOP_POLL_CREATION.md
// ("Shared DateTimePicker") records the contract and the recorded deviations.
Item {
    id: picker

    required property var colors
    property string localeName: "en"

    objectName: "dateTimePicker"
    width: 371
    implicitWidth: 371
    implicitHeight: body.implicitHeight

    // Reference props: null minimum/maximum means unbounded on that side.
    property var minimum: null
    property var maximum: null
    property bool disabled: false
    property bool readOnly: false
    property bool showSeconds: false
    // Accessible name override (aria-label analogue); empty = default label.
    property string accessibleNameOverride: ""

    // Selection state. `value` is null while nothing is selected (empty state).
    property var value: null
    readonly property bool hasValue: value !== null && !isNaN(Number(value))
    readonly property string isoValue:
        hasValue ? new Date(value).toISOString() : ""
    // Property oracle (#1525 acceptance): every selection attempt the merge
    // contract rejected (out-of-range clamp across a day boundary,
    // DST-skipped wall time, time edit without a date) bumps this counter
    // and leaves `value` untouched.
    property int invalidSelectionCount: 0
    // #1550 review (exordy medium): a rejected text-field commit (DST-skipped
    // wall time, out-of-range typed text) means the field carried an edit the
    // user made that could not be applied. Text-origin rejections latch this
    // flag; any change of `value` (a later accepted selection or a host
    // write) clears it. Action-time readers such as the poll submit stop
    // themselves from sending a stale instant the user was replacing.
    property bool pendingEditRejected: false

    readonly property var lowerBound: timeBound(minimum, "min", showSeconds)
    readonly property var upperBound: timeBound(maximum, "max", showSeconds)
    readonly property bool unavailable:
        disabled || (lowerBound !== null && upperBound !== null && Number(lowerBound) > Number(upperBound))

    Accessible.role: Accessible.Grouping
    Accessible.name: accessibleNameOverride !== "" ? accessibleNameOverride : qsTr("Date and time")

    // TimeField: custom SpinBox template. The Qt 6.10 Basic SpinBox puts
    // 40 px block indicators on BOTH sides of the digits, which would leave
    // the 72 px fields of this picker without clickable text pixels. The
    // reference TimeSegment (workspace_ui time-picker.ui.tsx) is a directly
    // clickable text input (h-8) with a compact 16 px chevron column stacked
    // at its right; this template mirrors that geometry while keeping every
    // SpinBox semantic (from/to, validator, textFromValue, valueModified) at
    // the instances.
    component TimeField: SpinBox {
        id: field

        required property var palette

        padding: 0
        leftPadding: 6
        rightPadding: 22 // chevron column (18) + gap (4)
        topPadding: 0
        bottomPadding: 0

        background: Rectangle {
            radius: 8
            color: "transparent"
            border.width: 1
            border.color: field.activeFocus ? field.palette["accent"]
                                            : field.palette["border-subtle"]
        }

        contentItem: TextInput {
            text: field.displayText
            font: field.font
            color: field.enabled ? field.palette["text-primary"]
                                 : field.palette["text-muted"]
            opacity: field.enabled ? 1.0 : 0.4
            selectionColor: field.palette["accent"]
            selectedTextColor: field.palette["on-accent"]
            horizontalAlignment: Qt.AlignHCenter
            verticalAlignment: Qt.AlignVCenter
            readOnly: !field.editable
            validator: field.validator
            clip: width < implicitWidth
        }

        // Both indicators stack on the right edge: up half above, down half
        // below (reference flex-col chevron column).
        up.indicator: Rectangle {
            id: upIndicator
            x: field.width - width
            y: 0
            width: 18
            height: Math.max(0, field.height / 2)
            radius: 6
            objectName: field.objectName + "Up"
            // Reference time spin: hover fill plus the existing pressed
            // fill, pressed wins (#1554 hover contract).
            readonly property bool spinHovered: field.enabled && upSpinHover.containsMouse
            color: field.up.pressed ? field.palette["accent-soft"]
                : upIndicator.spinHovered ? field.palette["card-bg-active"] : "transparent"
            MouseArea {
                id: upSpinHover
                anchors.fill: parent
                acceptedButtons: Qt.NoButton
                hoverEnabled: true
                enabled: field.enabled
            }
            Text {
                anchors.centerIn: parent
                text: "\u25B4"
                font.pixelSize: 12
                color: field.palette["text-muted"]
                opacity: field.enabled ? 1.0 : 0.3
            }
        }
        down.indicator: Rectangle {
            id: downIndicator
            x: field.width - width
            y: Math.round(field.height / 2)
            width: 18
            height: Math.max(0, field.height - Math.round(field.height / 2))
            radius: 6
            objectName: field.objectName + "Down"
            readonly property bool spinHovered: field.enabled && downSpinHover.containsMouse
            color: field.down.pressed ? field.palette["accent-soft"]
                : downIndicator.spinHovered ? field.palette["card-bg-active"] : "transparent"
            MouseArea {
                id: downSpinHover
                anchors.fill: parent
                acceptedButtons: Qt.NoButton
                hoverEnabled: true
                enabled: field.enabled
            }
            Text {
                anchors.centerIn: parent
                text: "\u25BE"
                font.pixelSize: 12
                color: field.palette["text-muted"]
                opacity: field.enabled ? 1.0 : 0.3
            }
        }
    }

    // ---- reference lib (date-time-picker.lib.ts, verbatim semantics) ----
    function validDate(v) {
        return v !== null && v !== undefined && v.getTime !== undefined && !isNaN(v.getTime()) ? v : null
    }
    function timeBound(value, direction, showSecs) {
        const date = validDate(value)
        if (date === null)
            return null
        const round = direction === "min" ? Math.ceil : Math.floor
        const precision = showSecs ? 1000 : 60000
        return new Date(round(date.getTime() / precision) * precision)
    }
    function pad2(n) { return String(n).padStart(2, "0") }
    // DST-fold tie-break (#1531, #1580): a fall-back transition repeats one
    // wall-clock time. ECMAScript maps an ambiguous local time to the EARLIER
    // of the two instants - what the reference V8 build stores - but Qt's qv4
    // resolves setHours inside a fold to the later one, so the merged instant
    // lands a fold-width late and the bound checks below reject an in-range
    // selection. Locate the ACTUAL offset change at or before the instant
    // (binary search of the last boundary in a thirteen-hour lookback): the
    // earlier occurrence sits exactly one offset-change behind the later one,
    // so a 30-minute fold (Australia/Lord_Howe, #1580) snaps back just like
    // the common one-hour fold. The #1531 fixed one-hour probe could not see
    // half-hour folds at all. Outside a fold - and at a spring-forward - the
    // wall-time verification below makes this a no-op.
    function foldBackWidthMs(instant) {
        const t = instant.getTime()
        if (isNaN(t))
            return 0
        const offsetNow = instant.getTimezoneOffset()
        let lo = t - 13 * 3600000
        if (new Date(lo).getTimezoneOffset() === offsetNow)
            return 0
        let hi = t
        while (hi - lo > 60000) {
            const mid = lo + Math.floor((hi - lo) / 2)
            if (new Date(mid).getTimezoneOffset() === offsetNow)
                hi = mid
            else
                lo = mid
        }
        // g(lo) != g(hi) holds at every step, so `hi` is the first minute that
        // already carries the current offset and `lo` still sits before the
        // boundary. A fall-back moves local wall time backwards, i.e.
        // getTimezoneOffset grows with time; any other change is not a fold.
        const deltaMin = offsetNow - new Date(lo).getTimezoneOffset()
        if (deltaMin <= 0)
            return 0
        const earlier = new Date(t - deltaMin * 60000)
        if (earlier.getTimezoneOffset() === offsetNow)
            return 0
        if (earlier.getFullYear() === instant.getFullYear()
                && earlier.getMonth() === instant.getMonth()
                && earlier.getDate() === instant.getDate()
                && earlier.getHours() === instant.getHours()
                && earlier.getMinutes() === instant.getMinutes()
                && earlier.getSeconds() === instant.getSeconds())
            return deltaMin * 60000
        return 0
    }
    function preferEarlierFold(instant) {
        const deltaMs = foldBackWidthMs(instant)
        if (deltaMs > 0)
            instant.setTime(instant.getTime() - deltaMs)
        return instant
    }
    function mergeDateAndTime(day, time) {
        const hours = Number(time.slice(0, 2))
        const minutes = Number(time.slice(3, 5))
        const seconds = time.length === 8 ? Number(time.slice(6)) : 0
        const result = new Date(day)
        result.setHours(hours, minutes, seconds, 0)
        // A local clock can skip times when daylight saving starts.
        if (result.getHours() !== hours || result.getMinutes() !== minutes)
            return null
        return preferEarlierFold(result)
    }
    function dayValue(day, time, min, max, showSecs) {
        const result = new Date(day)
        result.setHours(
            time !== null ? time.getHours() : 0,
            time !== null ? time.getMinutes() : 0,
            showSecs && time !== null ? time.getSeconds() : 0,
            0)
        preferEarlierFold(result)   // #1531: fold tie-break before the bound clamp
        result.setTime(Math.min(max !== null ? max.getTime() : Infinity,
                                Math.max(min !== null ? min.getTime() : -Infinity, result.getTime())))
        return result.getFullYear() === day.getFullYear()
            && result.getMonth() === day.getMonth()
            && result.getDate() === day.getDate() ? result : null
    }

    // ---- public seams (pointer delegates + window tests) ----
    function selectDay(day) {
        if (unavailable || readOnly)
            return
        const next = dayValue(day, hasValue ? new Date(value) : null, lowerBound, upperBound, showSeconds)
        if (next === null) {
            invalidSelectionCount++
            return
        }
        value = next
        syncTimeFields()
    }
    // Public 3-arg seam (design doc): pointer/date callers and existing
    // window tests keep calling this; it commits with no edited part, so an
    // out-of-bounds merge is always rejected (no clamp-onto-bound).
    function selectTime(hoursValue, minutesValue, secondsValue) {
        selectTimeEdited(-1, hoursValue, minutesValue, secondsValue)
    }
    // editedPart: 0 = hours, 1 = minutes, 2 = seconds (the field whose edit is
    // being committed), -1 for callers that change no time field (date
    // commits). It decides whether an out-of-bounds step lands ON the bound or
    // stays rejected - see the clamp below.
    function selectTimeEdited(editedPart, hoursValue, minutesValue, secondsValue) {
        if (unavailable || readOnly)
            return false
        if (!hasValue) {          // reference keeps the time column disabled
            invalidSelectionCount++
            return false
        }
        if (!(Number.isInteger(hoursValue) && hoursValue >= 0 && hoursValue <= 23
                && Number.isInteger(minutesValue) && minutesValue >= 0 && minutesValue <= 59)
                || (secondsValue !== undefined
                    && !(Number.isInteger(secondsValue) && secondsValue >= 0 && secondsValue <= 59))) {
            invalidSelectionCount++
            if (editedPart >= 0)
                pendingEditRejected = true
            syncTimeFields()   // a rejected edit must not contaminate the fields
            return false
        }
        const secs = secondsValue === undefined ? new Date(value).getSeconds() : secondsValue
        const stamp = pad2(hoursValue) + ":" + pad2(minutesValue)
            + (showSeconds ? ":" + pad2(secs) : "")
        const merged = mergeDateAndTime(new Date(value), stamp)
        if (merged === null) {     // DST-skipped wall time stays rejected
            invalidSelectionCount++
            if (editedPart >= 0)
                pendingEditRejected = true
            syncTimeFields()   // restore the accepted display after a rejection
            return false
        }
        // Reference TimePicker.resolvePart: a step that crosses a bound lands
        // ON the bound when the bound still carries the EDITED part's value,
        // so a narrow same-day range stays reachable through two-field edits
        // (10:45 -> hour edit to 11 -> 11:20 -> minutes edit reaches 11:15
        // within 10:40-11:20; an hour edit to 10 lands on 10:40 and the
        // untouched minutes follow the bound). A step whose own edited part
        // cannot survive the clamp stays rejected and the fields restore from
        // the stored value (#1527 review).
        let accepted = merged
        if ((upperBound !== null && merged > upperBound)
                || (lowerBound !== null && merged < lowerBound)) {
            const clamped = new Date(upperBound !== null && merged > upperBound
                                     ? upperBound : lowerBound)
            const editedSurvives = editedPart === 0 ? clamped.getHours() === hoursValue
                : editedPart === 1 ? clamped.getMinutes() === minutesValue
                : editedPart === 2 ? clamped.getSeconds() === secondsValue
                : false
            // The bound clamp is same-day only: a reference
            // time edit can never move the selected date, so a bound that
            // falls on another day must reject the edit instead of
            // teleporting the selection across the midnight boundary.
            const sameDay = clamped.getFullYear() === merged.getFullYear()
                && clamped.getMonth() === merged.getMonth()
                && clamped.getDate() === merged.getDate()
            if (editedSurvives && sameDay)
                accepted = clamped
            else {
                invalidSelectionCount++
                if (editedPart >= 0)
                    pendingEditRejected = true
                syncTimeFields()   // restore the accepted display after a rejection
                return false
            }
        }
        value = accepted
        syncTimeFields()
        return true
    }
    // Public seam for readers that consume `value` at action time. A SpinBox
    // commits edited text only when the inner text input fires editingFinished
    // (Return or scene-focus loss). A button click that never steals scene focus
    // - a platform whose default button focus policy excludes ClickFocus, and
    // any programmatic activation - therefore leaves the typed text
    // uncommitted, and a submit that validates `value` checks an instant the
    // user has already replaced (#1526 review, CodeRabbit major). Commit the
    // live field text through the same merge path editingFinished takes, so
    // validation and payload see one and the same instant. Returns whether
    // the committed text ended as the picker value (#1550 review): a
    // rejected pending edit keeps the OLD value, and an action-time reader
    // must not silently send it under a user who just tried to replace it.
    function commitPendingEdits() {
        if (unavailable || readOnly || !hasValue)
            return true
        const fields = [hours, minutes, seconds]
        const next = [hours.value, minutes.value, seconds.value]
        let editedPart = -1
        for (let i = 0; i < fields.length; ++i) {
            // exordy medium on #1550 (round 7): a cleared field holds no
            // digits, and the spin machinery parses Number("") as 0 - an
            // empty display text must never convert or commit (22:30 would
            // silently become 22:00). Incomplete text is not a value: check
            // it BEFORE any conversion, reject through the same latch any
            // invalid edit uses, keep the stored deadline, and let the
            // dialog's rejection strip explain the blocked Create.
            const shown = fields[i].displayText
            if (shown !== undefined && shown !== null
                    && String(shown).trim() === "" && fields[i].visible !== false) {
                invalidSelectionCount++
                pendingEditRejected = true
                syncTimeFields()   // restore the accepted display
                return false
            }
            const candidate = fields[i].valueFromText(shown)
            if (candidate !== next[i]) {
                next[i] = candidate
                editedPart = i
            }
        }
        if (editedPart < 0)
            return true
        return selectTimeEdited(editedPart, next[0], next[1],
                                showSeconds ? next[2] : undefined)
    }
    // True while a spin field shows text its own value has not committed
    // yet - the live window before editingFinished fires. Same comparison
    // commitPendingEdits() performs at action time, exposed as a binding.
    // The dialog's Create gate reads it so a typed-but-uncommitted instant
    // cannot be shadowed by a stale stored one (#1526 review, exordy
    // medium round 6: Create stayed disabled behind the replaced deadline).
    readonly property bool hasUncommittedText: {
        if (unavailable || readOnly || !hasValue)
            return false
        return hours.valueFromText(hours.displayText) !== hours.value
            || minutes.valueFromText(minutes.displayText) !== minutes.value
            || (showSeconds && seconds.valueFromText(seconds.displayText) !== seconds.value)
    }
    function syncTimeFields() {
        if (!hasValue)
            return
        timeSyncGuard = true
        restoreField(hours, value.getHours())
        restoreField(minutes, value.getMinutes())
        restoreField(seconds, value.getSeconds())
        timeSyncGuard = false
    }
    // A rejected edit restores the stored instant into a spin field that
    // already holds that value: SpinBox returns early for an unchanged
    // programmatic value and never refreshes the displayed text, so the
    // typed text used to stay on screen under the retained deadline.
    // Restore the field text explicitly whenever the value alone does not
    // trigger a refresh (#1550 review, CodeRabbit minor on the focusless
    // Create path where no editingFinished ever fires).
    function restoreField(field, v) {
        field.value = v
        const input = field.contentItem
        const wanted = pad2(v)
        if (input !== null && input.text !== undefined && input.text !== wanted)
            input.text = wanted
    }
    property bool timeSyncGuard: false
    // Sync on init and whenever the host assigns value, not only after the
    // picker's own selections, so the spin fields never diverge from value.
    // The view follows the value too (reference date-picker.ui.tsx:56 ties the
    // shown month to the value's timestamp): an external or internal change of
    // the selected instant re-anchors the month cursor, while pure browsing
    // leaves the timestamp untouched and keeps the browsed month (#1527 review).
    property real navSyncedTime: -1
    Component.onCompleted: {
        syncTimeFields()
        navSyncedTime = hasValue ? Number(value) : -1
    }
    onValueChanged: {
        // Any change of `value` supersedes a rejected text edit (#1550
        // review): the user's next accepted selection or a host write
        // releases the pendingEditRejected latch.
        pendingEditRejected = false
        syncTimeFields()
        const stamp = hasValue ? Number(value) : -1
        if (stamp === navSyncedTime)
            return
        navSyncedTime = stamp
        if (hasValue) {
            browsedMonth = monthStart(value)
            focusDate = null
            focusDate = focusStartForMonth()
        }
    }

    // ---- month cursor (42-cell matrix, Monday-first, #925 roving grid) ----
    property var browsedMonth: null
    readonly property var anchorDate: hasValue ? value
        : (validDate(minimum) !== null ? new Date(minimum)
           : (validDate(maximum) !== null ? new Date(maximum) : new Date()))
    property var focusDate: null
    readonly property var rovedDate:
        focusDate !== null ? focusDate : (browsedMonth !== null ? browsedMonth : anchorDate)
    readonly property date gridAnchor: {
        const roved = rovedDate
        const first = browsedMonth !== null
            ? browsedMonth : new Date(roved.getFullYear(), roved.getMonth(), 1)
        const offset = (first.getDay() + 6) % 7
        const idx = dayDiff(first, roved) + offset
        if (idx < 0 || idx >= 42)
            return new Date(roved.getFullYear(), roved.getMonth(), 1)
        return first
    }
    function dayDiff(from, to) {
        return Math.round((new Date(to.getFullYear(), to.getMonth(), to.getDate())
            .getTime() - new Date(from.getFullYear(), from.getMonth(), from.getDate()).getTime()) / 86400000)
    }
    function monthStart(d) { return new Date(d.getFullYear(), d.getMonth(), 1) }
    function shiftDate(d, delta) {
        return new Date(d.getFullYear(), d.getMonth(), d.getDate() + delta)
    }
    function cellDate(index) {
        const first = gridAnchor
        const offset = (first.getDay() + 6) % 7
        return shiftDate(first, index - offset)
    }
    function dayEligible(day) {
        return dayValue(day, hasValue ? new Date(value) : null, lowerBound, upperBound, showSeconds) !== null
    }
    function cellEnabled(index) {
        return dayEligible(cellDate(index))
    }
    function localizedCellDate(d) {
        const pattern = localeName === "ru" ? "dddd, d MMMM yyyy" : "dddd, MMMM d, yyyy"
        return Qt.locale(localeName).toString(d, pattern)
    }
    function todaySelectable() {
        return dayEligible(new Date())
    }
    function browse(delta) {
        const anchor = gridAnchor
        browsedMonth = new Date(anchor.getFullYear(), anchor.getMonth() + delta, 1)
        focusDate = null
        focusDate = focusStartForMonth()
    }
    // #925 roving contract: entering a month must start the roving focus on an
    // eligible cell, never a disabled one. The selected day wins when it is
    // visible and eligible; otherwise the first eligible day of the shown
    // month; if none exists, no cell is announced as the active day.
    function focusStartForMonth() {
        // Focus must seed from the displayed month and the rounded bounds
        // even before the first browse: with no browsed month the grid
        // displays the anchor month, and rounding of a bound can cross
        // midnight (a bound at 23:59:30 rounds to the next midnight), so
        // the bare anchor day can be ineligible while the next day is not.
        const month = browsedMonth !== null ? browsedMonth : monthStart(rovedDate)
        if (hasValue && value.getFullYear() === month.getFullYear()
                && value.getMonth() === month.getMonth() && dayEligible(value))
            return new Date(value)
        for (let index = 0; index < 42; index++) {
            const day = cellDate(index)
            if (day.getMonth() === month.getMonth() && dayEligible(day))
                return day
        }
        return null
    }
    function sameDay(a, b) {
        return a.getFullYear() === b.getFullYear() && a.getMonth() === b.getMonth() && a.getDate() === b.getDate()
    }
    function upperFirst(s) { return s.length > 0 ? s.charAt(0).toLocaleUpperCase(localeName) + s.slice(1) : s }
    // One tab stop for the whole grid: roving focus is ONE date, arrows roam
    // in-range cells only, Enter/Space select (calendar release #925 contract).
    function moveFocus(delta) {
        let candidate = shiftDate(rovedDate, delta)
        for (let steps = 0; steps < 42; steps++) {
            const index = dayIndexInGrid(candidate)
            if (index < 0) {
                // #925 contract (calendar release): a candidate that walks off
                // the visible matrix re-anchors the grid to its own month when
                // the day stays inside the selection bounds; at a selection
                // bound the focus stays put instead. The browse cursor moves
                // with the candidate (#1527): a lagging
                // browsedMonth would drag the focus-return anchor back to the
                // month the user walked out of.
                if (dayEligible(candidate)) {
                    browsedMonth = new Date(candidate.getFullYear(), candidate.getMonth(), 1)
                    focusDate = candidate
                }
                return
            }
            if (cellEnabled(index)) {
                focusDate = candidate
                return
            }
            candidate = shiftDate(candidate, delta)
        }
    }
    function dayIndexInGrid(d) {
        const index = dayDiff(gridAnchor, d) + (gridAnchor.getDay() + 6) % 7
        return index >= 0 && index < 42 ? index : -1
    }
    function selectFocused() {
        // #1527 review: a shown month without any eligible day has no roving
        // anchor (focusStartForMonth finds none) and the rovedDate fallback
        // is the ineligible month start. The reference never selects from an
        // unvisitable month, so Enter stays inert there instead of counting
        // a rejected selection.
        if (focusDate === null)
            return
        selectDay(rovedDate)
    }

    // Screen-reader contract: the grid announces the roved day only while it
    // holds an eligible cell — a disabled cell is never announced as active.
    readonly property string gridAnnouncement: {
        if (dayGrid.activeFocus === true) {
            const idx = dayIndexInGrid(rovedDate)
            if (idx >= 0 && cellEnabled(idx))
                return localizedCellDate(rovedDate)
        }
        return ""
    }

    ColumnLayout {
        id: body
        objectName: "dtpBody"
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        spacing: -1 // shared 1 px seam: date panel bottom border == time panel top border

        // ---- date panel (reference DatePicker: w-[371px] rounded-xl p-5) ----
        Rectangle {
            id: datePanel
            objectName: "dtpDatePanel"
            Layout.fillWidth: true
            Layout.preferredHeight: dateColumn.implicitHeight + 40 // p-5
            color: picker.colors["bg-elevated"]
            border.color: picker.colors["border-subtle"]
            border.width: 1
            radius: 12
            topLeftRadius: 12
            topRightRadius: 12
            bottomLeftRadius: 0
            bottomRightRadius: 0

            ColumnLayout {
                id: dateColumn
                objectName: "dtpDateColumn"
                x: 20; y: 20
                width: datePanel.width - 40 // p-5 insets
                spacing: 12

                GridLayout {
                    Layout.fillWidth: true
                    columns: 3
                    rowSpacing: 4
                    ToolButton {
                        id: dtpPrevMonthButton
                        objectName: "dtpPrevMonth"
                        text: "\u2039"
                        font.pixelSize: 18
                        Layout.preferredWidth: 28
                        Layout.preferredHeight: 28
                        enabled: !picker.readOnly && !picker.unavailable
                        Accessible.name: qsTr("Previous month")
                        onClicked: picker.browse(-1)
                        // Reference date-picker.ui.tsx:143 hover affordance
                        // (rounded-md hover:bg-card-bg-active) on the nav stop (#1554).
                        background: Rectangle {
                            radius: 6
                            color: dtpPrevMonthButton.hovered && dtpPrevMonthButton.enabled
                                ? picker.colors["card-bg-active"] : "transparent"
                        }
                    }
                    Label {
                        id: monthLabel
                        objectName: "dtpMonthLabel"
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                        Layout.preferredHeight: 36 // leading-9
                        font.pixelSize: 16 // text-base
                        color: picker.colors["text-primary"]
                        text: picker.upperFirst(Qt.locale(picker.localeName)
                            .toString(picker.gridAnchor, "MMMM yyyy"))
                    }
                    ToolButton {
                        id: dtpNextMonthButton
                        objectName: "dtpNextMonth"
                        text: "\u203A"
                        font.pixelSize: 18
                        Layout.preferredWidth: 28
                        Layout.preferredHeight: 28
                        enabled: !picker.readOnly && !picker.unavailable
                        Accessible.name: qsTr("Next month")
                        onClicked: picker.browse(1)
                        background: Rectangle {
                            radius: 6
                            color: dtpNextMonthButton.hovered && dtpNextMonthButton.enabled
                                ? picker.colors["card-bg-active"] : "transparent"
                        }
                    }
                    Item { Layout.fillWidth: true }
                    Button {
                        objectName: "dtpToday"
                        text: qsTr("Today")
                        Layout.preferredHeight: 24 // h-6
                        Layout.columnSpan: 2
                        Layout.alignment: Qt.AlignRight
                        font.pixelSize: 10
                        enabled: !picker.readOnly && !picker.unavailable && picker.todaySelectable()
                        onClicked: {
                            const now = new Date()
                            picker.browsedMonth = new Date(now.getFullYear(), now.getMonth(), 1)
                            // Re-anchor the roving cursor in the new month
                            // (#1527): a stale focusDate from a
                            // distant browse drags gridAnchor's fallback back
                            // there and hides the selection just made.
                            picker.focusDate = null
                            picker.selectDay(now)
                            picker.focusDate = picker.focusStartForMonth()
                        }
                    }
                }

                // Localized weekday header (Monday-first matrix, pinned contract).
                GridLayout {
                    Layout.fillWidth: true
                    columns: 7
                    rowSpacing: 0
                    columnSpacing: 2
                    Repeater {
                        model: 7
                        delegate: Label {
                            required property int index
                            Layout.fillWidth: true
                            horizontalAlignment: Text.AlignHCenter
                            font.pixelSize: 12 // text-xs
                            color: picker.colors["text-muted"]
                            text: Qt.locale(picker.localeName).dayName((index + 1) % 7, Locale.ShortFormat)
                        }
                    }
                }

                GridLayout {
                    id: dayGrid
                    objectName: "dtpDayGrid"
                    Layout.fillWidth: true
                    columns: 7
                    rowSpacing: 2
                    columnSpacing: 2
                    activeFocusOnTab: !picker.readOnly && !picker.unavailable
                    // Disabling revokes active focus and blocks key delivery,
                    // so a picker that turns read-only mid-interaction cannot
                    // keep roaming months through the focused grid (#1527).
                    enabled: !picker.readOnly && !picker.unavailable
                    Accessible.role: Accessible.Table
                    Accessible.name: picker.gridAnnouncement
                    onActiveFocusChanged: {
                        if (activeFocus) {
                            // Returning focus restores an eligible cell
                            // (selected day, else first eligible day of the
                            // shown month) - never the bare first-of-month
                            // fallback that can sit below the minimum and
                            // then reject Enter (#1527).
                            if (picker.focusDate === null)
                                picker.focusDate = picker.focusStartForMonth()
                        } else {
                            picker.focusDate = null
                        }
                    }
                    Keys.onPressed: (event) => {
                        switch (event.key) {
                        case Qt.Key_Left:  picker.moveFocus(-1); break
                        case Qt.Key_Right: picker.moveFocus(1); break
                        case Qt.Key_Up:    picker.moveFocus(-7); break
                        case Qt.Key_Down:  picker.moveFocus(7); break
                        case Qt.Key_Return:
                        case Qt.Key_Enter:
                        case Qt.Key_Space:
                        case Qt.Key_Select: picker.selectFocused(); break
                        default: return
                        }
                        event.accepted = true
                    }
                    Repeater {
                        model: Array.from({ length: 42 }, (_, i) => i)
                        delegate: Item {
                            id: cell
                            required property int modelData
                            objectName: "dtpCell-" + modelData
                            Layout.fillWidth: true
                            Layout.preferredHeight: 28 // h-7
                            readonly property var cellDate: picker.cellDate(modelData)
                            readonly property bool inMonth: cellDate.getMonth() === picker.gridAnchor.getMonth()
                            readonly property bool inRange: picker.cellEnabled(modelData)
                            readonly property bool selected:
                                picker.hasValue && picker.sameDay(cellDate, picker.value)
                            readonly property bool roved: picker.sameDay(picker.rovedDate, cellDate)
                            readonly property bool interactive:
                                inRange && !picker.readOnly && !picker.unavailable
                            // Reference date-picker.ui.tsx:237 gives every
                            // interactive, unselected day cell the
                            // hover:bg-card-bg-active fill (#1554). Selection
                            // and the roving focus fill keep priority: the
                            // reference branch chain applies hover only in
                            // their absence.
                            readonly property bool hoverCue: cellMouse.containsMouse
                                && interactive && !selected
                                && !(roved && dayGrid.activeFocus)
                            // Hover fill sits below the selection/focus fills.
                            Rectangle {
                                anchors.fill: parent
                                radius: 6
                                visible: cell.hoverCue
                                color: picker.colors["card-bg-active"]
                            }
                            // Selection/focus fills mirror the pinned calendar
                            // mini-grid pattern (accent fill + on-accent text,
                            // accent-soft for the roving ring).
                            Rectangle {
                                anchors.fill: parent
                                radius: 6
                                visible: cell.selected || (cell.roved && dayGrid.activeFocus)
                                color: cell.selected ? picker.colors["accent"]
                                    : picker.colors["accent-soft"]
                            }
                            Text {
                                anchors.centerIn: parent
                                font.pixelSize: 14 // text-sm
                                color: cell.selected ? picker.colors["on-accent"]
                                    : (cell.inMonth ? picker.colors["text-primary"]
                                       : picker.colors["text-muted"])
                                opacity: cell.inRange ? (cell.inMonth ? 1.0 : 0.6) : 0.35
                                text: String(cell.cellDate.getDate())
                            }
                            MouseArea {
                                id: cellMouse
                                anchors.fill: parent
                                enabled: cell.interactive
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: picker.selectDay(cell.cellDate)
                            }
                        }
                    }
                }
            }
        }

        // ---- time panel (reference TimePicker: w-[371px], h-8 controls) ----
        Rectangle {
            id: timePanel
            objectName: "dtpTimePanel"
            Layout.fillWidth: true
            Layout.preferredHeight: timeRow.implicitHeight + 24
            color: picker.colors["bg-elevated"]
            border.color: picker.colors["border-subtle"]
            border.width: 1
            radius: 12
            topLeftRadius: 0
            topRightRadius: 0
            bottomLeftRadius: 12
            bottomRightRadius: 12

            RowLayout {
                id: timeRow
                objectName: "dtpTimeRow"
                x: 12; y: 12
                width: timePanel.width - 24 // p-3 insets
                spacing: 4
                TimeField {
                    id: hours
                    objectName: "dtpHours"
                    palette: picker.colors
                    visible: !picker.readOnly
                    Layout.preferredWidth: 72
                    Layout.preferredHeight: 32 // h-8
                    from: 0
                    to: 23
                    editable: !picker.readOnly
                    enabled: picker.hasValue && !picker.readOnly && !picker.unavailable
                    textFromValue: function (v) { return picker.pad2(v) }
                    valueFromText: function (text, loc) {
                        const n = Number(text)
                        return Number.isFinite(n) ? n : value
                    }
                    Accessible.name: qsTr("Hours")
                    onValueModified: if (!picker.timeSyncGuard)
                        picker.selectTimeEdited(0, value, minutes.value,
                                                picker.showSeconds ? seconds.value : undefined)
                }
                Label {
                    text: ":"
                    visible: !picker.readOnly
                    font.pixelSize: 16
                    color: picker.colors["text-primary"]
                }
                TimeField {
                    id: minutes
                    objectName: "dtpMinutes"
                    palette: picker.colors
                    visible: !picker.readOnly
                    Layout.preferredWidth: 72
                    Layout.preferredHeight: 32
                    from: 0
                    to: 59
                    editable: !picker.readOnly
                    enabled: picker.hasValue && !picker.readOnly && !picker.unavailable
                    textFromValue: function (v) { return picker.pad2(v) }
                    valueFromText: function (text, loc) {
                        const n = Number(text)
                        return Number.isFinite(n) ? n : value
                    }
                    Accessible.name: qsTr("Minutes")
                    onValueModified: if (!picker.timeSyncGuard)
                        picker.selectTimeEdited(1, hours.value, value,
                                                picker.showSeconds ? seconds.value : undefined)
                }
                Label {
                    text: ":"
                    font.pixelSize: 16
                    color: picker.colors["text-primary"]
                    visible: picker.showSeconds && !picker.readOnly
                }
                TimeField {
                    id: seconds
                    objectName: "dtpSeconds"
                    palette: picker.colors
                    visible: picker.showSeconds && !picker.readOnly
                    Layout.preferredWidth: 72
                    Layout.preferredHeight: 32
                    from: 0
                    to: 59
                    editable: !picker.readOnly
                    enabled: picker.hasValue && !picker.readOnly && !picker.unavailable
                    textFromValue: function (v) { return picker.pad2(v) }
                    valueFromText: function (text, loc) {
                        const n = Number(text)
                        return Number.isFinite(n) ? n : value
                    }
                    Accessible.name: qsTr("Seconds")
                    onValueModified: if (!picker.timeSyncGuard)
                        picker.selectTimeEdited(2, hours.value, minutes.value, value)
                }
                // Reference readOnly renders a static display only, with no
                // interactive targets (#1527 review): the spin fields and the
                // separators are hidden and the value is rendered from the
                // stored date directly, never from the disabled editors.
                Label {
                    objectName: "dtpReadonlyValue"
                    visible: picker.readOnly && picker.hasValue
                    color: picker.colors["text-primary"]
                    font.pixelSize: 14 // text-sm
                    text: picker.hasValue
                        ? Qt.formatDateTime(picker.value,
                            picker.showSeconds ? "yyyy-MM-dd HH:mm:ss" : "yyyy-MM-dd HH:mm") : ""
                }
                Item { Layout.fillWidth: true }
            }
        }
    }
}