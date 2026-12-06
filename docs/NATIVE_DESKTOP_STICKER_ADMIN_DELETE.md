# Sticker catalog admin: hard delete with confirmation (#1183)

Part of #1120 (sticker catalog management). The dialog shell, task switch and
shared discard-confirm footer ship from #1180/#1181
(`docs/NATIVE_DESKTOP_STICKER_ADMIN_HOST.md`,
`docs/NATIVE_DESKTOP_STICKER_IMPORT.md`); the metadata editor ships from #1182
(`docs/NATIVE_DESKTOP_STICKER_EDITOR.md`). This slice adds the hard-delete flow
to the editor's footer (`stickerAdminFooterEdit`).

Reference oracle: `workspace_ui` at
`593a1206e5ee4dd31dbf5648b7ea7761a7c60e66`:
- `packages/web/src/applications/messenger/features/manage-stickers/sticker-editor.ui.tsx`
  (`StickerEditForm`: `deleteAction` / `confirmDelete` / `remove()`, sticky footer swap).
- `packages/web/src/shared/api/messenger-stickers.api.ts` (`deleteSticker` ->
  `messengerDeleteJson(stickerPath(id))`, success is the 2xx verdict, the body
  is not parsed).
- `packages/web/src/shared/hooks/use-sticker-admin-request.hook.ts` semantics
  already mirrored by #1181/#1182 (permission re-check, 401/403 -> forbidden).
- i18n keys `sticker.deleteAction|deleteHelp|deleteConfirm|deleting`,
  `sticker.forbidden`, `sticker.operationError`, `common.cancel` in en + ru.

Figma token unavailable on the build host (API 403) - mockups not consulted;
the reference code contract above is the design oracle for this slice.

## Reference behaviour (measured at the sha)

1. The edit-form sticky footer renders `sticker.deleteAction` ("Delete
   sticker") on the row; pressing it sets `confirmDelete` (no request fires).
2. While `confirmDelete` stands: an alert line with `sticker.deleteHelp`
   (permanent removal; already-sent messages keep the reference and render
   "Sticker unavailable"; unsaved edits are lost) renders above the footer,
   and the footer swaps to [Cancel (`common.cancel`)] + [danger confirm
   button]. The confirm button label is `sticker.deleteConfirm` ("Delete
   permanently") and `sticker.deleting` ("Deleting...") while the request is
   in flight.
3. Confirm dispatches DELETE `/stickers/{uuid}` through the admin request
   hook (permission re-check, api-generation fencing). While it stands the
   whole form is busy: every input and button is disabled and the dialog
   ignores close requests (same busy-close rule as the dialog shell).
4. Success: dirty clears, the catalog store refreshes (reference
   `useStickerStore.getState().refresh()`), and the editor returns to the
   find view (`onBack()`). Sent messages that referenced the uuid now resolve
   as the confirmed miss and render the `Sticker unavailable` placeholder -
   the native placeholder already shipped with #1168
   (`NativeStickerFrame.qml`), this slice only has to make the catalog drop
   the card so the presentation re-evaluates.
5. Failure: the admin error text renders in place (`sticker.forbidden` for
   401/403, `sticker.operationError` otherwise); the editor keeps the card
   and the confirm panel so the user can retry or cancel.

## Deviations

- None user-visible. The native danger buttons keep the house Basic-style
  rendering (tinted label, not the reference danger-background pill) to stay
  consistent with the discard footer shipped in #1180; geometry follows the
  same footer row as the Save button.

## Native surface

- `src/api-client.{h,cpp}`: `startStickerDelete(uuid)` reuses
  `startStickerCardRequest` with the DELETE verb (same UUID guard, credential
  scoping and dispatch bookkeeping as GET/PUT `/stickers/{uuid}`).
- `src/native-controller.{h,cpp}`: `deleteStickerCard(uuid)` Q_INVOKABLE seam
  mirroring `saveStickerMetadata`: manage-permission re-check, UUID guard,
  api-generation fencing, kinds `forbidden` (401/403) | `error`; any 2xx
  counts as deleted (body not parsed, reference `messengerDeleteJson`). On
  success the picker catalog reloads (`m_stickers->loadCatalog(false)`), which
  bumps `stickerRevision` so message delegates re-evaluate to the placeholder.
  Signals: `stickerDeleteFinished()` / `stickerDeleteFailed(QString kind)`.
- `qml/NativeStickerAdminDialog.qml`: `editBody.confirmDelete` state; footer
  swap (`stickerAdminDeleteButton` <-> `stickerAdminDeleteCancel` +
  `stickerAdminDeleteConfirm`), help line `stickerAdminDeleteHelp`,
  `requestKind == "delete"` drives `dialog.busy` (close stays blocked),
  success routes through `showFind()` (reference `onBack`).
- i18n: every new visible string landed in
  `packages/native/translations/workspace_ru.ts` with the exact ru text from
  the reference locales.

## Acceptance -> tests (native-window group)

1. `stickerAdminDeleteConfirmFlowBlocksCloseThenReturnsToFind`: the footer
   starts with the Delete action; pressing it reveals the help line and the
   Cancel/Delete-permanently pair without firing a request; confirming sends
   exactly one DELETE `/stickers/{uuid}` (held via the mock `defer`); while
   pending the close click is ignored, the confirm button reads "Deleting...";
   after the reply the editor is back on the find view, dirty cleared, and
   the catalog list route was re-requested (store refresh).
2. `stickerAdminDeleteForbiddenKeepsEditor`: a 403 reply shows
   `sticker.forbidden` text in the editor error line, the loaded card and the
   confirm panel survive (retry stays possible), busy clears.
3. `stickerDeleteClearsHistoryReference`: a message referencing a catalog
   sticker renders the card; after `deleteStickerCard` succeeds and the
   catalog reloads without the uuid, the same reference renders the
   `Sticker unavailable` placeholder (#1168 seam reused end-to-end).
