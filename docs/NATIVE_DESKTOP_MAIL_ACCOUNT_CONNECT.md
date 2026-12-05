# Mail account connect dialog and mailbox actions menu (#1257)

Part of #1208 (delta row GAP-M10 in `docs/NATIVE_DESKTOP_MAIL_WORKSPACE.md`).

Reference contract: workspace_ui `ad280b0294f45616babb7bfd1e32a0fc144e1179`
(local review tree `7f676650e1990baf226d9831d686eb84919622fb`, files verified
identical for the cited paths).

## Reference source measured

Connect dialog (`packages/web/src/applications/mail/features/mailbox/mail-connect-dialog.ui.tsx`):

- `AppDialog` titled `mail.connect.title` ("Connect mailbox" / "Подключить
  почтовый ящик"), description `mail.connect.description` ("Enter the details
  for an existing mailbox." / "Укажите настройки существующего почтового ящика."),
  `scrollBody`, close button hidden while submitting (:72-85).
- Required inputs in fixed order (:14-19, :89-100): `email` (type email,
  autocomplete username), `password` (current-password), `imapHost`, `smtpHost`
  - each full width `rounded-lg border-border-subtle bg-bg-elevated px-3 py-2.5`
  with `focus:ring-2 ring-accent`; disabled as a fieldset while submitting.
- `<details>` Advanced block (:101-146) auto-opens on invalid submit
  (`onInvalid`): optional `username` with placeholder `mail.connect.usernameDefault`
  ("Same as the email address" / "Совпадает с почтовым адресом"), then per
  protocol IMAP/SMTP a 2-col grid `gap-3` with port number input
  (min 1 max 65535, defaults `imap 993` / `smtp 465`) and TLS select with the
  two options `TLS` (`implicit`, default) and `STARTTLS` (`starttls`).
- Submit (:153-155): full-width primary button, label `Connect` ->
  `Connecting…` while submitting (`mail.connect.submit` / `connecting`; RU
  "Подключить" / "Подключается…"), disabled while submitting.
- Result handling (:64-68): `"created"` closes the dialog; `"failed"` shows the
  alert `mail.connect.failed` ("Could not save this mailbox. Check the settings
  and try again." / "Не удалось сохранить ящик. Проверьте настройки и попробуйте
  снова.") and `"forbidden"` `mail.connect.forbidden` ("You do not have
  permission to connect a mailbox." / "У вас нет права подключать почтовые
  ящики.") - both as `p role=alert text-notice-base` (:148-152).
- Values sent trimmed (:45-63): `{email, password, username: trimmed ||
  undefined, imap:{host,port,tls}, smtp:{host,port,tls}}`.

Connect entry (page mount): `mail-session-page.ui.tsx:452` renders
`MailRouteNotice` with `mail.connect.welcome` ("Connect a mailbox to get
started" / "Подключите почтовый ящик") plus the connect action button
`mail.connect.action` ("Connect mailbox" / "Подключить ящик") when no mailbox
is connected.

Account actions (`mail-account-actions.ui.tsx` + `mail-sidebar.css:9-17`,
mounted at `mail-sidebar.ui.tsx:249` on the account header row):

- Ghost trigger: `moreVert` icon 18 px `text-icon-base px-2`,
  aria-label `mail.account.actions` ("Mailbox actions for {{address}}" /
  "Действия с ящиком {{address}}"). Hidden (opacity 0) unless the account
  header row is hovered, focus-within, or the menu is open
  (`mail-sidebar.css:10-17`).
- Menu has a single item: `Delete connection` / "Удалить подключение" (danger)
  for action `delete`, or `Disconnect mailbox` / "Отключить ящик" for `disable`
  (`mail.account.delete` / `disable`).
- Confirm dialog is titled by the action label. Description
  `deleteConfirm` "Enter {{address}} to delete the connection." / "Чтобы
  удалить подключение, введите адрес {{address}}." or `disableConfirm`
  "Sync will stop for {{address}}. Imported messages will be kept." /
  "Синхронизация ящика {{address}} остановится. Импортированные письма
  сохранятся.".
- Delete flow renders a confirm input labelled `mail.account.confirmAddress`
  ("Confirm email address" / "Почтовый адрес для подтверждения"); the danger
  submit stays disabled until the trimmed input equals the address exactly.
  Disable flow uses a primary submit and no input. Focus lands in the address
  input on open and returns to the trigger on close (:90-98).
- Footer: Cancel + submit (danger for delete / primary for disable), submit
  shows loading while in flight; `role=alert text-danger` error line surfaces
  `mail.account.deleteFailed` / `disableFailed` / `forbidden`.

## Wire contract (`packages/web/src/shared/api/mail-catalog.api.ts:113-133`,
`model/mailboxes/mailboxes.model.ts:532-597`)

- Connect: `POST /api/workspace/v1/external_accounts/` with body
  `{"provider": "imap_smtp", "settings": {email, password, username?,
  imap:{host,port,tls}, smtp:{host,port,tls}}}` -> account DTO.
  Result `"created"` on success; 403 maps `"forbidden"`, anything else `"failed"`.
- Remove action `delete`: `DELETE /api/workspace/v1/external_accounts/{uuid}`.
- Remove action `disable`: `PUT /api/workspace/v1/external_accounts/{uuid}`
  with body `{"disabled": true}`.
- On acknowledged writes the account catalog is updated immediately (connect
  appends the acknowledged DTO before refreshing; remove omits the mailbox
  locally) and a catalog `refresh()` is scheduled.

## Native counterpart (workspace_native)

- `packages/native/src/native-external-accounts.{h,cpp}` already owns the
  `external_accounts` collection for zulip/groupware providers (controller
  property `mailAccounts`, `Main.qml:15111+`). Extend it with two write seams
  following the existing owner-guarded `write()` pattern:
  - `Q_INVOKABLE void connectMailbox(const QVariantMap& form)` -> posts the
    reference envelope above; emits
    `mailboxConnectFinished(QString result)` with `"created" | "failed" |
    "forbidden"`; `busy` stays true while the request is in flight; on
    `"created"` the row is appended to `rows()` before `refreshIfOpen()`.
  - `Q_INVOKABLE void removeMailbox(const QString& uuid, const QString& action)`
    -> DELETE vs PUT `{"disabled": true}` per the action; emits
    `mailboxRemoveFinished(QString result)` with `"removed" | "failed" |
    "forbidden"`; on `"removed"` the account (and its folder groups) disappears
    from `rows()` before `refreshIfOpen()`.
- `packages/native/qml/NativeMailPage.qml`: the account header rows in the
  folder column (:904-980 modelData shape already carries
  `account/connectionStatus/connectionError`) gain the hover-revealed
  `moreVert` trigger opening a one-item menu + the confirm dialog; the
  empty/welcome state (:883 "No mailboxes connected") gains the `Connect
  mailbox` button opening the connect dialog.
- New `packages/native/qml/NativeMailConnectDialog.qml` (AppDialog family like
  the existing mail dialogs) with the field order, defaults and alerts pinned
  above. All new tr() strings go into
  `packages/native/translations/workspace_ru.ts` with the RU texts quoted
  above.

## Deviations

- None planned. Qt Basic selects replace the Tailwind select; port spin fields
  keep the 1..65535 clamp. The `<details>` auto-open maps to expanding the
  advanced section when the server rejects the submit (same user-visible
  outcome).

## Acceptance

- `native-controller-inbox-test` (external_accounts fixture): connect posts the
  reference envelope - provider `imap_smtp`, trimmed hosts, default ports
  993/465, TLS enum `implicit`/`starttls`, username omitted when blank; 403 ->
  `forbidden`, 5xx -> `failed`; created DTO visible in `rows()` before refresh.
  Remove: `delete` issues DELETE on the uuid path, `disable` issues PUT
  `{"disabled": true}`; `"removed"` drops the account from `rows()`.
- `native-mail` window cases: connect dialog field order + default ports +
  TLS options; Connect -> Connecting… label flip while the request is deferred
  (mock `defer`); the two error alerts; the mailbox actions trigger is hidden
  until hover; delete confirm submit stays disabled until the exact address is
  typed; disable confirm uses the primary button without the input.
- Cards from the #1210 sidebar GAP rows (account actions) close with this lane.
