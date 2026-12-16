# Native Calendar Week Scroll (infinite week strip)

Status: draft for review (issue #1604).
Reference: `workspace_ui` `46cf6b3f0a9f2a8dcc5e23f7ce84e563cc8bd104`
(reference PR #478, reference release 0.12.0). Fidelity class:
parity-preserving clone of an existing reference surface; no deviation
proposed for the scroll behaviour itself.

## 1. Reference contract (measured at the sha above)

- `packages/web/src/applications/calendar/model/calendar-ranges.lib.ts:17` -
  `CALENDAR_WEEK_BUFFER = 2`; `getCalendarGridRanges` returns the active week
  plus two weeks on each side (5 slots total, 35 days requested).
- `features/schedule/calendar-week-scroll.hook.ts` (251 lines):
  - `CURRENT_WEEK = 2`, `LAST_WEEK = 4` - the current week is rendered in the
    middle slot of a 5-slot strip; `SCROLL_END_DELAY = 140 ms` fallback
    settle when the engine has no `scrollend` event.
  - Scroll settle (`finishScroll`): the week whose span contains the viewport
    center becomes the active week; the active date shifts by whole weeks
    (`moveCalendarDay(date, (index - CURRENT_WEEK) * 7)`), the in-week offset
    is carried over, and the surface is repositioned so the new week again
    sits in slot 2 - the recenter is invisible (same dates stay at the same
    screen x).
  - A visible-week bitmask keeps only slots inside the viewport non-`inert`;
    focus inside a leaving slot is escaped to the viewport first.
  - `frozenRange` holds the rendered hour range while a week switch settles;
    `keepVisibleHour` preserves the top visible hour across the switch
    ("the hour band does not jump").
  - Keyboard: `ArrowLeft`/`ArrowRight` on the strip itself (target ===
    currentTarget) move one week.
  - Resize re-measures and keeps the fractional week offset.
- `features/schedule/calendar-schedule.css`:
  - `.calendar-week`: `scroll-snap-type: x mandatory`,
    `overscroll-behavior-inline: contain`, `overflow-anchor: none`,
    `--calendar-hour-gutter: 72px` (native keeps its own 42 px gutter).
  - `.calendar-week__surface`:
    `--calendar-week-min: calc(5 * 94px + 2 * 68px)` = 606 px minimum week
    width; inline-size = `max(window * (100% - gutter) + gutter,
    window * 606px + gutter)` over the 5 slots - a viewport narrower than the
    minimum gets horizontal scrolling instead of squeezed columns.
  - `.calendar-week__days`:
    `repeat(5, minmax(94px, 1.85fr)) repeat(2, minmax(68px, 1fr))` - weekday
    columns are 1.85 elastic units with a 94 px floor, weekend columns 1 unit
    with a 68 px floor (Monday-first weeks: columns 5 and 6 are the weekend).
  - Hour gutter labels are sticky-inline-start and headings sticky-block-start
    (labels stay pinned while weeks slide horizontally).
  - `scroll-snap-align: start` on each week's days block - "a longer gesture
    can pass intermediate weeks before snapping".

## 2. Native today

`packages/native/qml/NativeCalendarWeek.qml` renders one week: uniform
`columnWidth = (width - gutter) / 7` (gutter 42 px), a pinned header row, an
all-day vertical Flickable and the timeline Flickable (24 h band, working-day
anchor with `userAnchored`, #986/#1013 rules). Week change is vertical-only
today: header `calendarPrev`/`calendarNext` (`NativeCalendarPage.qml:397`,
`:430`) or the mini calendar move `selectedDate`; the page derives
`dates` from `page.weekStart(selectedDate)` and filters
`controller.calendarEvents` client-side via `visibleEvents`. The fetched
window is requested with `requestCalendarWindow(from, to)` for the visible
week only.

## 3. Design

### 3.1 Data window

- Week view requests the 5-slot window: `[weekStart - 14d, weekStart + 21d)`
  (35 days), mirroring `getCalendarGridRanges`. The controller guard works on
  plain `from`/`to`, so only the page-side window computation changes.
- `NativeCalendarWeek` receives the active-week `dates` and derives the strip
  dates itself (`dates[0]` shifted by (-2..+2) weeks); each slot arranges its
  own day columns with the existing `arrange()`/lane logic. Slots fully
  outside the fetched window (can happen transiently mid-shift) render the
  empty grid, matching the reference empty-week state.

### 3.2 Strip geometry

- New horizontal Flickable `weekStrip` (objectName `calendarWeekStrip`) wraps
  header, all-day row and timeline side by side; `boundsBehavior:
  StopAtBounds` (the `contain` analogue). `contentWidth = 5 * weekWidth` with
  `weekWidth = max(week.gutter + availableColumnsWidth, 42 + 606)` - the
  606 px minimum plus the native 42 px gutter; horizontal scrolling appears
  automatically under the minimum instead of column squeezing (acceptance 2).
- Column widths per slot: weekday columns share 1.85 units each, weekend
  columns 1 unit, floors 94/68 px - computed from `weekWidth` in one place
  replacing `columnWidth`; all three bands read the same values so their
  columns stay aligned.
- Sticky hour gutter: the 24 labels move to a left-pinned overlay column
  (background = `colors["bg"]`, clipped, width = gutter) whose label
  `y = index * hourHeight - scroll.contentY`. Headings stay pinned
  vertically as today; they scroll horizontally with the strip content.

### 3.3 Snap, recenter, and "infinite"

- Settle oracle: drag end (`onDragEnded`/`onFlickEnded`) OR a 140 ms
  `contentX`-quiet Timer (the `SCROLL_END_DELAY` analogue - covers wheel and
  trackpad momentum). A settled strip animates `contentX` to the nearest slot
  boundary (QPropertyAnimation), like `scroll-snap-type: x mandatory`.
- When the settled viewport-center slot index `i != 2`, the component emits
  `weekShifted(i - 2)`; the page shifts `selectedDate` by whole weeks and the
  strip re-instantiates the slots around the new center and resets
  `contentX` to the center-slot boundary in the same frame - the visible
  dates keep their screen x, so the recenter is invisible (acceptance 1).
  Longer gestures may pass intermediate slots before settling, matching the
  reference comment in `.calendar-week__days`.
- Programmatic week changes (prev/next buttons, mini calendar, date pick)
  re-center the strip on slot 2 with in-week offset 0, except a click inside
  an adjacent slot, which carries that slot's local offset - the reference
  `requestedWeek` behaviour (acceptance 3: selecting a date in an adjacent
  week scrolls the strip to that week).
- "Infinite" is buffer + recenter, never unbounded content: content stays
  5 slots wide at all times.

### 3.4 Vertical hour band stability

- The timeline keeps one global 24 h band; per-slot `firstHour`/`frozenRange`
  need no port because the band never resizes. Acceptance 4 is enforced by
  two guards: the working-day auto-anchor (`showWorkingDay`) must NOT re-fire
  on strip-driven shifts (only on week entry / initial show), and
  `scroll.contentY` is left untouched across slot re-instantiation -
  generalising the existing `userAnchored` rules (#986, #1013).
- Test witness must read the settled contentX with a sample-to-sample
  stability poll (delta < 0.5 per 100 ms) before geometry assertions - the
  known flick-settle race (#986 family).

### 3.5 Keyboard

- `Keys.onLeftPressed`/`onRightPressed` on the strip root shift one week
  (mirrors the reference `onKeyDown` guard), with `activeFocusOnTab: true`
  on the strip stop. Before landing, grep the window-test keyboard pins
  (#924/#925 family) - inserting a focusable stop inside a tab-adjacency-
  pinned span reddens those cases; the strip span is outside the mini-grid
  pins but this must be verified, not assumed.

## 4. Acceptance (issue #1604) mapped to tests

New window-layer cases (calendar group; buckets regenerate per lane
contract):

1. `weekStripDragSnapsToAdjacentWeek` - synthetic horizontal drag past the
   boundary, settle (stability-poll contentX), assert `selectedDate` moved
   +7 days and the strip shows the same week centered.
2. `weekStripRecentersInvisibly` - after settling on an outer slot, record
   the first visible day-heading x/date map before and after the recenter:
   identical mapping (no jump).
3. `weekStripKeepsMinimumColumnWidths` - resize the window below
   606 + 42 px: weekday columns stay >= 94 px, weekend >= 68 px, strip
   `contentWidth > width` (horizontal scroll available).
4. `weekStripHourBandStableAcrossWeekChange` - vertical `contentY` unchanged
   across a strip-driven week shift and across the recenter.
5. `weekStripSelectAdjacentWeekDateScrollsStrip` - click a date in a
   neighbouring slot; selectedDate follows and the strip centers that week.
6. `weekStripKeyboardArrowsShiftWeek` - strip focused: Left/Right shift one
   week; existing keyboard pin cases stay green.

Regression surface to re-run and grep for stale literals in the same PR:
existing calendar layout pins in the window buckets (mini grid, month grid,
`calendarPrev`/`calendarNext` header cases), locale/case ru + en, light +
dark.

## 5. Notes and recorded deviations

- Native keeps its own 42 px hour gutter (reference is 72 px); this is an
  existing native measurement from the calendar rebuild, not a new deviation.
- Qt has no `inert` attribute: all five slots render live content; the
  bitmask/inert logic is a DOM accessibility concern that maps to "slots
  outside the viewport are not focus targets" - Qt's Flickable already
  excludes off-strip content from pointer delivery inside the clip. If a
  keyboard audit finds off-slot chips tab-reachable, gate `activeFocusOnTab`
  per slot by the viewport index.
- No server-side gap: week events already come from the existing windowed
  endpoint; only the requested window widens.
