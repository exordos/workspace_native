# Sticker catalog admin: metadata editor (#1182)

Part of #1120 (sticker catalog management). The dialog shell, task switch and
shared discard-confirm footer ship from #1180/#1181
(`docs/NATIVE_DESKTOP_STICKER_ADMIN_HOST.md`,
`docs/NATIVE_DESKTOP_STICKER_IMPORT.md`); this slice fills the `edit` task body
(`stickerAdminEditBody`) with the reference metadata editor.

Reference oracle: `workspace_ui` at
`593a1206e5ee4dd31dbf5648b7ea7761a7c60e66`:
- `packages/web/src/applications/messenger/features/manage-stickers/sticker-editor.ui.tsx`
  (`StickerEditor` find-by-UUID entry, `StickerEditForm`).
- `packages/web/src/shared/api/messenger-stickers.api.ts`
  (`getSticker`, `updateSticker`, `isValidStickerUpdate`, `stickerPath`).
- i18n keys `sticker.*` in `en.json` + `ru.json` (text cited below).

Figma token unavailable on the build host (API 403) - mockups not consulted;
the reference code contract above is the design oracle for this slice.

## Reference behaviour (measured at the sha)

1. Entry: the edit tab shows a find-by-UUID box (`sticker.findById`,
   `sticker.uuid`, `sticker.loadCard`, help `sticker.uuidHelp`). Load is
   disabled until the input is a valid workspace UUID (checked on the trimmed
   value). The import panel's per-row Edit affordance (from #1181) opens the
   same editor directly with the row's `sticker_uuid` (reference `onEdit`
   -> host `requestEdit(id)`).
2. Load performs GET `/stickers/{uuid}` (`stickerPath` lowercases the id).
   While the request stands the shell is busy (close is ignored, inputs
   disabled). A failure surfaces the admin error text (`sticker.forbidden`
   for 401/403, `sticker.operationError` otherwise - the same mapping the
   import panel uses).
3. The editor form shows a 96x96 preview card on the card surface with the
   (possibly edited) title and the UUID, then the fields:
   - Title (required, <= 200 code points), input.
   - Accessible description (`sticker.alt`, help `sticker.altHelp`,
     <= 500 code points), input.
   - Category: `GIF` / sticker (`sticker.category`), select.
   - Tags and emoji in a collapsible search-metadata section
     (`sticker.searchMetadata`, help `sticker.metadataHelp`), one value per
     line, textareas.
4. Dirty = at least one field touched. The pending patch carries only the
   touched keys; tags/emoji lists are trimmed line-wise and empty lines are
   dropped before validation and before the PUT.
5. Validation mirrors `isValidStickerUpdate`: title non-blank and <= 200 code
   points; alt <= 500 code points; tags <= 64 entries of <= 64 code points,
   <= 4096 UTF-8 bytes total; emoji <= 5 non-empty entries of <= 128 code
   points; category in {sticker, gif}. Save is
   `disabled={!isValidStickerUpdate(patch)}` and an empty body is invalid,
   so Save stays disabled until at least one field is touched and every
   touched field is valid. The `sticker.invalidMetadata` alert renders only
   while the patch is non-empty and invalid (`dirty && !valid` in the
   reference). Native matches both gates exactly.
6. Save performs PUT `/stickers/{uuid}` with the trimmed patch, on success
   the response DTO replaces the loaded card (the header title follows the
   un-saved edit value chain `body.title ?? current.title` collapses to the
   saved value), the confirmation `sticker.saved` renders, the catalog cache
   is refreshed (reference `useStickerStore.refresh()`), and dirty clears.
7. Closing or switching tasks while dirty routes through the shared discard
   footer already shipped in the host ("Keep editing" keeps the dialog and
   every edited value intact; Discard reloads the target card or closes).

## Deviations (recorded per the design rules)

- The reference edit tab also offers a catalog browse grid
  (`StickerAdminCatalog` with debounced search and paging). The native edit
  task is entered by UUID input or the import-row Edit affordance; the browse
  grid is deferred (tracked under #1120's remaining scope) because it is an
  independent picker surface with its own pagination contract and would push
  this lane past the one-surface size limit.
- Preview thumbnail: the 96x96 header box renders the reference placeholder
  glyph (rounded card surface, centered sticker glyph). The reference
  `StickerMedia` hits `/stickers/{id}/actions/download` directly - the native
  catalog media store owns that download exclusively (see
  `docs/NATIVE_DESKTOP_STICKER_CATALOG_PICKER.md`), so the editor deliberately
  does not open a second, unmanaged download path; wiring the box to the
  catalog store is left as a follow-up slice under #1120.
- `sticker.editHint` renders as the editor help line while no card is loaded
  (reference shows it as the tab intro text).

## Native surface

- `src/api-client.{h,cpp}`: `startStickerFetch(uuid)` (GET) and
  `startStickerUpdate(uuid, json)` (PUT) on the same messenger prefix and
  credential scoping as `startStickerImportUpload`.
- `src/native-controller.{h,cpp}`: `loadStickerCard(uuid)` and
  `saveStickerMetadata(uuid, patch)` Q_INVOKABLE seams; both re-check the
  manage permission before dispatch (reference `sticker-admin-request.hook`),
  fence replies by api generation (superseded session drops like #1181) and
  parse a strict DTO (`id`, `title`, `alt_text`, `tags[]`, `emoji[]`,
  `category` in {sticker, gif}); malformed payloads are failures, never a
  partial render. Signals: `stickerCardLoaded(QVariantMap)`,
  `stickerCardFailed(QString kind)`, `stickerUpdateFinished(QVariantMap)`,
  `stickerUpdateFailed(QString kind)` with kinds `forbidden` | `error`.
  `stickerMetadataValid(patch)` exposes the same limits the button gate uses
  (also used server-side by the API as of the reference contract).
- `qml/NativeStickerAdminDialog.qml`: `stickerAdminEditBody` replaces the
  placeholder; the host `editVersion` remount key resets + reloads the body
  on every `edit(id)`.
- i18n: every new visible string lands in `packages/native/translations/
  workspace_ru.ts` with the exact ru text from the reference locales.

## Acceptance -> tests (native-window group)

1. `stickerAdminEditorRejectsInvalidMetadata`: 65 tag lines and a blank title
   each render `sticker.invalidMetadata` and disable Save.
2. `stickerAdminEditorSavesMetadata`: a valid patch PUTs once with the trimmed
   body, the saved confirmation renders, dirty clears, a second PUT of the
   same value is not re-sent while Save is busy.
3. `stickerAdminEditorDiscardKeepsValues`: editing then closing shows the
   discard confirm; "Keep editing" keeps the dialog open with the edited
   values; Discard closes it.
