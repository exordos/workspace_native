# Unified row-list dividers (panel menu scheme)

Subtask #1447 of #1443. Reference: workspace_ui
`a0f5a195497da65f15c66b5699f7892a8848b82a`,
`packages/web/src/shared/ui/panel-menu-row/panel-menu-list.css` +
`panel-menu-list.ui.tsx`.

## Reference contract (measured at the sha above)

- `PanelMenuList` draws a 1 px divider (`--color-border-subtle`) above every
  child except the first (`> * + *::before`), `left/right` inset
  `--panel-menu-divider-inset`: 16 px (`regular`, default), 8 px (`compact`),
  0 (`none`).
- Hover or `:focus-visible` of a row's interactive button hides that row's own
  divider and the next sibling's divider (both at `opacity: 0`); a disabled
  button never hides dividers, and a hovered/focused expanded row
  (`aria-expanded="true"`) hides only its own divider, not the next one. The
  `aria-expanded` gate appears only in the `+ *::before` (next-sibling) CSS
  clauses: an expanded row keeps its own top divider while it is neither
  hovered nor keyboard-focused (reappearing on leave like any other row).
- Inset per surface in this scope: user menu `regular` (16), user settings
  option panes `none` (0), topic option list inside channel info `none` (0).
- The hovered row's background fills the row box, so the divider must vanish
  exactly on the hover boundary, not fade.

## Decision

One shared native helper, not per-page dividers. `qml/NativeListDivider.qml`
paints only the line (1 px, `border-subtle`, `inset` on both sides); each
surface wires visibility because the suppression inputs live in the rows:

- `NativeAccountMenuRow` gains an opt-in contract used by the account menu:
  `topDivider` (line above this row), `topDividerInset` (absolute inset minus
  the list's own x offset, because the divider is a child of the row and adds
  zero layout height), `topDividerPeerHidden` (fed by the list from the
  preceding item), and read-only `dividerHideSelf` / `dividerHideNext`
  (`enabled && (hovered || visualFocus)`, the next-side gated off while the row
  is `expanded`). `visualFocus` is the keyboard analogue of CSS
  `:focus-visible` on the Basic style.
- Plain `Button` row delegates (channel-info topic rows, account preference
  options) repeat the same expression inline with the `Repeater` id for the
  preceding peer (`itemAt(index - 1)`).

Why the divider is a child of the row, not a sibling layout item: it keeps
every existing geometry pin intact (no extra layout height, rows were already
adjacent or 1 px spaced) and reproduces the CSS `::before` positioning (top
edge of the row).

## Alignment in this subtask

- `NativeAccountMenu.qml` (regular inset: divider sits 16 px from the drawer
  edge; the row list itself starts at `rowInset` 8, so rows pass
  `topDividerInset: 8`). Dividers above `externalAccountsToggle` (inside
  `NativeExternalAccountBlock`, which forwards its toggle row's
  `dividerHideNext`), personal info, status, appearance, diagnostics, clear
  cache, language sub-rows, and refresh. Section heads keep the existing
  `SectionDivider` group separators - the reference keeps `space-y-5` section
  gaps plus `SectionLabel` between lists, so group separators stay as-is.
- `NativeAccountPreferences.qml` option panes (inset `none`): each option row
  paints its own top divider for `index > 0` (and the palette run right below
  the theme separator keeps its divider); the former mode/palette separator
  block is restyled to inset 0 to join the scheme. Panes keep their existing
  spacing, so no option geometry moves.
- `NativeChannelTopics.qml` (channel info option list, reference
  `right-panel-topic-list.ui.tsx` `RightPanelOptionList` default variant =
  inset `none`): topic row `index > 0` gets the divider, hover/focus
  suppression via the previous row peer.
- `NativeCalendarPage.qml` sidebar catalog rows (reference
  `applications/calendar/features/navigation/calendar-sidebar.ui.tsx:88`,
  `PanelMenuList inset="compact"`): filter row `index > 0` gets the divider
  at inset 8, hover/focus suppression via the previous row peer (#1449).

## Deviations (recorded)

- The reference hides the divider and swaps the row background on hover in the
  same frame; native keeps its 1 px inter-row gaps (`accountActions` spacing 1,
  option pane spacing 2), so the divider sits inside the top pixel of the
  lower row instead of exactly between two painted rows. Within 1 px of the
  reference and required to keep the pinned row geometry.
- Rows that are not interactive (current-server block, disk-cache details)
  never hide dividers, matching the CSS button-scoped selectors.
- Internal rows of the expanded external-accounts block keep their existing
  look; their per-row dividers are outside this subtask's listed surfaces.
- Member cards in `NativeChannelInfo.qml` are reference member cards, not
  panel-menu rows, and stay divider-free.
- The reference's calendar CalDAV account list and calendar catalog dialog
  lists (`calendar-caldav-dialog.ui.tsx:215`, `calendar-catalog-dialog.ui.tsx:71`,
  both inset `none`) have no separate native counterpart yet: native's CalDAV
  entry is the form-only `NativeGroupwareAccountDialog` opened from
  `NativeExternalAccountBlock`, with no account/catalog row list. They get
  the scheme (inset 0) when those dialog lists ship (#1449 records the scope).

## Witnesses

`native-native-window` cases assert divider presence between consecutive rows
(1 px height, `border-subtle` color in light and dark), the per-surface inset
(16 px from the drawer edge in the account menu, 0 px full-width in the option
panes and topic list, 8 px compact in the calendar sidebar), and hover
suppression of the hovered row's own divider.

## Surfaces added in #1448

Reference: workspace_ui `a0f5a195497da65f15c66b5699f7892a8848b82a`.

- `NativeTopicSummarySettingsDialog.qml` common-gates tab (reference
  `chat-details/topic-summary/topic-summary-gates-section.ui.tsx`): the two
  gate switch rows are wrapped in a `rounded-xl` (12 px) 1 px `border-subtle`
  card on `bg-card-bg`, and the seam between the global row and the project
  row carries the divider with the `regular` inset of 16 px from the card
  edge. The reference rows are full-width `button` elements (`px-4 py-1.5`,
  min height 32 px -> a 44 px native row box), so the CSS suppression clause
  applies: `channelTopicSummaryGatesDivider` hides while either gate row's
  switch is hovered or keyboard-focused, and a disabled switch never hides it
  (`SwitchRow.controlHot` gates on `sw.enabled`).
- `NativeStickerAdminDialog.qml` import-result rows (reference
  `manage-stickers/sticker-import.ui.tsx` `PanelMenuList inset="none"`):
  `stickerAdminRowDivider-<i>` sits above every item but the first with inset
  `none` (full row width, zero layout height as a child of the row box),
  1 px `border-subtle`. The reference suppression selectors are scoped to a
  button that is a direct child of the row trigger (`> button`,
  `> .panel-menu-list-trigger > button`, `> div > button`), and the
  import item's Edit link is nested one level deeper, so it suppresses
  nothing in the reference and the native row adds no suppression either.

## Witnesses (added in #1448)

- `channelTopicSummaryDialogTabsLoadGatesAndEndpoints` (native-native-window)
  extended: gates-tab divider presence, 1 px, `border-subtle` token
  (light + dark), 16 px inset from the card edge, hidden while either gate
  row's switch is hovered.
- `stickerAdminImportShowsResultRows` extended: first item row has no
  divider, later rows carry a full-width 1 px `border-subtle` line pinned to
  the row's top edge.
