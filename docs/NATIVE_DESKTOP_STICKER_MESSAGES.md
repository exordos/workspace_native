# Sticker messages in chat history (issue #1118)

## Purpose

A message whose whole content is `![sticker](urn:sticker:<uuid>)` renders as a
bare media frame sized from catalog metadata - no markdown text bubble, no
bubble background or padding - with a loading placeholder, an "unavailable"
fallback for confirmed catalog misses, an authenticated media download with a
bounded runtime cache, and the timestamp/delivery meta overlaid on the image.
Today the native client degrades this content to a generic markdown link via
`native-markdown.cpp`. This is a parity-preserving port of the reference
behavior shipped in reference PR #440; no existing feature is restyled.
Companion slices: #1116 (catalog picker) and #1117 (send path) land the
producing side; this issue owns the consuming side and works against any
sticker message already on the server.

## Reference oracle

Reference checkout `workspace_ui` at
`593a1206e5ee4dd31dbf5648b7ea7761a7c60e66` (cited `file:line` against that sha):

- Grammar: `packages/web/src/applications/messenger/model/stickers/sticker.api.ts:4-5`
  `STICKER_MARKDOWN_PATTERN = /^!\[sticker\]\((urn:sticker:[^)]+)\)$/i` (whole
  content match, case-insensitive) and
  `WORKSPACE_STICKER_URN_PATTERN = /^urn:sticker:([^:]+)$/i`; sticker ids are
  normalized to lowercase (line 12).
- Frame sizes: `packages/web/src/applications/messenger/features/sticker-message/sticker-message.ui.tsx:21-46`
  `DEFAULT_FRAME_SIZE = 160`, `MIN_FRAME_SIZE = 112`, `MAX_FRAME_SIZE = 240`;
  `scale = min(1, 240 / max(width, height))`, each side
  `max(112, round(side * scale))`; unknown/non-finite/non-positive dims =>
  160x160. The frame is pinned from the first cached entry so late catalog
  metadata cannot reflow the timeline.
- Placeholder: same file, `StickerPlaceholder`: vertical column centered in the
  frame, 36 px palette glyph and a 12 px label
  `sticker.loading` (en "Loading stickers...", ru "Загрузка стикеров...") or
  `sticker.unavailable` (en "Sticker unavailable", ru "Стикер недоступен");
  `role=status` while loading, `role=img` when unavailable.
- Resolve flow: same file, lines 66+: cached card paints immediately while the
  catalog re-checks in the background; a confirmed miss
  (`isStickerUnavailableError`) marks the sticker unavailable; a transient
  error keeps the cached image; replies from a stale runtime/revision are
  dropped.
- Bubble presentation: `packages/web/src/applications/messenger/features/timeline/workspace-message-bubble-presentation.ui.tsx:542-986`
  sticker-only bubbles use `max-w-[88%] text-sm` with NO bubble background or
  padding; failed outgoing `rounded-xl ring-2 ring-danger/80`; selected
  `rounded-xl ring-2 ring-accent/70`; timestamp/delivery meta renders in an
  overlay at `bottom: 6px; right: 6px` (z above the image), meta placement is
  forced out of the inline flow for sticker bubbles.
- Media download: `packages/web/src/applications/messenger/features/sticker-media/sticker-media.ui.tsx`
  + `packages/web/src/shared/api/messenger-stickers.api.ts` (`downloadSticker`)
  media goes ONLY through `GET /stickers/{uuid}/actions/download` over the
  authenticated transport; a `media.url` that differs from
  `/api/workspace/v1/messenger/stickers/{uuid}/actions/download` throws
  ("Only the contracted backend route can receive the bearer token"). Lazy
  start on visibility (`IntersectionObserver`), failed downloads show retry
  when retry is enabled; preview cache keyed by sticker uuid capped at
  64 previews / 32 MiB (`sticker.model.ts`).
- Batch catalog resolution: `sticker-catalog.api.ts` +
  `messenger-stickers.api.ts:96-107` - history resolves unknown uuid
  references with `GET /stickers/?uuid=<id>&uuid=...&page_limit=100`, max 100
  uuids per request; DTO `media` carries `format`/`url`/`width?`/`height?`.

## Native design

- Recognition (new seam, `native-markdown.{h,cpp}`): static
  `NativeMarkdown::stickerReference(const QString &content)` returning the
  lowercased uuid (empty when the content does not match the grammar exactly,
  after trimming). All bubble-body render paths call it BEFORE the markdown
  render so sticker content never reaches the generic markdown pipeline.
- Catalog resolution (controller): the controller batches unresolved uuids
  from visible sticker messages into `GET /stickers/` requests with repeated
  `uuid=` parameters, `page_limit=100`, chunked at 100 ids. Per-uuid state:
  `pending | ready(dto) | unavailable(confirmed miss)`. A confirmed miss is
  only a well-formed catalog reply that omits the uuid (or 404 for a direct
  lookup); transport errors keep the last known state (transient errors keep
  cached media). Replies from a superseded session are dropped (session
  fence, same shape as other fenced controller fetches).
- Media fetch: authenticated `GET /stickers/{uuid}/actions/download` only;
  the DTO `media.url` is validated against that path and foreign URLs are
  rejected without issuing a request. Downloads go through the existing
  authenticated ApiClient binary path and a runtime preview cache bounded at
  64 entries / 32 MiB keyed by uuid (reference caps). The picker shares this
  cache for the exact download endpoint on the current Workspace origin. Its
  legacy HTTP(S) preview fallback never receives Workspace credentials. A
  change of authenticated session removes the cached previews.
- Playback: chat and picker use Qt Quick AnimatedImage for GIF/WebP and still
  show single-frame PNG. Local previews use file URLs constructed by Qt;
  animation does not retain a decoded cache of all frames. Linux deploys
  the GIF and WebP plugins, and the macOS package verifies both plugin files
  before archiving.
- QML (Main.qml bubble): when the row is sticker-only, the delegate renders a
  `stickerFrame` item sized by the frame formula above instead of the
  markdown bubble: default 160x160 while dims are unknown, clamped
  `max(112, round(side * min(1, 240/max(w,h))))` once dims resolve (frame
  pinned at first resolution for the row lifetime). Placeholder column:
  36 px glyph + 12 px `tr()` label, muted text on the card surface. Failed
  outgoing and selected states use the 2 px danger/accent rings. The meta
  overlay is anchored bottom-right of the frame and never changes frame size.
  Lazy start: the download begins when the delegate becomes visible
  (Qt Quick incubation gives this for free; no IntersectionObserver port
  needed).
- i18n: new user-visible strings `Loading stickers...` and
  `Sticker unavailable` get ru entries in
  `packages/native/translations/workspace_ru.ts` (catalog guard) matching the
  reference ru.json values.

## Acceptance map (issue #1118)

1. Mock history row + batch reply -> bare bubble, frame sizes 64x64 ->
   112x112, 512x1024 -> 120x240, missing dims -> 160x160
   (`native-window` geometry witnesses).
2. Confirmed miss -> `Sticker unavailable` placeholder in the active locale
   (`native-window`, en + ru).
3. Download failure -> retry control; second attempt paints
   (`native-window`).
4. Meta overlay does not shift the frame (`native-window` geometry).
5. Media request pinned to the contracted download path only (traffic pin,
   `native-window` request recorder).

## Sidebar preview label (issue #1119)

- Reference contract (workspace_ui 593a1206): `messenger-topic-list.lib.ts`
  `messagePreviewText` labels the row with `sticker.previewLabel`
  (en "Sticker", ru "Стикер") when the last message is a canonical sticker
  message - the whole content matches `![sticker](urn:sticker:<uuid>)`
  case-insensitively after trimming and the urn id is a canonical Workspace
  UUID (parseStickerFromContent chain in sticker.api.ts); any other content
  keeps the ordinary summarization. `sidebar-workspace-message-preview.ui.tsx`
  applies the same branch to decrypted e2ee previews; a locked row still shows
  the locked title branch first.
- Native: `NativeController::rowPreviewOf` raises `RowPreview::stickerLabel`
  when `NativeMarkdown::stickerReference(body)` resolves; the markdown body and
  the decrypted e2ee ready body flow through this one seam. The projection
  (`rowPreviewFields`) renders `tr("Sticker")`, so a language change re-projects
  the label (the identity-vs-text rule already used for `previewSender`).
- i18n: the new string `Sticker` gets the ru entry `Стикер` in
  `packages/native/translations/workspace_ru.ts` (catalog guard), matching the
  reference ru.json `sticker.previewLabel`.
- Acceptance (issue #1119): canonical, whitespace-wrapped and case-insensitive
  sticker rows preview `Sticker` (`sidebarRowsLabelStickerPreviews`,
  `native-controller-sidebar-test`); a sticker-shaped token with a non-UUID id
  keeps the summary path (same case, non-labelled row); the locked encrypted row
  keeps its branch (`sidebarRowsMarkUnreadableEncryptedPreview`); non-sticker
  rows are byte-unchanged (`sidebarRowsExposePreviewAndRowTime`). The decrypted
  e2ee sticker-label witness lands in `native-e2ee-read-test` (follow-up push
  on this PR).

## Sticker frame follows media proportions (issue #1168)

Reference update at workspace_ui 44e8de28 (upstream 1082953a,
`sticker-message.ui.tsx`): `stickerFrameSize` is now `scale = min(1, 240 / max(w, h))`
applied to BOTH sides with the CSS aspect ratio taken from the media itself - the
former `MIN_FRAME_SIZE` 112 square floor is deleted. `DEFAULT_FRAME_SIZE` (160x160)
remains only as the pre-decode default while neither catalog metadata nor a decoded
size is known; the unavailable placeholder keeps a minimum box of 112 px
(`min-h-28 min-w-[min(100%,7rem)]`).

- Native seam: `StickerCatalog::framedSize` drops the per-side `max(112, ...)`
  clamp and returns `(round(w*scale), round(h*scale))`; unknown dims keep 160x160.
  The controller presentation map (`frameWidth`/`frameHeight`) and
  `NativeStickerFrame.qml` need no change - they carry the size verbatim.
- Pinned expectations updated in the same change: `stickerCatalogFrameSizeMatchesReferenceFormula`
  (64x64 -> 64x64, 1000x100 -> 240x24, new 240x96 row) and the presentation pin in
  `controllerPumpsStickerHistoryRowsIntoBatchCatalog` (64x64 -> 64x64).
- Window case `stickerMessageRendersBareFrameSizedByCatalog`: the `small-square`
  row re-pins to 64x64 and a `wide-spec-pin` row (240x96 media -> 240x96 frame)
  mirrors the reference `e2e/stickers.spec.ts` numbers.
- Decoded-size fallback (slice 2): `StickerMediaStore::rememberDecodedSize` keeps
  the decoded pixel size reported by the paint path (reference `rememberPreview`
  on `sticker-media.ui.tsx` onImageLoad); `NativeStickerFrame.qml` emits
  `stickerDecoded` once the preview decodes and Main.qml forwards it to
  `NativeController::rememberStickerPreviewSize`, so the projection sizes from
  the remembered size whenever the catalog card lacks width/height. The
  unavailable placeholder keeps the >=112 px minimum box (height always >=112,
  width floor min(container,112)). Pinned by
  `controllerStickerRememberPreviewSizesFrameAfterDecode`. The record set is
  bounded like the preview cache itself: a decoded size leaves together with
  its preview entry when the LRU evicts (reference: the preview is stored
  inside `cachedStickers`, so `rememberSticker` drops both at once,
  `sticker.model.ts:139-151`) and the reports are additionally capped at
  `MaxEntries` entries, least-recently-reported first, so metadata can never
  outgrow the previews that produced it.
- Window-layer coverage (landed): `stickerFrameResizesFromDecodedPreviewWhenCardHasNoDims`
  pins the decode-then-resize flow and `stickerUnavailableFrameKeepsMinimumBox`
  pins the unavailable placeholder's minimum box, both in `native-window-test`.
