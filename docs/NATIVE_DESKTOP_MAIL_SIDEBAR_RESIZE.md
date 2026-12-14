# Mail: user-resizable folders panel (issue #1609)

Status: drafting (P2-high, parity). Reference: workspace_ui
`09a071d4cb32d38556d68f23ebc5e1f46874a6f5`.

## Why

The reference mail page lets the user resize the folders panel by pointer
drag and by keyboard and persists the width across restarts inside
viewport-derived bounds. The native page keeps a fixed formula width
(`NativeMailPage.qml:1385`, `max(180, min(317, round(20%w)))`) with no way to
drag or persist a user width. This is a parity clone of shipped behaviour:
mirror the measured geometry and interaction, no restyle, no new surface.

## Reference contract (workspace_ui 09a071d4)

Sources:

- `packages/web/src/applications/mail/features/mailbox/mail-sidebar.ui.tsx:585-598` -
  resize config: storage name `workspace-mail-sidebar-width`, accessible label
  i18n key `mail.sidebar.resize` ("Resize mail folders panel"), default width
  `max(180, min(317, round(20vw)))` (the old fixed `w-[317px]` class removed),
  bounds `min 180`, `max max(180, min(600, round(40vw)))`.
- `packages/web/src/shared/ui/sidebar/sidebar.ui.tsx:29-140` - shared
  ResizableSidebar (same component as the calendar panels already cloned by
  `docs/NATIVE_DESKTOP_CALENDAR_RESIZABLE_PANELS.md`): handle 8 px wide
  (`w-2`), full height, at the panel inner edge (`-right-1`),
  `cursor: col-resize`, `role=slider tabIndex=0`,
  `aria-orientation=vertical` + `aria-valuemin/max/now`; 2 px accent pill
  (`after:inset-y-3 after:rounded-full after:bg-accent`, opacity 0 -> 1 on
  hover/focus-visible/active). Drag: window-level pointermove,
  `width = startWidth + dx`, clamped on every change; during drag the body
  gets `cursor: col-resize` and `user-select: none`, restored on release and
  pointercancel. Keyboard: ArrowLeft/ArrowRight step 16 px, 40 px with Shift;
  Home -> min, End -> max.
- `packages/web/src/shared/ui/sidebar/sidebar-width.hook.ts:1-47` - width
  persisted under the storage name; every read and change re-clamps
  (`min(max, max(min, round(w)))`) against the viewport-aware bounds; storage
  failures degrade to the default width and never break layout.
- i18n: `mail.sidebar.resize` - en "Resize mail folders panel"; ru carries the
  matching translation at the sha.
- States: light + dark, ru + en; idle; handle hover (accent indicator);
  dragging; keyboard focus; narrow window (max bound shrinks with viewport).

## Native design

Reuses the proven calendar resizable-panel pattern, with the mail bounds:

- Panel width (`NativeMailPage.qml`): the existing formula stays as the
  default; a stored user width (when set) takes precedence. Both re-clamp on
  every relayout against `min 180`, `max max(180, min(600, round(40%w)))`,
  so window resizes re-clamp stored widths like the reference hook.
- Persistence (`src/native-preferences.cpp`): new stored key
  `mail.sidebar.width` (QSettings-backed), clamped on read and on write;
  failures degrade to the default. Mirrors the calendar stored widths.
- Handle: a dedicated handle item on the folders panel inner edge, 8 px wide,
  full panel height, `Qt.ColResizeCursor` (the reference CSS is
  `col-resize`; same native cursor the calendar handles shipped, #1478);
  hover/focus/drag paints a 2 px
  accent pill (`inset-y-3`, radius 999) per the reference indicator;
  `Accessible.Role: Slider`, orientation vertical,
  `Accessible.Name: qsTr("Resize mail folders panel")` + ru catalog entry;
  `Accessible.valueText`/min/max exposed where Qt supports it.
  Keyboard: ArrowLeft/ArrowRight +/-16 px, Shift +/-40 px, Home/End ->
  min/max, via Keys handlers on the focusable handle
  (`activeFocusOnTab: true`).
- Drag: MouseArea drag on the handle with delta applied to the start width,
  clamped; cursor override while dragging (native equivalent: window cursor
  shape set on drag start, restored on release/cancel). No text selection
  concept needed natively.

## Acceptance (window witnesses, native-mail family)

1. Handle exists: 8 px wide strip with accessible name "Resize mail folders
   panel" (en) and the ru translation under the ru locale, on the folders
   panel inner edge.
2. Keyboard: focusing the handle and pressing ArrowRight widens the panel by
   16 px; Shift+ArrowRight by 40 px; Home clamps to 180; End clamps to
   `max(180, min(600, round(40% window width)))` (+/-1 px).
3. Pointer drag through the handle changes the panel width by the drag delta,
   clamped to the bounds.
4. QSettings round trip: a chosen width survives an app restart; a mid-session
   window resize re-clamps it back into bounds.

CTest group to extend: the native-mail window bucket family in
`packages/native/CMakeLists.txt`.

## Out of scope

- Any visual restyle of the folders panel itself (content untouched).
- Collapse behaviour and folder CRUD (already shipped separately).
