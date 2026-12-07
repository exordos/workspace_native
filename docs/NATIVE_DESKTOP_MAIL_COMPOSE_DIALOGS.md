# Mail compose dialogs: link, schedule, discard + Send split menu (issue #1328)

Part of the #1254 mail-compose decomposition, build order 3. Stacked on the
editor core (#1325/#1326, merged): the link dialog inserts on the editor's
remembered selection range, and the split menu consumes the #1256 outgoing
attempts model scope split (`docs/NATIVE_DESKTOP_MAIL_OUTBOX.md`).

Reference baseline: `workspace_ui ad280b0294f45616babb7bfd1e32a0fc144e1179`.

## Reference oracle

`packages/web/src/applications/mail/features/compose/mail-compose-dialogs.ui.tsx`
(169 lines) + `mail-compose.ui.tsx:422-511` + `mail-compose.css:257-270`:

1. **Link dialog** (`MailComposeLinkDialog`): AppDialog `max-w-md` (448 px),
   centered. Title `mail.compose.insertLink`. Field label
   `mail.compose.linkAddress`; input h-10 (40 px), rounded-lg (8 px),
   `bg-text-field-bg`, px-3 (12 px), text-sm (14 px). Validation
   (`safeLink`, dialogs.ui.tsx:12-20): parse trimmed value as URL, protocol
   must be one of `http:`, `https:`, `mailto:`, otherwise reject. Invalid:
   `text-xs` (12 px) `mt-2` (8 px) `text-danger` message
   `mail.compose.invalidLink`, `aria-invalid` set, focus returns to input;
   any keystroke clears the invalid state. Footer Cancel + Insert
   (`composer.insertTimeConfirm`), Insert disabled until the trimmed value is
   non-blank. Enter in the input submits (skips IME composition). Accepted
   URLs are inserted at the remembered selection after close
   (`mail-compose.ui.tsx:173-180` `onNestedCloseFocus` -> `insertLink`).
2. **Schedule dialog** (`MailComposeScheduleDialog`): AppDialog `max-w-sm`
   (384 px), title `mail.compose.schedule`, description
   `mail.compose.scheduleDescription`, scrollable body, DateTimePicker with
   `min = floor(now/60_000)*60_000 + 60_000` — the next whole minute
   (`mail-compose.ui.tsx:165-172`). Submit label = `mail.compose.schedule`,
   disabled until a date is selected; submit additionally requires
   `date.getTime() > Date.now()`. Confirming hands the Date to `submit`,
   which snapshots the draft and calls `onSchedule(draft, date)`.
3. **Discard dialog** (`MailComposeDiscardDialog`): AppDialog `max-w-sm`,
   title `mail.compose.discard`, description `mail.compose.discardDescription`,
   footer ghost Cancel + danger Delete (`common.delete`). Danger action runs
   `discard()` (mail-compose.ui.tsx:194-204): calls `onDiscard`, then clears
   the editor and closes the compose window; Cancel closes only.
4. **Send split menu** (`mail-compose.ui.tsx:422-475`): Send Button
   (`min-height: 40px`, `min-width: min(124px, calc(100% - 44px))`) is
   immediately followed by a chevron-down Button
   (`.mail-compose-send-menu`: `width: 44px`, `min-height: 40px`),
   `aria-label = mail.compose.sendOptions`, disabled unless
   `scheduleAllowed = !!onSchedule && !!model.readyDraft && conflict == null`.
   The menu holds one item: Schedule (icon `schedule`) which opens the
   schedule dialog. Footer right side holds the Delete (trash) button
   (`aria-label = mail.compose.discard`, label `common.delete`) that opens
   the discard confirm.
5. **Send label switch** (delegated to this lane by #1256,
   `mail-compose.ui.tsx:121-123`): label is `mail.compose.sendAll` when the
   mode is reply-all or `to.length > 1`, otherwise `mail.compose.send`.

Strings (en | ru), both locales required in `workspace_ru.ts`:
`insertLink` "Insert link | Вставить ссылку" (already shipped as the toolbar
help), `linkAddress` "Link address | Адрес ссылки", `invalidLink` "Enter a
valid web or email link. | Укажите корректную ссылку или адрес почты.",
`schedule` "Schedule send | Запланировать отправку", `scheduleDescription`
"Choose the local date and time. | Выберите дату и время в вашем часовом
поясе.", `discard` "Delete draft | Удалить черновик", `discardDescription`
"The text and attachments in this draft will be removed. | Текст и вложения
черновика будут удалены.", `sendOptions` "Send options | Параметры отправки",
`sendAll` "Send to all | Отправить всем". Cancel/Insert/Delete reuse the
existing catalog entries (`common.cancel`, `composer.insertTimeConfirm`,
`common.delete`).

## Native counterpart and wiring points

- `packages/native/qml/NativeMailComposeDialog.qml`: footer row
  `mailComposeSend` / `mailComposeSendNotice` / `mailComposeSaveDraft`
  (~:977-1008) gains the chevron segment right after Send and the discard
  button after Save draft; the split dialogs instantiate inside this dialog.
- `mailComposeInsertLink` is currently `enabled: false // link editor is
  #1328 scope` (~:744-753): this lane flips it to enabled and wires it to the
  link dialog, which inserts at the `rememberedStart/rememberedEnd` seam
  (~:957-975).
- House modal idiom: `Dialog {}` per `NativeGroupwareAccountDialog.qml`
  (overlay modal, explicit Tab trap notes, `Popup.CloseOnEscape`).
- Date-time picker is composed from existing pieces: the calendar mini grid
  pattern of `NativeCalendarPage.qml` for the date and the hour/minute spin
  pattern of `NativeComposerTimePicker.qml` (chat schedule) for the time;
  the minimum (next whole minute) is computed at open time, exactly like the
  reference `showPanel("schedule")`.

## Dormant status (per #1256/#1243 precedent)

The mail send/outgoing wire API round is not landed: text submission runs
through the token-only path and the outgoing attempts ledger is local
(`docs/NATIVE_DESKTOP_MAIL_OUTBOX.md`). This lane therefore ships:

- the split chevron + Schedule menu item **dormant**: `scheduleAllowed` is
  false while no schedule handler exists, so the chevron renders disabled in
  the live UI; the schedule dialog and its whole-minute floor are complete
  and driven through a test seam, ready for the wire round.
- the discard confirm with local semantics: danger Delete clears the compose
  state (fields, body, attachments list, remembered selection) and closes;
  server draft deletion joins when the draft-delete endpoint round lands.

## Deviations (recorded)

- The native compose editor is QQuickTextEdit + the bit ledger in
  `NativeComposeEditor` (bold/italic/underline only). The reference inserts
  an `<a href>` anchor node; native inserts the validated URL as plain text
  at the remembered selection (replacing the selection). A link span in the
  format ledger joins the rich-HTML wire round.
- Qt 6.10 Quick has no per-item tab-order API; the dialogs use the house
  focus trap pattern (per-stop Keys handlers) instead of Radix focus scopes.
- Qt 6.10 Quick Controls `Dialog` has no `description` property (qmllint
  `missing-property`): the schedule dialog renders
  `mail.compose.scheduleDescription` as the first content-row label under the
  title instead of a header description line.

## Acceptance (extend `native-mail-test.cpp`, ctest group `native-native-mail`)

1. `mailComposeLinkDialogValidatesProtocolAllowlist`: ftp:// and bare text
   produce the danger notice + focus return with no insertion; http://,
   https:// and mailto: insert at the remembered selection (selection
   replaced); Insert disabled while the field is blank/whitespace; Enter
   submits.
2. `mailComposeScheduleDialogMinimumIsNextWholeMinute`: the picker refuses
   instants earlier than `floor(now/60s)*60s+60s`; submit disabled with no
   selection and for non-future instants.
3. `mailComposeDiscardConfirmDeletesOnlyViaDangerButton`: Cancel keeps the
   draft text and window; danger Delete clears and closes; the compose
   button in the list row re-opens with empty state.
4. `mailComposeSendSplitMenuDormant`: chevron 44 px wide beside Send,
   disabled while scheduling is not allowed, its menu holds the Schedule
   item; flip on a test seam proves the item opens the schedule dialog.
5. `mailComposeSendLabelSwitchesForMultipleRecipients`: with 2+ rows or
   reply-all mode the Send label reads "Send to all" (ru: "Отправить всем").
6. Gate flip in the same PR: the insert-toolbar expectations
   (`native-mail-test.cpp:8447-8474`) move `mailComposeInsertLink` from
   disabled to enabled.
7. Catalog guard: every new `qsTr` string gets its `workspace_ru.ts` entry
   (lupdate merge must end with zero `type="vanished"` attributes).

## From-selector sender rebinding (#1360)

The From control and the guarded submission share one source of truth.
- `MailStore::bindNewTextSubmission()` additionally returns the bound `account`
  so the dialog seeds `senderAccountId` from it: the selector, the sender label,
  the Drafts folder and the verified sender agree from the first frame.
- `MailStore::rebindNewTextSubmission(accountUuid)` is the only way to move a
  compose to another mailbox. It refuses (empty map, binding untouched) while
  a send is in flight, when no binding exists, when the target is not an
  active `imap_smtp` mailbox with an email, or when its Drafts folder is
  missing or ambiguous. Re-selecting the bound account returns the current
  token unchanged; a successful switch reissues the guarded token for the new
  account and its own Drafts folder.
- `NativeMailComposeDialog.applySenderSelection()` drives both From paths
  (ComboBox activation and delegate click). On refusal the selector snaps back
  to the bound account, so a visible selection can never contradict what Send
  will submit; no send is ever retargeted after it started.

Witness cases (same group): `sendHonorsSelectedFromMailbox` (two active
mailboxes; the guarded draft POST must carry the selected mailbox Drafts
folder and the send settles `queued`) and `senderSwitchCannotRebindInFlightSend`
(rebind refused mid-flight; selector stays on the started account).
