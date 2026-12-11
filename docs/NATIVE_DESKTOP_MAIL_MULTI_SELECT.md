# Mail list multi-selection parity (#1247)

> #1473 amended parts of this contract: the Select/Done toolbar toggle
> (`mailSelectButton`) is deleted, selection is derived from the selection
> set (the first row checkbox starts it), and Escape now refocuses the
> search input instead of the Select button. See
> `docs/NATIVE_DESKTOP_MAIL_ROW_CONTROLS.md`; where this document names
> the Select button, read the #1473 contract.

Reference contract: workspace_ui `ad280b0294f45616babb7bfd1e32a0fc144e1179`.

Source files measured:
- `packages/web/src/applications/mail/features/mailbox/mail-list.ui.tsx:160-229`
  (`useMailListSelection`): selection is a `Set` of ids kept independent from
  local filters so hidden rows remain explicitly selected. Derived state:
  `visibleSelectionCount`, `allVisibleSelected`, `someVisibleSelected`
  (indeterminate), `hiddenSelectedCount = size - visibleSelectionCount`.
  `disabledBulkActions`: hidden>0 disables
  `{reply, forward, archive, reportSpam, delete, restore, deleteForever}`
  (`allTargetsVisibleActions`, :66-74); size>1 disables `{reply, forward}`.
  Escape (not default-prevented, while selecting) clears the selection, exits
  select mode and refocuses the Select button (:215-221, rAF focus).
- header count (:442-444): `mail.list.selectedCount` span, `font-semibold
  text-accent`, `role=status`. RU copy: `Выбрано писем: {{count}}`.
- hidden notice (:467-471): `mail.list.hiddenSelection`, text-sm
  text-text-primary, role=status. RU: `Выбранных писем вне списка: {{count}}.
  Измените фильтры или снимите выделение, чтобы перемещать и удалять письма.`
  EN: `Selected messages outside the visible list: {{count}}. Change the
  filters or clear the selection to move or delete messages.`
- toolbar (`mail-list-toolbar.ui.tsx:78-105`): outline lg Select button with
  leading icon `list_checks` 28 px, label `Select`/`Done`; while selecting a
  square Checkbox: checked=allVisibleSelected, indeterminate=someVisibleSelected,
  disabled when the visible list is empty, sr-only label `Select all visible
  messages` + visible label `All`.
- square checkbox visuals (`mail-list.css:52-62`,
  `shared/ui/checkbox/checkbox.css:25-30`, default size 16 px): indeterminate
  indicator border+background accent with an on-accent dash 0.5rem x 0.125rem
  (8 x 2 px), border-radius 1 px.

## Native delta (what the tip still misses)

Native already ships `NativeMailSelection.qml` (id set, toggle, selectAll with
the 50-row page cap), the Select toolbar button (`mailSelectButton`), the
accent header count and the batch action row. The contract gaps:

1. Selection does NOT survive local filters: `onVisibleRowsChanged: retain(ids)`
   drops ids hidden by the unread/starred/attachments/search filters, and the
   filter controls call `resetSelection()`. The reference keeps them and counts
   them as `hiddenSelectedCount`.
2. No hidden-selection notice and no visibility gating of the move/delete group.
3. No square select-all checkbox with the indeterminate state in the toolbar
   (native approximates it with the `mailSelectVisible` icon button inside the
   batch row).
4. Escape clears the selection but does not return focus to the Select button.
5. The Select button label while selecting is `Cancel`; the reference says `Done`.

## Design

- `NativeMailSelection.qml` grows `loadedRows` (the folder's loaded unfiltered
  rows) next to `visibleRows`. Ids are dropped only when their row leaves the
  loaded set (server-side move/delete) or the scope (folder/page) changes -
  never because a local filter hides it. Derived `visibleCount`,
  `visibleSelectionCount`, `allVisibleSelected`, `someVisibleSelected`,
  `hiddenSelectedCount` are QML-visible readonly properties.
  `toggleVisibleSelection()` mirrors the reference select-all checkbox
  (adds all visible or removes all visible).
- `NativeMailPage.qml`: the unread/All filter buttons, the filter menu toggles
  and the search field stop clearing the selection; the toolbar gains the
  square select-all checkbox (`mailSelectAllCheckbox`, 16 px indicator, accent
  fill with an 8x2 on-accent dash when indeterminate, disabled when no visible
  selectable rows) and the Select button reads `Done` while selecting;
  `mailSelectVisible` leaves the batch row (the toolbar checkbox is its
  reference-correct replacement); Escape while selecting refocuses the Select
  button; the hidden notice (`mailHiddenSelectionNotice`) renders below the
  toolbar exactly when `hiddenSelectedCount > 0`.
- `NativeMailBatchActions.qml`: while `hiddenSelected` is set, the
  trash/restore action and the move-folder select are disabled (the reference
  `allTargetsVisibleActions` rule); read/unread/star/unstar stay operable on the
  visible part, as in the reference.

## Deviations

- reply/forward are not native batch actions (the native batch row offers
  read/unread/star/trash/restore/move only), so the reference rule
  `selectedIds.size > 1 disables {reply, forward}` has no native surface;
  single-message reply/forward live in the reader and never see the selection.
  The acceptance item is satisfied vacuously and recorded here.
- The Select button keeps the native `FilterButton` chrome; the reference
  leading `list_checks` 28 px glyph is not reproduced because native toolbar
  buttons carry no icon slot (standard-component reuse over a one-off button).
- `selectAll` keeps the native 50-row page cap (`limit`), the existing
  `mailSelectionLimitsSelectAllToCurrentVisiblePage` contract.

## Tests

`native-mail` group, `tests/native-mail-test.cpp`:
`mailSelectionSurvivesFiltersAndReportsHiddenCount` (filters no longer clear;
hidden notice appears; move/delete group disabled then re-enabled),
`mailSelectAllCheckboxTriStateAndEscapeFocus` (indeterminate between, click
checks/unchecks all visible, Escape clears and refocuses `mailSelectButton`).
