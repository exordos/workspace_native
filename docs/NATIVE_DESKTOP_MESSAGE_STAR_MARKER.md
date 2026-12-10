# Chat bubble per-message starred marker and hover toggle (issue #1482)

Status: design (implementation in lane `cassi/star-marker-1482`).
Reference contract: `workspace_ui` `fa6eb9f6` (re-verified 2026-12-10; original
PR #470 landed at `66d8d17898165b503d1c6e947f692a56ed46ecac`).
Design fidelity: parity-preserving clone (existing reference surface).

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
