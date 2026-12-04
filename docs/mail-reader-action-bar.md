# Mail reader action bar parity (#1244)

Part of #1208; measured delta GAP-7 of docs/NATIVE_DESKTOP_MAIL_WORKSPACE.md
(#1212). Reference oracle: workspace_ui `ad280b0294f45616babb7bfd1e32a0fc144e1179`,
`packages/web/src/applications/mail/features/actions/mail-actions.ui.tsx:40-153`
plus `mail-action-props.hook.tsx:202-210` (which actions the server offers).
Figma token unavailable this pass - mockups not consulted; reference code is the
oracle (contract-first per the issue).

## Reference contract (measured)

Layout (`mail-actions.ui.tsx:106-160`):

- Root group `role=group`, accessible name `mail.actions.label`
  (en "Message actions" / ru "Действия с письмами");
  `flex items-center justify-between gap-2` -> RowLayout spacing 8, leading
  group left, trailing group right (wrap at narrow widths).
- Leading order: `archive`, `toggleRead`, `reportSpam`, then `restore` (only
  when the message is in trash), then `delete` OR `deleteForever` (whichever
  the server offers; deleteForever only in trash contexts), then the move
  dropdown when folders exist.
- Trailing order: `toggleStar`, `reply`, `react`, `forward`.
- Buttons: `size=lg variant=neutral appearance=ghost`, `px-0 size-10
  shrink-0` => 40x40 fixed; background `bg-bg-elevated`, hover
  `bg-card-bg-active`; radius/border follow the shared Button (native
  NativeButton already carries the platform shape; keep it - standard
  component rule). Destructive (`delete`, `deleteForever`) render
  `text-danger` (glyph tint), everything else `text-text-primary`.
- Glyph sizes per action (`mail-actions.ui.tsx:43-54`): archive 28,
  mail_activity 28, report 28, delete 18, repeat 22 (restore), deleteForever
  delete 18, star_outline 24, reply 22, sentiment_satisfied 21, forward 22,
  folder_open 24 (move).
- Unread dot (`:94-99`): when any target is unread, the toggleRead glyph gets
  a 8x8 (size-2) round dot at top 3 px / right 1 px, color
  `bg-sidebar-unread`.
- Move (`:131-153`): 40x40 ghost button with folder_open 24 opening a
  dropdown listing the writable folders; select dispatches the move.
  Replaces the current native NativeSelect (reference has no select).
- Delete-forever confirm (`:161-178`): AppDialog titled
  `mail.actions.deleteForever` ("Delete permanently" / "Удалить навсегда"),
  body `mail.actions.deleteConfirm` (en "This will permanently delete the
  message from Workspace." / ru "Письмо будет удалено из Workspace
  навсегда."), footer common.cancel + submit `mail.actions.deleteForever`;
  focus returns to the delete button on close. Native reuses the
  mailFolderDeleteDialog Popup pattern (NativeMailPage.qml).
- Pending line (`:155-158`): while a batch action is in flight the group shows
  `mail.actions.pending` ("Applying changes..." / "Применяем изменения..."),
  role=status, text-sm text-text-secondary, and every action is disabled.
- Tooltips: every button carries an AppTooltip (compact, centered) with the
  same label as its aria name. Native: MouseArea + tooltip popup per the
  existing NativeMail tooltip precedent (record if the reader toolbar skips
  tooltips pending a shared tooltip component).

## Server offering (`mail-action-props.hook.tsx:202-210`)

The reference enables `archive` / `reportSpam` / `restore` / `deleteForever`
from server-provided mailbox capabilities, not locally. The native store
exposes `hasTrash` today; the action set must be gated on the mailbox DTO
folders (`kind == "archive"` => archive offered, `kind == "spam"` =>
reportSpam + moveToSpam offered, `kind == "trash"` => trash/deleteForever
offered) - same derivation the sidebar already uses (#1241 folder kinds).
`react` and `reply` are present but inert placeholders in the reference reader
(no onAction wiring for react); native keeps reply wired to the #1242 footer
signal and react disabled, matching what the reference dispatches.

## Native plan

- `packages/native/qml/NativeMailActions.qml` gains a `reader: true` scene:
  the full reference set with the measured sizes/tones/orders, objectNames
  `mailAction-<key>`, `mailActionReadDot`, `mailActionMoveMenu`,
  `mailActionsPendingLine`; ActionButton grows a `danger` tint flag and a
  `glyphSize` property (current fixed 20 px glyphs become per-action).
- Move dropdown: `Menu` (Qt Quick Controls Basic) under the folder_open
  button - standard-component choice (context menu), replacing NativeSelect
  for the reader scene only (the selection toolbar keeps its select until a
  separate pass).
- DeleteForever dialog: Popup clone of mailFolderDeleteDialog with the keys
  above; only shown when deleteForever is offered (in-trash message).
- Store: expose `offersArchive` / `offersReportSpam` derived from folder
  kinds + the existing `hasTrash` on NativeMailStore (mail-store.cpp), plus
  `pending` passthrough for batch ops (already tracked by the actions model
  for the list toolbar).
- i18n: the table above goes to workspace_ru.ts in the same commit
  (mail.actions keys already partially present; catalog guard applies).

## Acceptance (native-mail CTest group)

- Reader toolbar buttons report 40x40 implicit size; glyph sourceSize per
  action equals the reference numbers above (pin via property reads on the
  delegate, as #1241 pinned the attachment card geometry).
- Archive/report-spam rows appear only for mailboxes whose folder set carries
  those kinds; hidden otherwise.
- Read-toggle carries the 8x8 unread dot for an unread message and none for a
  read one.
- Move control is the icon dropdown; opening lists writable folders and
  selecting one dispatches the move marker (mock server asserts the PUT).
- In-trash message: deleteForever offered; clicking it opens the confirm; the
  dispatch fires only on submit.
- While a batch is pending the pending line text is visible and every action
  button is disabled.

Follows the settled-layout click pattern introduced on #1242 (settled reader
geometry before any toolbar click) so the new cases do not reintroduce the
layout race.

## Implementation amendments (inc2, 2026-12-04)

- objectNames keep the settled prefix scheme of the shipped reader scene:
  `mailReaderAction-<key>`, `mailReaderActionReadDot`,
  `mailReaderActionMoveMenu` / `mailReaderActionMoveItem-<uuid>`,
  `mailReaderActionsPendingLine`, `mailReaderDeleteForeverDialog`
  (+ Title/Body/Cancel/Confirm). The earlier sketch in this doc named them
  without the `Reader` segment; the shipped names win so the existing
  mailReader* contracts stay coherent.
- Offer mapping: `archive` / `reportSpam` render when the account's folder
  set carries the kind (inc1 store seam) and dispatch as `move` to that
  folder - the reference has no dedicated verb either
  (mail-action-props.hook.tsx:126-129). `deleteForever` renders only in
  trash views (offersTrash && inTrash) and rides DELETE /mail/messages/{uuid}
  (mail-messages.api.ts:122-125); the store clears the selection on the
  confirmed DELETE so the reader closes with the row.
- Preview mode (no live mailbox): the sample folders carry no folder kinds,
  so the offer-gated rows (archive / report-spam / trash / move) stay hidden
  and the always-present rows render disabled. The live notice line now reads
  "Reply, forward and react are unavailable." (react joined the placeholder
  set in the reference reader).

## Test-seam notes (increment 2 witness round)

- The selection toolbar and the reader share NativeMailActions.qml, so every
  test handle inside it must go through `namePrefix` ("mailReader" vs
  "mailSelected"); a hardcoded objectName silently shadows the real one in the
  hidden selection instance (Qt's findChild hits the hidden clone first).
- The move dropdown and the delete-forever dialog are Popups: they live under
  the window Overlay, not the page item tree. Locate them with
  `window.findChild<QObject *>` and read `visible` via the property (the
  mailAttachmentToast precedent). Their Menu rows are Repeater delegates:
  object-name lookup through the object tree never sees them, so the test walks
  the visual `childItems()` tree instead.
- The first synthesized click on a freshly exposed reader scene must be preceded
  by a forced frame (the `frameSwapped` + `window.update()` gate the old press()
  helper used); otherwise pointer delivery hits the page, not the button.
- The pending-line witness gates on the deferred POST reaching the mock
  (`QTRY` on the captured release handle) before the UI oracles read, because
  the store dispatches the action on a queued transport turn.
