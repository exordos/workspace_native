# Mail workspace parity re-measurement (#1208)

Status: measurement in progress (source map + shell/list anchors landed here;
per-surface extraction runs in the linked subtasks).

## Contract shift

Upstream `exordos/workspace_ui#445` ("Implement native Workspace Mail", landed
2026-12-03) replaced the old `/mail` `EmbedFrame` placeholder with a full React
mail application under `packages/web/src/applications/mail` (75 files on the
UI/model surface at the contract sha). Every previous native mail design note
that cited the embed placeholder (`NATIVE_DESKTOP_MAIL_OVERSIZED_NOTICE.md`,
`NATIVE_DESKTOP_MAIL_PARTIAL_RESULTS.md` reference sections, closed issues
#31/#35) no longer describes the reference: there is now a real, measurable
design contract and no web-mode fallback card.

Reference contract revision: `ad280b0294f45616babb7bfd1e32a0fc144e1179`
(workspace_ui master, 2026-12-03). All file paths below are relative to
`packages/web/src/applications/mail/` unless stated otherwise.

## Source map (reference)

| Surface | Files |
| --- | --- |
| Workspace shell | `pages/mail-workspace.ui.tsx`, `pages/mail-workspace.css`, `pages/mail-session-page.ui.tsx` (route wiring via `pages/mail/mail-page.ui.tsx`) |
| Sidebar (accounts + folders) | `features/mailbox/mail-sidebar.ui.tsx`, `mail-sidebar.css`, `mailbox-props.hook.ts`, `model/mailboxes/mailboxes.model.ts` |
| Message list + rows + search/toolbar | `features/mailbox/mail-list.ui.tsx`, `mail-message-row.ui.tsx`, `mail-list-toolbar.ui.tsx`, `mail-list.css`, `mail-list-search.hook.ts` |
| Reader | `features/reading/mail-reader.ui.tsx`, `mail-reader.css`, `mail-reader-props.hook.ts` |
| Compose (dialog, editor, recipients, toolbar, outbox) | `features/compose/mail-compose.ui.tsx`, `mail-compose-fields.ui.tsx`, `mail-compose-recipient-field.ui.tsx`, `mail-compose-toolbar.ui.tsx`, `mail-compose-dialogs.ui.tsx`, `mail-outbox.ui.tsx`, `mail-compose.css`, drafts/outbox hooks |
| Account connect + actions | `features/mailbox/mail-connect-dialog.ui.tsx`, `mail-account-actions.ui.tsx`, `features/actions/*` |
| Behaviour prior art | `e2e/workspace-mail-reading.spec.ts` (root `e2e/`), `docs/plans/mail-architecture/**` (root `docs/`), every `*.test.tsx` beside its component |

Token resolution: Tailwind classes resolve through
`packages/web/src/shared/lib/themes/tokens.ts` (cite token name + hex per
light and dark mode). i18n keys live in `packages/web/src/i18n/locales/{ru,en}.json`
(`mail` namespace plus `email`, `searchMailbox`, `searchDownloadedMailbox`).

## Extracted anchors (measured at ad280b0)

Workspace shell (`pages/mail-workspace.css`):

- Two-column grid: `clamp(180px, 20vw, 317px)` sidebar column + `minmax(0, 1fr)`
  content column; `padding-top: 4px`; colors `--color-text-primary` / `--color-bg`.
- The list+reader live inside `.mail-workspace__content` (flex row, panes swap
  via `hidden`); a focused pane shows `outline: 1px var(--color-accent)` with
  `outline-offset: -1px`.
- Focus rings on sidebar/list controls: `outline: 2px solid var(--color-accent)`,
  `outline-offset: -2px` (`mail-sidebar.css`, `mail-list.css`).
- Scroll-position contract: switching folder/reader captures the first partially
  visible `[data-mail-message-id]` row anchor plus its offset and restores by
  anchor, not raw scrollTop (`captureListPosition`/`restoreListPosition`,
  `mail-workspace.ui.tsx`). This is the upstream contract behind native #1191.

Message list rows (`features/mailbox/mail-list.css`):

- Row grid: `0.5rem 2rem var(--mail-sender-width) minmax(0, 1fr) max-content`,
  column gap `0.75rem`, `padding-block: 0.4375rem`.
- Sender column `clamp(5.5rem, 19cqw, 16rem)`; flags column `3.5rem` wide;
  subject `max-width: min(22rem, 80%)`; body inner gap `0.5rem`.
- Container breakpoint `width < 36rem`: sender `clamp(5.5rem, 28cqw, 10rem)`,
  flags `3.25rem`, gap `0.5rem`, preview line hidden, subject up to 100%.
- Checkbox indeterminate state: accent border + fill with a `0.5rem x 0.125rem`
  `--color-on-accent` dash, `border-radius: 1px`.
- Star is absolutely positioned off the sender column start
  (`left: 0.5rem + 2rem + 2*gap + sender-width - flags-width`), compact mode
  `1.5rem x 1.5rem`.

## Native counterparts (to re-measure against the anchors above)

`packages/native/qml/NativeMailPage.qml`, `NativeMailReader.qml`,
`NativeMailComposeDialog.qml`, `NativeMailActions.qml`, `src/mail-store.{h,cpp}`;
existing notes `docs/NATIVE_DESKTOP_MAIL_{CALENDAR,FOLDERS,OVERSIZED_NOTICE,PARTIAL_RESULTS}.md`.

## Shell + sidebar delta table (#1210, measured at ad280b0)

Reference `packages/web/src/applications/mail/` vs native `packages/native/qml/NativeMailPage.qml`.
Token hexes are Blue Cold dark / light (`shared/lib/themes/blue-cold.ts`); indicator colors are
global (`shared/app/app.styles.css:337-343`): yellow `#ffd633`, purple `#8d6dff`, green `#26c038`,
orange `#ff8900`, blue `#4b98e6`. Key palette hexes used below: `sidebar-bg` `#222328`/`#ffffff`,
`sidebar-item-hover` `#2c3747`/`#cde6ff`, `card-bg-active` `#2c3747`/`#cde6ff`,
`icon-base` `#707070`/`#989898`, `text-secondary` `#999999`/`#787878`, `border-subtle`
`#33384d`/`#d8e4ef`, `badge-bg` `#3d5eff`/`#7087ff`, `badge-text` `#ffffff`, `accent`
`#7087ff`, `on-accent` `#141517`/`#1b1b1d`, `danger` `#d92d20`, `notice-base` `#3d5eff`/`#7087ff`.
Badge `sm` geometry (`shared/ui/badge/badge.tsx:22`): height 16 px, min-width 16 px,
padding-inline 4 px, font 10 px, radius full.

### Shell

| Property | Reference (file:line) | Native (file:line) | Verdict |
| --- | --- | --- | --- |
| Sidebar column width | `pages/mail-workspace.css:4` `clamp(180px, 20vw, 317px)`; aside `mail-sidebar.ui.tsx:593` `w-[317px]` overridden by `width:100%` (`mail-workspace.css:16-18`) | `NativeMailPage.qml:164` `Math.min(320, Math.round(width*0.30))` | DELTA-1 |
| Workspace top padding | `mail-workspace.css:7` `padding-top: 4px` | no shell-level top offset (`NativeMailPage.qml:157-175`) | DELTA-1 |
| Sidebar surface | `mail-sidebar.ui.tsx:593` `bg-sidebar-bg rounded-lg` (8 px), `px-2` 8 px, `pt-5` 20 px | `:166-174` `sidebar-bg`, radius 8, margins 8/20 | MATCH |
| Pane swap model | list+reader both mounted, `hidden` toggling + pane focus outline 1 px accent offset -1 px (`mail-workspace.css:29-36`) | native swaps a single pane (`reading` flag, `:358/750-765`) | DELTA (documented deviation: native single-pane layout; pane-outline contract not applicable) |

### Compose button and disclosure

| Property | Reference | Native | Verdict |
| --- | --- | --- | --- |
| Compose label | `mail.sidebar.compose` = `New message` / `Написать письмо` (`mail-sidebar.ui.tsx:604`) | `qsTr("Compose")` (`:181`) | DELTA-2 |
| Compose leading icon | plus 20 px with 3 px padding -> 14 px glyph (`:601`) | 18 px glyph (`:196-201`) | DELTA-2 |
| Compose bottom gap | `mb-5` = 20 px (`:602`) | ColumnLayout spacing 12 (`:175`) | DELTA-2 |
| Initial expansion | only active/first account expanded (`:629-632`); chevron 20 px `text-icon-base`, up when expanded (`:230-233`) | all groups expanded until collapsed (`:39`, `:284`); chevron 14 px muted (`:258-261`) | DELTA-3 |
| Account group gap | list `gap-5` 20 px + `pb-4` 16 px (`:624`) | group `bottomPadding: 8` (`:234`) | DELTA-3 |

### Account header row

| Property | Reference | Native | Verdict |
| --- | --- | --- | --- |
| Row height / gap | `min-h-7` 28 px, `gap-2` 8 px, `px-3` 12 px, `text-sm` 14 px (`:227`) | height 40, spacing 10 (`:240`, `:256`) | DELTA-3 |
| Avatar | 28 px circle; tone = indicator purple/blue/orange/green + `on-accent` initial, or photo (`:97-102`, `:235-241`) | 28 px circle, `accent-soft` bg + `text-primary` initial, no photo/tone (`:827-837`) | DELTA-3 |
| Hover | `hover:bg-sidebar-item-hover` (`:220`) | same token (`:251`) | MATCH |
| Account unread | Badge sm when `count > 0` (`:244-246`) | `UnreadBadge` height 16, min-width 16, font 11 px (`:809-825`) | MATCH (font 10 vs 11: DELTA-4) |
| Connection status line | `text-xs` 12 px `px-3 pt-1`; connecting `text-text-secondary` / error `text-notice-base` + `title=connectionError`; strings `mail.connect.connecting` `Connecting…`/`Подключается…`, `mail.connect.error` `Could not connect mailbox`/`Не удалось подключить ящик` (`:256-264`) | absent | GAP-5 |
| Account actions | `.mail-account-actions` opacity 0 -> 1 on header hover / focus-within / open (`mail-sidebar.css:9-17`) | absent | GAP (#1213 scope: connect + account actions) |
| Focus ring | `outline: 2px solid var(--color-accent)`, offset -2 px, all sidebar buttons (`mail-sidebar.css:2-7`) | 1 px accent border on visualFocus (`:252-254`, `:303-305`) | DELTA-4 |

### Folder rows

| Property | Reference | Native | Verdict |
| --- | --- | --- | --- |
| Row height | `min-h-[42px]` (`:544`) | 42 (`:295`) | MATCH |
| Divider | `border-b` `--color-border-subtle` at 80 % alpha; suppressed only when selected (`border-b-transparent`) (`:544`) | 1 px full-alpha `border-subtle`, suppressed when selected OR hovered (`:305-311`) | DELTA-4 |
| Selected fill | token `card-bg-active` (`:544`) | token `sidebar-item-hover` (`:302`) - identical hexes only in Blue Cold | DELTA-4 |
| Icon slot | 28 x 28 grid center; glyph 28 px default, starred 24, trash 18 (`:95`, `:554-556`) | 20 x 20 glyph (`:315-320`) | DELTA-6 |
| Trash icon tone | `text-danger` `#d92d20` (`:277`, `:531`) | same tone as other folders (`:317`) | DELTA-6 |
| Archive icon | `archive` glyph (`:89`) | no `archive` case -> `folder.svg` fallback (`:57-74`) | DELTA-6 |
| Icon tone | unselected `text-icon-base` -> hover `text-text-secondary`; selected `text-text-primary` (`:530`) | `text-secondary` unselected / `text-primary` selected, no hover step (`:317`) | DELTA-6 |
| Row gap | `gap-2` 8 px (`:552`) | RowLayout spacing 12 (`:314`) | DELTA-6 |
| Unread badge | Badge sm shown when `count > 0` (`:558`) | `UnreadBadge` same rule (`:330-333`) | MATCH |
| Outbox row | rendered directly after the drafts folder (`:147-163`, `:321`); yellow badge `bg-indicator-yellow` `#ffd633` + `on-accent` + sr-only attention text (`mail.outbox.attentionCount`, en `{{count}} message needs attention`) | absent | GAP (#1213 scope: outbox) |

### Folder management (custom folders)

Reference supports full custom-folder CRUD in the sidebar (`:282-319`, `:325-389`):
`New folder` button height 42 px `text-text-secondary` with plus-20 leading icon (`mail.sidebar.newFolder`
`New folder`/`Новая папка`); inline form = compact field (`maxLength` 255, Escape closes and restores
focus) + confirm/cancel 32 x 32 buttons (`mail.sidebar.createFolder`/`common.save`, `common.cancel`);
`moreVert`-18 ghost trigger per custom row (`mail.sidebar.folderActions`) with `common.rename` and
danger `common.delete`; delete confirmation dialog `mail.sidebar.deleteNamed` /
`mail.sidebar.deleteConfirm`; pending line `mail.actions.pending` `Applying changes…`/
`Применяем изменения…`; inline error `text-danger`. Native sidebar has none of this.

| Verdict | GAP-7 |
| --- | --- |

### Sidebar-level states

| Property | Reference | Native | Verdict |
| --- | --- | --- | --- |
| Loading | centered column inside scroll, Spinner md + `mail.sidebar.loading` `Loading mailboxes…`/`Загружаем почтовые ящики…`, `aria-busy` (`:607-616`) | no sidebar-level state (list-level `mailLoadingState` only, `:715-724`) | GAP-8 |
| Empty | `mail.sidebar.empty` `No mailboxes connected`/`Нет подключённых ящиков` centered `text-sm text-text-secondary` (`:613-616`) | no sidebar-level empty text | GAP-8 |
| Error + retry | centered alert + `common.retry` sm button; `mail.sidebar.loadError` (`:617-621`) | list-level `mailErrorState` only (`:725-746`) | GAP-8 |
| Folder kind labels | `mail.sidebar.folders.{inbox,starred,sent,drafts,archive,spam,trash,custom}` = Inbox/Входящие, Starred/Избранное, Sent/Отправленные, Drafts/Черновики, Archive/Архив, Spam/Спам, Trash/Корзина, Folder/Папка | folder titles arrive from `mail-store` catalog | MATCH (verify strings in fix lane; catalog carries ru already) |

CTest pinning plan (numbers are pinned by the fix lanes once the deltas above are resolved):
sidebar column clamp 180/317 (DELTA-1), row height 42 + selected `card-bg-active` (DELTA-4),
icon slot 28 (DELTA-6), focus ring 2 px accent (DELTA-4), compose gap 20 (DELTA-2).

## Message list + rows delta table (#1211, measured at ad280b0)

Reference `packages/web/src/applications/mail/features/mailbox/`
(`mail-list.ui.tsx`, `mail-message-row.ui.tsx`, `mail-list-toolbar.ui.tsx`,
`mail-list.css`, `mail-list-search.hook.ts`) vs native
`packages/native/qml/NativeMailPage.qml` + `src/mail-store.cpp`. Row-grid,
compact-breakpoint and star/checkbox anchors are already in "Extracted anchors"
above; this table completes the extraction and judges the native side.
`sidebar-unread` hexes: blue-cold `#3d5eff`/`#7087ff`, orange-warm
`#ff0000`/`#ff8438` (`blue-cold.ts:31,93`, `orange-warm.ts:32,95`) - equal to
`badge-bg` only in blue-cold.

### Header and toolbar

| Property | Reference (file:line) | Native (file:line) | Verdict |
| --- | --- | --- | --- |
| Folder title | `h2` truncate `text-sm` (14) semibold (`mail-list.ui.tsx:439-441`) | 15 px DemiBold (`NativeMailPage.qml:363-371`) | DELTA-L1 |
| Selected count | header right, `mail.list.selectedCount` plural `{{count}} message(s) selected`/`Выбрано писем: {{count}}` accent semibold `role=status` (`mail-list.ui.tsx:442-444`) | hardcoded `Selected messages: 1`, single-selection model (`NativeMailPage.qml:372-377`, `mail.selectMessage` takes one uuid) | GAP-L2 (with selection row below) |
| Scope segment (All/Unread) | `grid h-10 w-[364px] max-w-[42cqw]` rounded-lg `bg-card-bg`, active cell `bg-card-bg-active text-text-primary`, inactive `text-text-secondary hover:bg-card-bg-active/60` (`mail-list-toolbar.ui.tsx:57-77`) | FilterButton pair `min(364, 43%)` x 38 px, radius 6, active `sidebar-item-hover` (`NativeMailPage.qml:387-411,777-792`) | DELTA-L1 (h38/r6 tokens vs h40/r8; identical hexes only in blue-cold, cf #1210 DELTA-4) |
| Select-mode button | outline `size=lg` with `list_checks` 28 icon, label `Select`/`Выбрать` <-> `Done`/`Готово`, `aria-pressed`, focus returned on exit (`mail-list-toolbar.ui.tsx:78-89`, `mail-list.ui.tsx:204-211,226`) | FilterButton `Select`/`Cancel` (ru `Отмена` class), no icon, no focus-return contract (`NativeMailPage.qml:412-421`) | GAP-L2 |
| Select-all checkbox | shown in select mode: square checkbox + `All` label, `indeterminate` when some visible selected, disabled on empty list (`mail-list-toolbar.ui.tsx:90-105`) | absent (no visible-select-all, no indeterminate dash `0.5rem x 0.125rem on-accent`, `mail-list.css:52-62`) | GAP-L2 |
| Search field | `SearchInput size=md` `min-w-32 max-w-[364px]` `bg-search-bg`, placeholder `mail.list.search` `Search mail`/`Найти` (`mail-list-toolbar.ui.tsx:110-117`) | 38 px field `min(360, 33%)`, `search-bg` bg, placeholder `Search mail...` with ellipsis (`NativeMailPage.qml:425-454`) | DELTA-L1 (label ellipsis, 360 vs 364) |
| Filter menu | `tune` 32 icon in `size-10` ghost button, filled+accent + count Badge when active; menu checkboxes `Starred`/`Has attachments` (`mail.list.filterStarred` `Избранные`, `filterAttachments` `С вложениями`) (`mail-list-toolbar.ui.tsx:119-163`) | absent (no starredOnly/attachmentsOnly filters at all) | GAP-L3 |
| Esc cancels selection | Escape clears selection + select mode, refocuses the select button (`mail-list.ui.tsx:219-224`) | absent | GAP-L2 |

### Rows (`mail-message-row.ui.tsx`)

| Property | Reference (file:line) | Native (file:line) | Verdict |
| --- | --- | --- | --- |
| Column model | grid `0.5rem 2rem clamp(5.5rem,19cqw,16rem) minmax(0,1fr) max-content` gap 12 padding-block 7, `min-h-12` px-3 (`mail-message-row.ui.tsx:55`, `mail-list.css:20-27`) | RowLayout gap 8 padding 12, fixed ratios: sender `min(240, 23%)`, subject `<= 36%`, time `<= 20%` (`NativeMailPage.qml:595-691`) | DELTA-L4 |
| Unread dot | `size-2` (8) rounded-full `bg-sidebar-unread`, invisible when read (`:80`) | 8 px circle `badge-bg` (`NativeMailPage.qml:644-653`) | DELTA-L1 (token, equal only in blue-cold) |
| Avatar | `Avatar size=sm` 32 px, photo `senderAvatarUrl` else 2-word initials uppercased in locale, `bg-bg` + `border-border-subtle` (`:36-38,82-84`, contract in reader #1212 DELTA-3) | 30 px `accent-soft` circle, first letter only, no photo, no border (`NativeMailPage.qml:654-658,827-838`) | DELTA-L4 |
| Sender/subject weight | both `font-semibold` only when unread (`:86,101`) | `Font.DemiBold` only when unread (`NativeMailPage.qml:769-775`) | MATCH |
| Sender fallback | `mail.list.unknownSender` `Unknown sender`/`Неизвестный отправитель` when name blank (`:29-31`); subject fallback `No subject`/`Без темы` (`:32`) | raw `from_address`, blank subject stays blank (`mail-store.cpp:131-132`, no fallback in QML) | DELTA-L4 |
| Thread-count badge | flags cell `h-7` right-aligned: Badge `count>1` `h-6 min-w-6 bg-card-bg-active px-2 text-xs text-text-primary` (`:88-96`) | absent; store DTO has no `threadCount` (`mail-store.cpp:126-141`) | GAP-L4 |
| Star control | ghost 28x28 button icon 24 `star`/`star_outline`, accent when starred, hover/focus reveal when unset (`opacity-0 group-hover:opacity-100`), `aria-pressed`, Spinner while pending, read-only 28 px span when toggle unavailable (`:45-49,114-141`) | static 18 px accent glyph in flow after sender, always visible when starred, no toggle/spinner (`NativeMailPage.qml:664-670`) | GAP-L4 |
| Preview line | secondary truncate next to subject (gap 8), subject `max-width: min(22rem, 80%)`; at container `< 36rem` preview hidden and subject up to 100% (`:98-108`, `mail-list.css:33-37,69-74`) | snippet always shown filling leftover width (`NativeMailPage.qml:676-682`), no compact step | DELTA-L4 |
| Time cell | locale `Intl {hour,minute}` 24h pairs, 14 px `text-text-muted`, right cell max-content (`:110-113`, `mail-list.ui.tsx:421-424`) | `QLocale::ShortFormat` time, 12 px `text-secondary`, `<= 20%` width (`mail-store.cpp:116-117`, `NativeMailPage.qml:683-690`) | DELTA-L1 (muted token, 12 px vs 14 px) |
| Row divider | `border-border-subtle/60` last:none; selected/hover swap to `rounded-lg bg-card-bg` and drop the divider (`:55`, `NativeMailPage.qml:613-625`) | same shape, full-opacity `border-subtle` (`:623`) | DELTA-L1 (alpha) |
| Order + grouping | sorted by `sentAt` desc unless `preserveOrder`; groups today/yesterday/week(7d)/older keyed on `createdAt ?? sentAt` with DST-safe local-day ordinals; headings `text-sm font-medium text-text-muted` mb-1 (`mail-list.ui.tsx:73-100,140-152`) | store order as served; `dayGroup` on `sentAt` (store already falls back to `created_at`), headings 15 px; `> 7d` rows grouped per `MMMM yyyy` month instead of one `Older` bucket (`NativeMailPage.qml:76-90,585-594`) | GAP-L5 |

### List states, continuation, selection scope

| Property | Reference (file:line) | Native (file:line) | Verdict |
| --- | --- | --- | --- |
| Loading | centered column min-h 208: Spinner md + `mail.list.loading` `Loading messages…`/`Загружаем письма…` (`mail-list.ui.tsx:250-261`) | BusyIndicator only, no text (`NativeMailPage.qml:715-724`) | GAP-L6 |
| Folder load error | status text `mail.list.loadError` `Could not load messages.`/`Не удалось загрузить письма.` role=alert + sm `Retry` in the same centered column (`:254-264`) | `Couldn't load mail` + default Button (`NativeMailPage.qml:725-746`) | DELTA-L6 |
| Empty states | `mail.list.empty` `This folder is empty`/`В этой папке пока нет писем`; filtered-empty `No matching messages`/`Письма не найдены`; drafts `noWorkspaceDrafts` (`:246-256`) | `No messages in this folder` (en wording differs, ru differs) / `No matching messages` (MATCH) (`NativeMailPage.qml:696-712`) | DELTA-L6 |
| Continuation | IntersectionObserver auto-load near the bottom + `Load more` fallback button, `loadingMore` status `Loading more messages…`, gap line `Some messages have yet to be loaded.`/`Часть писем ещё не загружена.`, per-continuation error + retry (`:268-318`) | top-of-list notices only: `listTruncated` (`NativeMailPage.qml:494-511`), `draftsUnavailable`/`refreshFailed` retry rows (native-specific, keep); no load-more/loading-more/gap line at the scroll end | GAP-L6 |
| Multi-select scope | selection is a Set of ids surviving filters (hidden selected stay selected); bulk `MailActions` for the whole set; hidden-selection notice `mail.list.hiddenSelection` (long ru contract) disables move/delete-forever groups; >1 selection disables reply/forward (`:160-229,442-483`) | single uuid selection; selection dropped when the row leaves the filter view (`NativeMailPage.qml:92-101,373,457-467`) | GAP-L2 |
| Search modes | text query debounced 200 ms; `mode=local` scans cached rows with `searchScanned` count, `mode=server` for unread/star flags; scope line `In downloaded mail from this folder`/`Server filters in this mailbox` (`mail-list-search.hook.ts:106-134`) | instant client filter over loaded rows `[sender,subject,snippet]` (`NativeMailPage.qml:49-55`) - equivalent to the reference `useLoadedMailListSearch` drafts fallback only | GAP-L3 |

### Follow-ups and CTest plan

Follow-up issues (one lane each): row grid + avatar + thread badge + star
control -> #1246; selection model (multi-select, select-all, Esc, hidden
scope, bulk bar, counts) -> #1247; search/filters (tune menu, starred/
attachments, scope labels, debounce) -> #1248; day-group `Older` bucket +
continuation states -> #1249; typography/token micro-deltas (L1 set) -> #1250.
CTest pins for the settled numbers go with those lanes (#1210/#1212 precedent).

## Measurement procedure (per subtask)

1. Read the FULL surface source at `ad280b0` (not diffs), extract every
   user-visible geometry/token/string with its file:line.
2. Measure the same property in the native QML (or window-test assertion).
3. Record MATCH or DELTA rows in this doc's per-surface section; every user-visible
   DELTA becomes a follow-up issue carrying its own Reference contract.
4. Pin the settled numbers in the `native-mail` CTest group.

Decomposition (one lane each): #1210 shell+sidebar, #1211 list+rows, #1212
reader, #1213 compose+outbox+connect dialog. Backend note: `workspace_backend#a417e13`
is server-side robustness only; no new client-facing endpoints.
