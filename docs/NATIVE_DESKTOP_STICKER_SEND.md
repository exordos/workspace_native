# Sending sticker messages (issue #1117)

## Purpose

A sticker pick sends a standalone message whose whole content is
`![sticker](urn:sticker:<uuid>)`. The composer draft the user was typing is
preserved untouched; the sticker is never appended to the draft. A draft that
contains sticker markdown cannot be sent as text: the Send button is
disabled and the composer shows the "send stickers separately" alert until
the markdown is removed. This replaces the legacy native behaviour of
inserting `[sticker:packId:stickerId](url)` into the draft and sending it as
normal text (see the `composerSticker*` window case in
`tests/native-window-test.cpp`). Companion slices: #1118 renders sticker
messages in history; #1116 rebuilds the picker on the Workspace catalog.
This issue owns the send protocol and the draft guard.

## Reference oracle

Reference checkout `workspace_ui` at
`593a1206e5ee4dd31dbf5648b7ea7761a7c60e66` (cited `file:line` against that sha):

- Grammar builders: `packages/web/src/applications/messenger/model/stickers/sticker.api.ts` -
  `buildStickerMarkdown` (line 34) emits `![sticker](urn:sticker:<lowercase
  uuid>)`; `buildStickerUrn` (lines 7-13) trims, requires `isWorkspaceUuid`
  and lowercases.
- Draft guard: same file, `containsStickerMarkdown` (lines 45-47) matches
  `/!\[[^\]]*\]\(\s*urn:sticker:[^)]+\)/i` ANYWHERE in the content (any
  link label, optional whitespace after the opening parenthesis,
  case-insensitive). In `features/composer/message-composer.ui.tsx`:
  `containsDraftSticker` on the outgoing body (line 1139); `handleSend`
  returns early while it is true (line 1221); the scheduled send refuses
  (line 1147); the Send button is disabled (line 2296); a `role="alert"`
  line renders `sticker.sendSeparately` (line 2308) - en "Send stickers by
  selecting them in the sticker picker. Remove sticker Markdown from this
  draft to send text or attachments." / ru "Отправляйте стикеры выбором в
  панели стикеров. Чтобы отправить текст или вложения, удалите Markdown
  стикера из черновика."
- Immediate send on pick: same file, `onStickerSelect` (lines 2213-2220):
  close the picker first; skip entirely when `disabled || sendDisabled ||
  sendInFlight || isEditing`; otherwise fire `onSendSticker(markdown)` and
  swallow synchronous throws - the send flow reports errors while retaining
  the draft.
- Send path: `pages/messenger/chat-page-workspace.ui.tsx` `handleSendSticker`
  (lines 1910-1946): clears the previous send error; captures the
  conversation-intent fence; runtime missing -> `workspaceMessenger.runtimeUnavailable`;
  blocked send target -> its error; then `messages.sendDraft` with
  `markdown: content` and forwarded crypto flags (`encrypted:
  stream.encryption`, `keyUuid`, `session`) so encrypted chats use the
  current session key; on acceptance takes scroll-to-bottom control; a
  non-delivered send or a throw sets `message.sendFailed` (en "Failed to
  send message" / ru "Не удалось отправить сообщение"). The composer draft
  is never read or cleared by this path.
- Behaviour tests from the same commit:
  `features/composer/message-composer.test.tsx` (draft preserved, guard
  blocks text send, alert visibility).

## Native design

- Grammar builders (reuse #1118): `NativeMarkdown::stickerReference(content)`
  already recognises the whole-content grammar and lowercases the id. Add
  `static QString NativeMarkdown::buildStickerMarkdown(const QString
  &stickerUuid)`: trims, requires the canonical-UUID id shape (same pattern as
  `stickerReference`), returns `![sticker](urn:sticker:<lowercased uuid>)` or
  an empty string for a bad id.
- Draft guard (new seam, same file): `static bool
  NativeMarkdown::containsStickerReference(const QString &content)` mirroring
  `containsStickerMarkdown` exactly (any label, `\s*` after `(`,
  case-insensitive, anywhere match). This is deliberately looser than
  `stickerReference`: even a malformed sticker token blocks the text send, so
  the guard regex must not validate the uuid.
- Controller send API (`native-controller.{h,cpp}`): new
  `Q_INVOKABLE void sendSticker(const QString &stickerUuid)`.
  Guards, in order: editing session open -> no-op (reference `isEditing`);
  `m_sending` -> no-op (reference `sendInFlight`); open a reply or forward
  flow -> no-op is NOT part of the reference guard set, keep those allowed.
  Build the body via `buildStickerMarkdown`; empty result -> no-op. The send
  reuses the ordinary send pipeline with a fixed wire (same intent/
  `admitOutgoing`/durable-outbox plumbing as `send()`) but: it never reads or
  clears `m_draft*` state (no draft capture token, draft revision untouched),
  attaches no reply tabs and no upload entries, and routes encrypted chats
  through the same crypto path `sendEncryptedText()` uses (current session
  key forwarded). Acceptance scrolls the timeline to bottom like a normal
  send; a definite delivery failure surfaces through the ordinary-send
  failure report (`tr("Sending was not confirmed. Your text is preserved.")`
  from the shared pipeline - the native client's established failure copy for
  a non-confirmed send; the reference `message.sendFailed` string is not
  introduced because native already has one send-failure contract) and the
  draft stays untouched.
- Composer wiring (`qml/Main.qml`): the sticker panel `picked` handler calls
  `controller.sendSticker(uuid)` and closes the panel; it must not touch the
  draft model any more. Send-button gating: `canSend()` stays as-is for the
  draft; the sticker guard is layered in QML where the button is declared:
  `enabled: <existing> && !stickerDraftGuard` with
  `stickerDraftGuard` a binding on `controller.draft` through the
  `containsStickerReference` seam (exposed as a `Q_INVOKABLE bool
  NativeController::draftContainsSticker()` reading `draft()` so the binding
  re-evaluates on `draftChanged`). The alert `Text` (objectName
  `composerStickerSendSeparately`, `Accessible.role` status/alert) renders
  `tr("Send stickers by selecting them in the sticker picker. Remove sticker
  Markdown from this draft to send text or attachments.")` under the same
  condition.
- i18n: the two new user-visible strings (alert text; "Failed to send
  message" if not already in the catalog) get ru translations in
  `packages/native/translations/workspace_ru.ts` exactly as cited above
  (catalog guard `native-native-locale`).

## Acceptance map

Controller layer (`native-controller-test`, mock server):

1. `sendSticker` posts a message whose `payload.content` equals exactly
   `![sticker](urn:sticker:<uuid>)` (lowercased uuid; uppercase input
   lowercased) and leaves `controller.draft()` byte-identical.
2. Bad id (not a canonical UUID, empty) -> no request at all, draft intact.
3. Guard rows: during an edit session and while `m_sending` -> no request.
4. Encrypted chat: the sticker POST carries the encrypted flag/session key
   witness (same crypto witness shape as the encrypted ordinary-send case).
5. Definite delivery failure surfaces the ordinary-send failure report and
   keeps the draft.

Window layer (`native-window-test`, new cases registered via the bucket
generator):

6. Paste a `![sticker](urn:sticker:<uuid>)` token into the draft -> Send
   button disabled + `composerStickerSendSeparately` visible; delete the
   token -> Send re-enabled and the alert gone.
7. Picking a sticker from the composer sticker panel sends the urn message
   (traffic pin) while the previously typed draft text survives in the
   composer.

Perf: no new sweeps; this path only adds a per-token linear regex over the
draft, no timers.
