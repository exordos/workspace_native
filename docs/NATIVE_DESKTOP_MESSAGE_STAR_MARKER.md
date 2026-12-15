# Chat bubble per-message starred marker and hover toggle (issue #1482)

Status: design (initial lane `cassi/star-marker-1482`; smooth-placement
amendment in lane `cassi/star-inline-smooth-1607` per issue #1607).
Reference contract: `workspace_ui` `fa6eb9f6` for the corner marker (re-
verified 2026-12-10); `09a071d4cb32d38556d68f23ebc5e1f46874a6f5` for the
smooth inline placement (the section below supersedes the corner-only
geometry wherever they disagree). Design fidelity: parity-preserving clone.

## Reference measurements (oracle: reference source)

- Marker + toggle (`packages/web/src/applications/messenger/features/timeline/
  workspace-message-starred.ui.tsx`): container absolute `right-2 top-3`
  (8 px / 12 px), z-10. Starred message renders `selected_bookmark_icon` at
  22 px tinted `text-indicator-red` `#f04c4c` (identical in all four palettes,
  light + dark), fading to opacity 0 while the hover button is shown. The
  toggle is a 20x20 (`h-5 w-5`) rounded button `text-text-muted`, opacity 0
  until bubble hover / focus-visible, always visible on touch (`hover: none`
  media query); `aria-label` `message.addToStarred`/`message.removeFromStarred`,
  `aria-pressed` = starred, disabled + `aria-busy` while the per-message
  request is pending. Unstarred hover icon `marker_outline` at 16 px.
- Mount condition (`workspace-message-bubble-presentation.ui.tsx:550-556,
  869-878, 908-918`): shown only for server-backed, non-preview, non-sticker
  messages where `starred` is true or a star handler exists. SUPERSEDED layout
  (upstream `452ae6e4`): while the marker shows the bubble ALWAYS gets `!pr-9`
  (36 px right padding) and the inline meta row shifts to `right-9`
  (`reserveStarredSpace`); the former `min-h-14` (56 px), the in-flow 24x24
  float spacer and the poll legend / author-header `pr-6` reserves were all
  removed.
- Action flow (`messenger-message-actions.lib.ts:208-350
  setMessengerMessageStarred`): 15 s per-request timeout;
  `POST /messages/{uuid}/actions/{star|unstar}/invoke`; a 4xx except 408
  surfaces immediately, any other failure is reconciled by `GET
  /messages/{uuid}`; the echo must match uuid/project/user and (on success)
  the requested starred value; a mutation-revision race triggers one fresh
  GET before accepting; a second click while pending is skipped (pending is
  keyed per message per runtime generation).
- i18n (exact texts, `packages/web/src/i18n/locales/en.json:725-727`,
  `ru.json:727-729` at the sha):
  - `message.addToStarred`: "Add to starred messages" /
    "Добавить в избранные сообщения"
  - `message.removeFromStarred`: "Remove from starred messages" /
    "Убрать из избранных сообщений"
  - `message.starError`: "Failed to update starred message" /
    "Не удалось изменить отметку сообщения"

## Current native gap

The controller seam already ships: `NativeController::starMessage`
(`src/native-controller.cpp`, Q_INVOKABLE `starMessage` in
`src/native-controller.h:1215`) POSTs `/messages/<id>/actions/{star|unstar}/invoke`
with a selection fence + `verifyMutation(Projection::Star)`; `starred` parses
in `src/domain.cpp:662` and flows through the row revision machinery. What is
missing is the entire chat UI: no QML caller of `starMessage`, no bubble
marker, and no per-message pending state visible to QML.

## Design decisions

1. **Marker and toggle live in the chat message delegate** (`qml/Main.qml`
   bubble block) as an overlay sibling of the bubble content, `anchors`
   top/right offsets 12/8 px inside the bubble, declared after the content so
   it is a later sibling (pointer delivery order). Both states (red marker,
   hover toggle) occupy the same corner slot; the toggle owns the mouse, the
   marker is a passive `Image`.
2. **Reveal**: bubble-root hover drives toggle visibility (opacity 0/1
   transition), plus `activeFocus` within the row (keyboard parity with
   `focus-visible`). Native has no touch mode on this platform; the reference
   touch-always rule is recorded as a NOT_APPLICABLE deviation (desktop-only
   client), noted here per the deviation rule.
3. **Reserve rule**: while the marker shows, the bubble content area always
   reserves 36 px on the right and the inline meta row shifts by 36 px -
   mirror of `reserveStarredSpace`; no min-height change (superseded layout).
4. **Per-message pending**: the controller keeps a `QSet<QString>` of pending
   message ids and exposes it through one new narrow seam
   (`Q_INVOKABLE bool starPending(const QString &id)` + `starPendingChanged`
   emitted ONLY on set/clear of that id). No cached reads inside a QML-bound
   container getter (the #868 binding-kill trap); QML reads through the
   invokable + signal pair. A click while pending is ignored in QML (mirrors
   the reference `already-pending` skip); the controller also keeps its own
   guard so double dispatch cannot occur regardless of UI state.
5. **Error path**: existing `starMessage` reply handling surfaces `starError`
   text through the notification seam; flag stays unchanged on 4xx (except
   408) and is reconciled by the GET fallback exactly as the reference.
6. **i18n**: the three tr() strings above are added to
   `packages/native/translations/workspace_ru.ts` with the exact ru texts;
   after any lupdate merge strip `type="vanished"` back and verify the
   lrelease generated count (catalog guard).

## Tint pipeline constraint (live-verify finding)

Qt MultiEffect colorization multiplies into the source raster, and both glyphs
carry `currentColor` (black through Qt's SVG renderer). The star marker and
toggle glyphs therefore load their `colorizationColor` sources from the
white-mask prefix `/workspace/icons-masked` (the #1082/#1194 pipeline;
`selected_bookmark_icon` and `marker_outline` are members of
`native_tint_mask_icons`), never from raw `/workspace/icons` -- raw assets
paint black-on-dark and are invisible while `isVisible()` stays green. The
window case pins the marker Image source to the mask asset.

## Tests (acceptance)

- `native-window-test` (new cases, then bucket regen via gen-test-buckets.py):
  hover reveals the toggle; click POSTs the star action and paints the marker
  at the 8/12 corner; second click unstars; click while pending sends exactly
  one request (mock `defer` gate); mocked 4xx shows the starError text and
  leaves the flag unchanged; mapToScene geometry asserts the 36 px right
  reserve on a media message (min-height 56 px pinned via the media bubble
  geometry).
- `native-controller-history-test`: extend the star rows with the
  timeout-then-GET reconcile scenario and the pending-flag transition witness
  (value-at-notify recorder, not raw count).

## Amendment: smooth inline placement (issue #1607, reference 09a071d4)

Upstream PR #487 reworked the marker into the "smooth" layout (the shipped
default: `WorkspaceBookmarkLayoutContext = "smooth"`; the fixed/edge/overlay
modes are storybook comparison presets only). The corner-only geometry above
is superseded for text bubbles.

### Reference contract (workspace_ui 09a071d4)

- Classification (`workspace-message-bubble-presentation.ui.tsx:804-846`):
  `bookmarkPosition = author | quote | block | text` - author-header bubbles
  first, then quote-first segments (`quote`), then block content
  (poll / call / bodyOverride / attachments / media / code blocks / secrets
  -> `block`), else `text`. The inline placement hook runs ONLY for
  position `text`, inline meta active and no quote segments. In smooth mode
  `reserveStarredSpace` (bubble `pr-9` + meta `right-9`) is NOT applied -
  it survives only in the non-smooth fallbacks.
- Fit test (`workspace-message-bookmark-placement.hook.ts:10-24`): the body
  is a single line (`text.height <= lineHeight`) and
  `text.width + ceil(clock) + 24 + 8 + 28 <= min(available * 0.88,
  available - 48)`, where `clock` is the inline meta width and `available`
  the row-wrapper width. A ResizeObserver on row/wrapper/meta re-runs the
  placement on any width change.
- Inline slot (`workspace-message-bubble-meta.css:83-109`): the marker moves
  to `top: 11px; right: calc(20px + var(--clock-width))`; the meta anchor
  reserve gains a `margin-right: 28px` slot whenever the bubble is hovered,
  focus-visible or the message is starred (an unstarred inline marker is
  `opacity: 0; translateX(7px) scale(0.75)` until hover/focus). All
  transitions run 180 ms `cubic-bezier(0.2, 0.7, 0.25, 1)`; interrupted
  moves reverse from the current position (WAAPI id `bookmark-move`).
  `prefers-reduced-motion` sets the duration to 0.
- Corner variants stay absolute for non-inline bubbles: default `top 8 /
  right 6` (supersedes the `top 12 / right 8` above); `quote` `top 14 /
  right 12` plus 16 px padding-right on the quote opener; `block` gives the
  first content block `padding-right: 18px`; `text` (non-inline) floats an
  18x18 reserve before the first paragraph line so only the first line
  wraps clear of the marker. Author-header bubbles keep `padding-right:
  16px` on the header.

### Native design

1. `starSlot` gains a bindable position mode: `starInline = starSlotMounted
   && messageRow.inlineMeta && !quoteFirst && !blockContent && fitsOneLine`
   where `fitsOneLine` mirrors the budget above with `clock =
   messageRow.metaWidth` and `available = messageRow.width -
   (own ? 0 : 56)`; the body counts as one line when it is laid out at its
   current width with
   `lineCount <= 1` and non-empty text. The 88 % cap already exists in the
   bubble width expression (`Main.qml` bubble width, `* 0.88`).
2. Inline geometry: marker 20x20 at `x = bubble.width - 20 -
   (20 + metaWidth)`, `y = 11` (acceptance: right edge within +/-2 px of
   `bubble.width - 20 - metaWidth`). The reveal slot: hovering, focusing or
   starring shifts the meta anchor reserve right margin open by 28 px
   (native: the `reserveMessageMetadata` tail reserve plus a 28 px trailing
   inset on the anchor line) and an unrevealed unstarred marker keeps
   `opacity: 0` with a 7 px translate + 0.75 scale.
3. Corner geometry changes: default corner becomes `y: 8, x: bubble.width -
   6 - 20` (was 12/8) and quote-first gets `y: 14, x: bubble.width - 12 -
   20`. The old 48 px always-on bubble reserve (`starSlotMounted ? 48 : 24`
   in the width expression) is REMOVED per the smooth contract.
4. First-line clear (corner text): the reference floats 18 px on the first
   line only; QML `Text` cannot float per line. Native measures the laid-out
   first line (`TextEdit::line(0)`); when it would reach under the marker
   zone the body text width is reduced by 18 px (bounded retry). Deviation
   recorded: the 18 px reserve then applies to all wrapped lines, not only
   the first (worst case one extra wrap on long blocks); acceptance oracle
   (first-line right edge <= marker left edge) holds.
5. Move animation: `Behavior on starSlot.x/y` 180 ms. QML exposes no
   arbitrary cubic-bezier easing; `Easing.OutQuart` is the closest shipped
   curve to `cubic-bezier(.2,.7,.25,1)` (deviation recorded). Interrupted
   reversals follow the Behavior's current value (Qt carries it natively).
6. Reduced motion: Qt 6.10 exposes no reduced-motion style hint; the
   180 ms duration is kept (deviation - NOT_APPLICABLE, like the touch
   rule above).
7. States to pin: starred vs unstarred, hover vs focus vs idle, single-line
   inline vs corner single-line vs multi-line corner vs quote-first vs
   block-content; light + dark, ru + en (no new i18n keys).

### Tests (amendment acceptance)

`native-window-test` star-marker family (window buckets, then bucket regen):
(1) starred single-line text bubble inside the 88 % budget -> marker on the
meta row (right edge == bubble width - 20 - clock width within +/-2 px via
mapToScene); (2) hover opens the 28 px slot (marker shifts 28 px within
+/-1 px) and a hovered unstarred bubble reveals the outline toggle at the
same slot; (3) multi-line starred bubble keeps the corner slot and the
first text line clears the marker; (4) quote-first corner marker at top 14
/ right 12 within +/-1 px.
