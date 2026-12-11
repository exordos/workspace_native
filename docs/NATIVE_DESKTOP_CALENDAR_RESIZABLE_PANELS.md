# Calendar: user-resizable calendars/events side panels (issue #1478)

Status: implementing (P3-normal, parity). Reference: workspace_ui
`fa6eb9f6ca71cf667c0032d6a8197182401bfed5` (contract unchanged since upstream
035aecdb3).

## Why

The reference Calendar lets the user resize the left calendars panel and the
right events panel by pointer drag and by keyboard, and persists each width
per side. The native page keeps fixed read-only widths
(`NativeCalendarPage.qml:43-44`), so the shipped reference behaviour is not
reproducible natively. This is a parity clone of shipped behaviour: mirror the
measured geometry and interaction, no restyle, no new design surface.

## Reference contract (workspace_ui fa6eb9f6)

Sources:

- `packages/web/src/shared/ui/sidebar/sidebar.ui.tsx` - shared resizable
  Sidebar. Handle: 8 px wide (`w-2`), full height, absolutely positioned at
  the panel edge (`-right-1` for left panels, `-left-1` for right panels, so
  it straddles the border +/- 4 px), `cursor: col-resize`, `touch-action:
  none`, `role=slider tabIndex=0` with `aria-orientation=vertical` and
  `aria-valuemin/max/now`; indicator is a 2 px accent bar (`after:w-0.5
  after:inset-y-3 after:bg-accent`) with opacity 0 -> 1 on
  hover/focus-visible/active.
  Drag: window-level pointermove; `width = startWidth + dx * (left ? 1 : -1)`
  (`-1` for right panels); clamped on every change.
  Keyboard: ArrowLeft/ArrowRight step 16 px, 40 px with Shift, direction
  flipped for right panels; Home snaps to min, End snaps to max.
- `packages/web/src/shared/ui/sidebar/sidebar-width.hook.ts` - width stored
  per `storageKey`; every render re-clamps against the viewport-aware bounds
  (`clamp = min(max, max(min, round(w)))`), so window resizes re-clamp
  persisted widths; storage failures never break layout.
- `packages/web/src/applications/calendar/pages/calendar-sidebar-resize.ui.tsx`
  - bounds `min 208`, `max = max(208, min(600, round(40vw)))`; left default
  `max(208, min(260, round(16.51vw)))`; right default `315` px ("match the
  fixed right panel width in the messenger"); storage keys
  `workspace-calendar-sidebar-left-width` / `workspace-calendar-sidebar-right-width`.
- `packages/web/src/applications/calendar/pages/calendar-workspace.ui.tsx` +
  `calendar-workspace.css` - both panels get `resize`; at viewport <= 880 px
  (single-column stack) the right resize handle is `display: none`.
- i18n: `calendarUi.navigation.resizeCalendars` / `resizeEvents` -
  "Resize calendars panel" / "Resize events panel"; ru.json (fa6eb9f6):
  "Изменить ширину панели календарей" / "Изменить ширину панели событий".

## Native design

- Panel widths (`NativeCalendarPage.qml`): the fixed formulas
  `min(320, 30%w)` / `min(320, 23%w)` are replaced by the reference model -
  stored preferred width when set, otherwise the reference default formula
  evaluated against the page width (`16.51%w` clamped `[208, 260]` for the
  calendars panel, `315` for the events panel). `sidebarWidth` /
  `agendaWidth` keep their names and every existing consumer (mini-calendar
  cell width, header margins, docked detail column) keeps reading them.
  Both widths re-clamp on every relayout, so window resizes re-clamp stored
  widths exactly like the reference hook.
  Bounds (both panels): `min 208`, `max = max(208, min(600, round(40%pageWidth)))`.
- Persistence (`src/native-preferences.cpp`): two new stored widths
  `layout/calendarSidebarWidth` and `layout/calendarAgendaWidth` (new
  Q_PROPERTYs `calendarSidebarPreferredWidth` / `calendarAgendaPreferredWidth`,
  same shape as `layout/sidebarWidth`). `0` means "unset, use the default
  formula" (the reference treats an absent localStorage key the same way).
  The page writes clamped values; `setSidebarPreferredWidth`-style reset
  returns them to unset.
- Handles (`NativeCalendarPage.qml`, house idiom from the main
  `sidebarResizeHandle` in `Main.qml:8204-8221`): 8 px `MouseArea`,
  `Qt.ColResizeCursor` (reference uses `col-resize`), full page height, at
  `sidebarWidth - 4` (left) and `width - agendaWidth - 4` (right), so each
  straddles its panel border by 4 px. Drag start snapshots
  `startWidth`, move sets `preferences.calendar*PreferredWidth` clamped;
  the right handle flips the delta sign.
  A 2 px accent indicator (`colors["accent"]`, 12 px inset from top and
  bottom) sits in each handle with opacity 0, shown on hover, press, or
  keyboard focus - mirroring the reference `after:` bar.
  Accessibility: `Accessible.role: Accessible.Slider` plus the reference
  name (`qsTr("Resize calendars panel")` / `qsTr("Resize events panel")`).
  Qt 6.10 Quick exposes no value-range properties on the `Accessible`
  attached type, so no `minimumValue` / `maximumValue` / `currentValue`
  equivalent ships (deviation below); live widths stay readable through the
  page's `sidebarWidth` / `agendaWidth`.
  Keyboard: focus arrives on click (the handle is deliberately NOT a tab
  stop - deviation below), then ArrowLeft/ArrowRight step 16 px (40 with
  Shift, right panel inverted), Home -> min, End -> max.
  Visibility: the left handle is part of the wide three-column layout and
  hides when the page stacks (`!wideLayout`, page width < 1060); the right
  handle exists in every wide layout that shows a side events column -
  the week or month view without an open detail, or a docked detail in any
  view (`wideLayout && (dockedDetail || (!dockedDetail && viewMode is
  week/month))`); the day view embeds its agenda in the main pane and keeps
  no side column. This subsumes the reference "viewport
  <= 880 px hides the right handle" rule (the reference stacks right panel
  away long before 880 px; native stacks at its own 1060 page-width
  threshold).
- i18n: the two new `qsTr` strings are added to
  `packages/native/translations/workspace_ru.ts` under the existing
  `NativeCalendarPage` context with the reference ru.json texts.

## Deviations (recorded)

- `aria-orientation=vertical` has no QML `Accessible` attached equivalent in
  Qt 6.10 (no `Accessible.orientation` property); the slider role plus name
  is the portable part. Recorded, not emulated.
- `aria-valuemin/max/now` likewise: Qt 6.10 Quick's `Accessible` attached
  type exposes no value-range properties (unlike widgets'
  QAccessibleValueInterface - confirmed by qmllint `missing-property`
  against the 6.10 module). The handle keeps `Accessible.role: Slider` +
  name; live widths stay readable through the page's `sidebarWidth` /
  `agendaWidth` (the window cases read those).
- The reference handle is a natural tab stop (`tabIndex=0`) and the native
  handles join the tab chain the same way: `focusPolicy: Qt.TabFocus` +
  `activeFocusOnTab: true` - keyboard-only users must reach both handles.
  The keyboard pin rule is honoured by placement: the handle instances are
  declared after every always-present page control, and the page's dialog
  and overlay siblings (meeting dialog, event detail, delete confirmation)
  are hidden until opened and add no tab stops while closed, so the two
  stops sit after every tab-adjacency-pinned pair and hidden handles (narrow
  layouts, absent side column) drop out of the chain automatically. The
  arrow/Home/End keys drive the handle from focus; the window case walks the
  real Tab chain to witness reachability (no `forceActiveFocus` shortcut).
- Reference viewport percentages are computed on `window.innerWidth`; the
  native page evaluates the same percentages on its own width (the page is
  inset by the main sidebar), so px results differ slightly at the same
  window size. The page width is the native analogue of the reference grid
  viewport and keeps the clamp honest.

## Acceptance (native-window group)

- Drag the left handle: width changes and clamps to [208, min(600, 40%)];
  persisted across page re-entry (and app restart).
- Handle keyboard: ArrowRight +16 px, Shift+ArrowRight +40 px, Home -> min,
  End -> max; the right handle inverts the drag and arrow directions.
- Narrow layout (page stacked): right handle hidden.
- Handles expose the slider role and name (value range recorded as a Qt
  6.10 deviation above).
- All pre-existing calendar window cases stay green (defaults land near the
  old fixed widths; the reference formulas must not break the pinned
  mini-calendar/agenda geometry).
