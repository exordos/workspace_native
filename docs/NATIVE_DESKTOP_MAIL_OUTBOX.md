# Native desktop mail: outbox view, outgoing attempts model, delivery toasts (#1256)

Reference baseline: `workspace_ui ad280b0294f45616babb7bfd1e32a0fc144e1179`.
Delta row GAP-M9 of `docs/NATIVE_DESKTOP_MAIL_WORKSPACE.md`. Part of #1208.

## Scope split (recorded deliberately)

This issue also names the compose-dialog Send phases / split menu
(`mail-compose.ui.tsx:58-62,119-125,428-475`) and the Send -> Send to all
label switch. That seam lives inside `NativeMailComposeDialog.qml`, which is
currently owned by the stacked compose lanes #1325/#1326 (PR #1329/#1331) and
#1254's dialog round #1328 explicitly includes the "Send split menu". To avoid
concurrent edits on the same unlanded seam, this lane ships:

1. the per-account Outbox sidebar row + outbox view section,
2. the local outgoing attempts model (state machine + persistence),
3. delivery toasts bound to local attempt transitions,

and leaves the compose-dialog send-phase/split-menu wiring to #1328, which will
consume the same attempts model. Acceptance items about the Send label switch
in #1256 are delivered by #1328 on top of this model.

## Dormant status (per #1256 contract)

The client send/outgoing wire API is not landed yet (`src/mail-store` has no
send/outgoing endpoint round). Following the #1243 precedent, this lane ships
the UI dormant: the attempts model, the view, and toast wiring exist and are
driven by local state transitions and a test seeding seam; no HTTP calls are
made until the wire round lands. The PR body states this status.

## Reference contract (measured at the baseline sha)

### Outgoing attempts model (`mail/model/messages/mail-outgoing.model.ts`)

- Attempt statuses: `prepared | checking | retryable | queued | sent | failed`.
- Outbox item status excludes `sent`; `sent` attempts disappear from the list.
- `needsMailOutboxAttention(item)` = `status === "retryable" || status === "failed"`
  (`mail-outgoing.model.ts:33-35`).
- The visible list merges the local attempt ledger with the server outbox
  snapshot (server part is dormant here): attention-first ordering is by
  `updatedAt` desc, tie-break `serverUuid` asc (`compareOutboxItems`).
- Retry action is legal only from `retryable`; copy-draft action only from
  `failed` (`retrySend`, `copyFailedMessage` guards).
- Ledger persistence survives restarts (reference: localStorage; native: the
  SessionVault/cache analogue chosen in the implementation round).

### Sidebar entry (`mail/features/mailbox/mail-sidebar.ui.tsx:48-52,146-164`)

- Per account, after the folders (drafts position), when the account has
  outgoing attempts or its outbox is selected: row "Outbox"
  (`mail.outbox.title`), icon `send_outline`, count badge = attention count,
  `countDescription` = `mail.outbox.attentionCount_{plural}`; visible when the
  account section is expanded (`:391-395` for the collapsed rail).

### Outbox view (`mail/features/compose/mail-outbox.ui.tsx`)

Section `p-5 gap-3 bg-bg`:
- Header: h2 `text-sm font-semibold text-text-primary` = Outbox; optional
  mailbox email label `text-xs text-text-secondary`; description
  `text-xs text-text-secondary`.
- Filter segment: `grid w-80 max-w-full grid-cols-2 rounded-lg bg-card-bg`,
  buttons `px-2 py-2 text-sm`, active `bg-card-bg-active text-text-primary`,
  inactive `text-text-secondary`; labels All / Needs attention;
  `role=group aria-label=mail.outbox.filterLabel`; attention filter keeps only
  attention rows.
- Rows (`min-h-14 px-1 py-3 border-b border-border-subtle gap-x-4`, wide grid
  `[minmax(0,1.4fr)_minmax(0,0.9fr)_12rem]`):
  subject `font-semibold text-text-primary break-words`, fallback chain
  `subject` else `Message {first 8 uuid chars}` (RU `Письмо {…}`), empty
  subject => No subject / Без темы; failed rows add the `duplicateWarning`
  second line `text-text-secondary`; status cell `gap-1.5` with warning glyph
  18 `text-indicator-yellow #ffd633` when attention, status text
  `text-text-primary` when attention else `text-text-secondary`; trailing sm
  outline button right-aligned ("Retry original send" for retryable, "Create
  draft copy" for failed), busy while the action is pending.
- Status labels (STATUS_LABELS): prepared Preparing to send… / checking
  Checking send status… / retryable The original draft is ready to retry. /
  queued Queued / failed Could not confirm sending.
- Error state: `role=alert` "Could not refresh the outbox." + sm Retry button.
- Empty/loading: `role=status` line with Spinner sm + "Loading outbox…", or
  "No outgoing messages" / "No messages need attention".

### Delivery toasts (`mail-outgoing-notifications.hook.ts:96-115`)

On attempt status transitions: to `sent` => success toast "Sent"; to `queued`
right after send => success "Queued"; to `failed` / `retryable` => warning
toast "Could not confirm sending" / "The original draft is ready to retry."
carrying an "Open outbox" action.

### Strings (en | ru, `mail.*`)

- outbox.title: Outbox | Исходящие
- outbox.description: Messages waiting to be sent, being checked, or needing
  attention. | Здесь письма в очереди, на проверке или с проблемой отправки.
- outbox.filterLabel: Outbox filter | Фильтр исходящих
- outbox.attention: Needs attention | Требуют внимания
- outbox.attentionCount: {count} message needs attention (plural one/few/many:
  письмо требует внимания / письма требуют внимания / писем требуют внимания)
- outbox.empty: No outgoing messages | В исходящих пока нет писем
- outbox.emptyAttention: No messages need attention | Нет писем, требующих внимания
- outbox.loading: Loading outbox… | Загружаем исходящие…
- outbox.loadError: Could not refresh the outbox. | Не удалось обновить исходящие.
- outbox.open: Open outbox | Открыть исходящие
- compose.preparingSend: Preparing to send… | Подготовка к отправке…
- compose.checkingSend: Checking send status… | Проверяем отправку…
- compose.retryReady: The original draft is ready to retry. | Можно повторить отправку
- compose.sendSent: Sent | Отправлено
- compose.sendQueued: Queued | В очереди
- compose.deliveryFailed: Could not confirm sending | Не удалось подтвердить отправку
- compose.duplicateWarning: Some recipients may have received this message.
  Sending again can create a duplicate. | Часть получателей могла уже получить
  письмо. При повторной отправке возможен дубликат.
- compose.copyFailedDraft: Create draft copy | Создать копию черновика
- compose.retrySend: Retry original send | Повторить отправку
- compose.copyFailedError: Couldn't copy the message to a new draft. |
  Не удалось создать черновик из письма.
- compose.outgoingReference: Message {{id}} | Письмо {{id}}
- list.noSubject: No subject | Без темы; list.all: All | Все

## Native integration points

- `src/mail-store.{h,cpp}`: outgoing attempts section (dormant):
  `Q_PROPERTY` list of outbox items per account + attempt transitions,
  `mailChanged`-announced narrowly (only on attempt-list changes), test seeding
  seam `seedOutgoingAttemptForTest`, retry/copy entry points that currently
  only perform the local transition and announce it (wire calls land with the
  send API round).
- `qml/Main.qml` mail sidebar: Outbox row per account after the folder rows,
  count badge = attention count (reuse the folder-row badge shape).
- `qml/NativeMailPage.qml`: outbox section rendered in the reader column when
  an account's outbox is selected (same slot the folder message list uses),
  following the measured geometry above.
- Toasts: native notification surface already used by mail errors; transition
  events come from the attempts model, "Open outbox" action selects the row.
- i18n: every `qsTr` string above goes into
  `packages/native/translations/workspace_ru.ts` in the same PR (catalog guard).

## Acceptance (native-mail window cases + store cases)

- Store: attempt state machine transitions (prepared -> checking -> queued /
  retryable / failed), attention predicate, retry legal only from retryable,
  copy legal only from failed, restart persistence round.
- Window: sidebar Outbox row appears with the first attempt + badge counts
  attention rows only; header/filter geometry pins (32 px gutters, w-80=320 px
  filter, active segment background swap); the five status labels render per
  status; warning glyph only for retryable/failed with #ffd633; subject
  fallback chain incl. `Message {8 chars}` and No subject; failed row carries
  the duplicate warning line; retry/copy button placement (trailing column);
  loading line, empty line (both filter variants), error line + Retry.
- Dormancy assertion: no HTTP traffic is produced by opening the outbox view
  (traffic-pinned cases stay untouched).
