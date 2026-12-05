# Mail compose insert toolbar (issue #1326)

Part of the #1254 mail-compose decomposition, build order 2. Stacked on the
rich editor core (#1325): the emoji and mention menus insert at the editor
caret, so they land on top of the `NativeComposeEditor` seam.

## Reference oracle

`workspace_ui ad280b0294f45616babb7bfd1e32a0fc144e1179`:

- `packages/web/src/applications/mail/features/compose/mail-compose-toolbar.ui.tsx:104-183`
  (`MailInsertToolbar`): one `role=group` row with
  `aria-label = t("mail.compose.insertTools")` and the child order
  1. attach files (`Icon attach` size 23)
  2. insert link (`composer-add-link.svg`, 18x12)
  3. Drive - disabled (`composer-add-to-drive.svg`)
  4. calendar event - disabled (`composer-calendar-add.svg`)
  5. emoji menu over the fixed `EMOJI` set `["😊","👍","❤️","🎉","👋","✅"]`
     (`sentiment_satisfied` 18), item `onSelect` calls `enterText(emoji)`
  6. mention menu over the contacts list (`at` 24), item inserts
     `@<email> ` via `enterText`
  7. attach images (`images` 17)
  8. signature - disabled (`pen` 18)
  9. schedule (`schedule` 21) - "disabled without handler" (`disabled={!openSchedule}`)
- `mail-compose.css:79-94,135-145`: buttons are 24 px slots (`size-6`) with
  radius 4 and hover `card-bg-active` / text-primary, disabled opacity .72;
  the row is `display:flex; flex-wrap:wrap; align-items:center; gap:8px 12px`;
  menu triggers are 24 px wide.
- Strings (en | ru, both locales): insertTools "Attachments and insert options" |
  "Вложения и вставка"; attachFile "Attach files" | "Прикрепить файлы";
  insertLink "Insert link" | "Вставить ссылку"; driveUnavailable "Drive
  attachments unavailable" | "Вложения с диска недоступны"; eventUnavailable
  "Calendar event unavailable" | "Событие календаря недоступно"; insertEmoji
  "Insert emoji" | "Вставить эмодзи"; mention "Mention a contact" |
  "Упомянуть контакт"; attachImage "Attach images" | "Прикрепить изображения";
  signatureUnavailable "Signatures unavailable" | "Подписи недоступны";
  schedule "Schedule send" | "Запланировать отправку".

## Native shape

- New `Flow` (wraps like the reference flex row) `mailComposeInsertTools`
  between the subject row and the attachment flow, replacing the single
  `mailComposeAttach` button that #1047 shipped there. Qt 6.10 `Flow` carries
  only a uniform `spacing` (no row/column split like the reference
  `gap: 8px 12px`), so `spacing: 12` is used on both axes; the axes differ
  only once the row wraps (dialog widths below ~380 px). Children are 24x24
  `NativeIconButton`s with `cornerRadius: 4` (hover `card-bg-active` is
  NativeIconButton's own selected/hover chrome token).
- Emoji and mention menus are `Menu`s opened with the #1248 no-parent-binding
  recipe (`openFromTrigger(trigger)` resolves `Overlay.overlay` at open
  time; a bound parent trips the Binding-loop warning-as-error).
- `enterText(text)` inserts at the caret (`body.insert(body.cursorPosition,
  text)`) and returns focus to the editor, mirroring the reference `enterText`.
  Format inheritance at the caret is already the editor core's behavior.
- Mention contacts: the reference passes `recipientSuggestions`
  (`mail-compose.ui.tsx:319`) - the workspace contact directory. Native has
  no contact ledger yet, so the dialog exposes
  `property var mentionContacts: []` (elements `{name,email}`) and the menu
  trigger is disabled while the ledger is empty, exactly like the reference
  `disabled={!items.length}`. The integration round of #1254 wires this to
  the `recipientDirectory()` seam added by #1253; until then no production
  caller populates it.
- Disabled set in this slice: Drive, calendar event, signature (always
  unavailable) plus schedule (no handler) plus **insert link** - the link
  editor itself is issue #1328 scope, and the toolbar's own
  "disabled-without-handler" pattern (reference schedule) is the sanctioned
  shape for a not-yet-wired action; the button keeps the reference accessible
  name "Insert link" and flips enabled in #1328. The window case pins the
  disabled set with these names and documents the link deferral.
- attach images opens the same `FileDialog` with image `nameFilters`
  (reference `attachImages` opens the image picker); the description/sizing
  flow it feeds is #1255 scope.

## States

Light + dark through the shared `colors` map (icon tint via
`icon-base`/`icon-disable`, exactly the reference opacity story); en + ru via
`NativeMailComposeDialog` catalog entries (see `packages/native/translations/
workspace_ru.ts`).

## Acceptance (native-mail window cases)

`packages/native/tests/native-mail-test.cpp`:

- `composeInsertToolbarOrderAndDisabledSet` - child order equals the
  reference list; enabled flags {attach: on, link: off, drive: off,
  event: off, emoji: on, mention: off while the ledger is empty, images: on,
  signature: off, schedule: off}; group `Accessible.name` =
  "Attachments and insert options"; each accessible name matches the table.
- `composeInsertEmojiMenuInsertsAtCaret` - menu opens over the trigger,
  picking item 0 inserts "😊" at the caret and closes the menu.
- `composeInsertMentionMenuInsertsEmail` - with `mentionContacts` seeded the
  trigger enables, the row label shows the name, picking inserts
  `@<email> `.

CTest group: `native-mail-test` (window layer).
