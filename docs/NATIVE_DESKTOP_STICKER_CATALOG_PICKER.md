# NATIVE_DESKTOP_STICKER_CATALOG_PICKER (#1116)

Rebuild the composer sticker picker on the authenticated Workspace sticker
catalog, replacing the static local packs from #128.

Reference oracle: `workspace_ui` sha
`593a1206e5ee4dd31dbf5648b7ea7761a7c60e66` ("Rebuild the Workspace sticker
catalog", upstream PR #440). Figma token unavailable (401) - mockups not
consulted; the reference code is the pixel oracle per the parity rule for
existing reference features.

## Reference measurements (all from the sha above)

### API surface - `packages/web/src/shared/api/messenger-stickers.api.ts`
- `GET /stickers/` query params: `q` (trimmed, absent when empty), `favorite`
  ("true"/"false" string or absent), `uuid` (batch, max 100), `category`
  (`gif|sticker`), `format` (`gif|webp|png`), `page_limit` (1..100, default 50),
  `page_marker`. Next marker read from response headers (the native `ApiClient`
  already surfaces `ApiResult::nextMarker`). No conditional requests:
  personalized pages revalidate visibility on every load.
- Client-side gate: a `q` longer than 200 code points raises and issues NO
  request (line 92: `Array.from(q.trim()).length > 200`).
- DTO (strict, every field validated): `id` UUID, `title` string, `alt_text`
  string, `emoji` string[], `tags` string[], `category` gif|sticker,
  `media { format gif|webp|png, url string, width?/height? positive ints }`,
  `is_favorite` bool. A malformed row fails the whole page parse.
- Mutations: `POST /stickers/{uuid}/actions/star|unstar/invoke` with `{}` body;
  `GET /stickers/{uuid}` single fetch.

### Panel geometry - `.../features/sticker-picker/sticker-picker.ui.tsx`
- Floating panel `h-[420px] w-[340px] rounded-xl border border-border-subtle
  shadow-lg` (embedded variant `h-[320px] w-full` - the composer uses the
  floating one).
- Header row `px-3 py-2 gap-2 border-b border-border-subtle`: SearchInput
  `flex-1` + close button `Icon name="close" size={18}` (aria-label
  common.close).
- Filter row `p-2 gap-2 text-xs`: All / Favorites aria-pressed toggle buttons +
  compact category Select `h-6! w-36! text-xs!` (All categories / GIF /
  Stickers).
- Grid `grid-cols-4 gap-1`; cell `flex h-20 w-full items-center justify-center
  rounded-lg p-1 hover:bg-card-bg-active`, aria-label = alt or title.
- Favorite badge `absolute bottom-0 right-0 rounded bg-bg-elevated px-1`,
  filled/empty star, aria-pressed=isFavorite, disabled while the favorite
  mutation is pending.
- States: loading line `role=status` (`sticker.loading`); load error
  `role=alert` (`sticker.loadError` + retry button `sticker.retryLoad` which
  re-runs loadMore when the failure came from a paged load); favorite mutation
  error `role=alert` (`sticker.favoriteError`); over-long search `role=alert`
  (`sticker.queryTooLong`); empty result `p-6 text-center text-sm
  text-text-muted` (`sticker.noSearchResults`); `Load more` `w-full p-2
  text-sm` while a next page marker exists.
- Search debounce: 250 ms with a non-empty term, 0 ms when it empties.

### Model - `.../model/stickers/sticker.model.ts` + `sticker-workspace.repository.ts`
- First-page cache keyed `${category|"all"}:${favorite}` ONLY for requests
  without a search term (firstPageKey returns null when q/uuid/format/limit
  present). Reopening the picker or switching chats renders the cached page
  immediately and refreshes in the background.
- A revision counter drops stale replies: a reply belonging to a superseded
  load never mutates state.
- `pendingFavorites` suppresses double stars (badge disabled while pending);
  a failing star reply rolls the badge back and sets `mutationError`.
- Preview memory caps: MAX_PREVIEWS = 64 cards, MAX_PREVIEW_BYTES = 32 MiB.
  Media URLs are authenticated; every request is scoped to the active
  Workspace runtime (owner key) and cancelled on switch so a reply from
  another account/project can never update the current view.

## Native design

### New module `packages/native/src/sticker-picker-catalog.{h,cpp}` (`workspace::StickerPickerCatalog`)
Wired into the controller exactly like `MailStore` (`new StickerPickerCatalog(api,
this)` in the ctor + `Q_PROPERTY(workspace::StickerPickerCatalog* stickerPickerCatalog
READ stickerPickerCatalog CONSTANT)`). Public surface mirrors the reference store:
- `Q_INVOKABLE void loadCatalog(int category, bool favorite)` (category:
  0=all, 1=gif, 2=sticker), `void search(const QString &q)`,
  `void loadMore()`, `void toggleFavorite(const QString &uuid)`,
  `void cancelLoad()`, `void reset()`.
- Properties: `rows` (QVariantList of validated sticker maps), `loading`,
  `loadingMore`, `loadError`/`loadErrorIsAppend`, `retryLoad`, `mutationError`,
  `pendingFavorites` (QStringList), `queryTooLong`, `nextMarker`, `at`,
  `revision` (int bumped in every mutation seam) + `catalogChanged`.
- Request shape: GET `/stickers/` with `q`/`favorite`/`category`/
  `page_limit=50`/`page_marker` exactly as the reference mapper. A `q` longer
  than 200 code points sets `queryTooLong` and issues no request.
- Strict DTO parse mirroring `isWorkspaceStickerDto`; a malformed row rejects
  the page and surfaces `loadError`.
- First-page cache per (category, favorite) WITHOUT a search term; `loadCatalog`
  publishes the cached page synchronously before dispatching the refresh.
- Revision counter: captured per dispatch, replies with a stale revision are
  dropped (superseded load or `reset()`).
- Star/unstar POST `.../actions/star|unstar/invoke`: optimistic flip +
  `pendingFavorites` while in flight; failure rolls back and sets
  `mutationError`.
- Owner scoping: `setOwnerKey(QString)` called from the controller session
  seams (same place `m_mail` re-scopes); owner change resets rows + cache.

### `qml/NativeComposerStickerPicker.qml` rework
Drop the static packs model; bind to `controller.stickerPickerCatalog`. Panel
rebuild per the measurements above (floating 420x340 already sized by
Main.qml: verify and keep). Test objectNames:
`composerStickerSearch`, `composerStickerAll`, `composerStickerFavorites`,
`composerStickerCategory`, `composerStickerGrid`, `composerSticker-<uuid>`
cell, `composerStickerStar-<uuid>`, `composerStickerLoading`,
`composerStickerError`, `composerStickerRetry`, `composerStickerTooLong`,
`composerStickerEmpty`, `composerStickerLoadMore`. The `picked(uuid)` signal
and the #1117 `sendSticker(uuid)` controller seam stay untouched.
Deviation: cell thumbnails show the emoji/alt glyph until the authenticated
preview downloader merged from #1118 (PR #1133) is adopted by the picker;
the reference behaves identically while a preview is not yet cached.

### i18n
Every reference key listed above gets a `tr()` string matching both locales
(`sticker.*` keys in `packages/native/translations/workspace_ru.ts`; catalog
guard `native-native-locale`).

## Tests
- `native-controller` group (`native-controller-test.cpp`): catalog client vs
  the fixture mock server - query params, q-cap (no request), category/favorite
  refetch, optimistic star + rollback on failing reply, first-page cache
  immediate publish + one background refresh, load-more marker append, stale
  revision dropped.
- `native-window` group: panel geometry (420x340, 4 columns of 80 px cells),
  typing debounces 250 ms then refetches with `q=`, queryTooLong alert shows
  and issues no request, Favorites toggle refetches `favorite=true`, star
  badge pending/disabled, empty/loading/error states visible with the mock
  scenario shapes (using `Response.defer` for in-flight states).

Acceptance items 1-6 of issue #1116 map 1:1 to the cases above; live proof:
open the picker on workspace.exordos.com, search, star one sticker, load more,
send one sticker through the #1117 path (evidence under ~/dev/qa/evidence/1116).
