# Sticker catalog administration: import-from-ZIP panel

Status: draft (subtask #1181 of #1120). Host contract lives in
`NATIVE_DESKTOP_STICKER_ADMIN_HOST.md` (#1180, merged): dialog shell, task
switch, `busy`/`dirty` guards, Escape and focus rules. This document fills the
reserved `stickerAdminImportBody` placeholder.

Reference oracle: `workspace_ui` sha `593a1206e5ee4dd31dbf5648b7ea7761a7c60e66`.

- `packages/web/src/applications/messenger/features/manage-stickers/sticker-import.ui.tsx`
- `packages/web/src/shared/api/messenger-stickers.api.ts` `importStickerArchive`
  (size guard + FormData field `archive`, POST multipart to
  `/stickers/actions/import_archive/invoke`, DTO `{created, duplicates,
  items[{client_id, file, status, sticker_uuid}]}`).
- i18n keys (en -> ru in the catalog): `sticker.importHelp`, `sticker.archive`,
  `sticker.archiveTooLarge`, `sticker.import`, `sticker.importResult`
  ("Created: {created}, duplicates: {duplicates}"), `sticker.created`,
  `sticker.duplicate`, `sticker.editAction`; `sticker.forbidden` and
  `sticker.operationError` already shipped with the host.

## Transport seam (C++)

- `ApiClient::startStickerImportUpload(const QByteArray &bytes, const QString
  &fileName)`: mirrors `startUserAvatarUpload` (credential-scoped multipart
  POST, field name `archive`, content type `application/zip`, caller owns the
  reply). Same origin/ token rules as the avatar precedent.
- `NativeController::importStickerArchive(const QUrl &localFile)` (Q_INVOKABLE):
  - Permission re-check before every mutation (reference
    `sticker-admin-request.hook.ts`): when `canManageStickerCatalog()` is
    false, no request is dispatched and `stickerImportFailed("forbidden")`
    fires synchronously.
  - Client-side size guard: if the file is larger than 40 MiB no request is
    dispatched; the QML layer shows `archiveTooLarge` (reference guards in
    the API fn AND disables the submit button). The byte check lives on the
    file size at send time (`file-client.cpp` precedent: never trust the
    size sampled at selection).
  - Success parses the DTO strictly (ints + items array of objects with
    `client_id`, `file`, `status` in {created, duplicate}, `sticker_uuid`);
    a malformed payload is an operation failure, not a partial render.
  - Signals: `stickerImportFinished(QVariantMap result)` /
    `stickerImportFailed(QString kind)` where kind is `forbidden` or
    `error`. `busy` is owned by the dialog (reference `onBusyChange`), so
    the panel sets/clears it around the call.
  - After a successful import the controller refreshes the sticker catalog
    (reference `useStickerStore.getState().refresh()`).

## Panel UI (QML, inside `stickerAdminImportBody`)

- Help paragraph `sticker.importHelp`.
- Dashed drop-zone label `sticker.archive` wrapping the chosen file row
  (`name + middle dot + X.X MiB`, one decimal, reference `toFixed(1)`); a `FileDialog`
  with `nameFilters: ["ZIP archives (*.zip)"]` (system dialog per the
  reuse-standard-components rule; the reference `accept` is
  `.zip,application/zip`). Selecting a new file clears the previous result
  (reference `setResult(null)`).
- `stickerAdminImportTooLarge` alert while the selection exceeds 40 MiB; the
  submit button is disabled while `!archive || tooLarge` and shows the
  busy indicator while `dialog.busy`.
- Submit: `stickerAdminImportButton` (`sticker.import`). Forbidden reply ->
  `stickerAdminImportError` with `sticker.forbidden`; any other failure ->
  the same node with `sticker.operationError`.
- Result block `stickerAdminImportResult`: summary `sticker.importResult`
  role=status plus one row per item (file name, `sticker.created` /
  `sticker.duplicate` muted) and a trailing `sticker.editAction` link that
  calls `dialog.requestEdit(sticker_uuid)` so the dirty guard applies
  exactly like the reference `onEdit`.
- Thumbnails: the reference row renders `StickerImportThumbnail` through the
  authenticated sticker download. Native `startStickerDownload` exists
  (#1118) but has no QML image seam yet; shipping thumbnails is deferred to
  the picker-media lane. Acceptance for #1181 pins summary + rows + status
  text, not pixels of the thumbnail, so this is a recorded, minimal
  deviation for brand-new surface code (no shipped design is restyled).
- Unmount cancellation: the reference cancels on unmount; natively the dialog
  cannot close while `busy` (host rule `requestClose` ignores busy), so the
  request always completes inside a live dialog and no extra seam is needed.

## Verification (RED first, `native-window` group)

Extend `StickerAdminWindowScene` with a mock handler for
`POST /stickers/actions/import_archive/invoke` (canned DTO / 403 / 500) and
pin:

1. `stickerAdminImportRejectsOversizedArchive`: a sparse 41 MiB file selected
   through the test seam shows the too-large alert and fires zero requests
   (traffic pin on the mock server).
2. `stickerAdminImportShowsResultRows`: success DTO renders the summary line
   `Created: 2, duplicates: 1` and three rows with correct status text; the
   edit link switches the dialog to the edit task with `editId ==
   sticker_uuid` (reuses the `stickerAdminEditId` witness).
3. `stickerAdminImportReportsFailureKinds`: 403 shows the forbidden text,
   500 shows the operation-error text; the dialog stays open and reusable
   (`busy` clears either way).
