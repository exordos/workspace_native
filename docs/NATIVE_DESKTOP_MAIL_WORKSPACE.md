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

## Compose, outbox and connect delta table (#1213, measured at ad280b0)

Reference `packages/web/src/applications/mail/features/compose/` + `features/mailbox/mail-connect-dialog.ui.tsx` +
`mail-account-actions.ui.tsx` vs native `packages/native/qml/NativeMailComposeDialog.qml` / `NativeMailActions.qml`.
Extra Blue Cold hexes (dark/light) beyond the #1210 table: `bg` `#141517`/`#e4ecf3`, `bg-elevated`
`#222328`/`#ffffff`, `card-bg` `#282a32`/`#eef5fb`, `text-field-bg` `#222328`/`#eef5fb`, `text-muted`
`#707070`/`#989898`, `indicator-red` `#f04c4c`, `indicator-yellow` `#ffd633` (`app.styles.css:337,343`).
Row ids use the DELTA-M*/GAP-M* namespace; each GAP names its follow-up issue.

### Compose dialog shell and header

| Property | Reference (file:line) | Native (file:line) | Verdict |
| --- | --- | --- | --- |
| Dialog box | `mail-compose.css:8-25` `min(762px, 100%-24)` x `min(700px, 100%-24)`, gap 20, padding 20, radius 12, border `color-mix(text-primary 10%)` | `NativeMailComposeDialog.qml:83-87` `min(768, w-32)` x `min(704, h-32)`, spacing 10, padding 20, radius 12, `border-subtle` | DELTA-M1 -> #1252 |
| Scrim + anchoring | scrim `color-mix(bg 50%)` z 40 (`mail-compose.css:1-6`); anchored variant centers in the mail pane with `--mail-compose-pane-offset` 62.5px (`:27-39`); pointer-down-outside prevented (`mail-compose.ui.tsx:242`), close via Esc/close only (`:88` closePolicy equivalent) | Qt Basic modal dim, window-centered, `CloseOnEscape` (`:81-88`) | DELTA-M1 -> #1252 (pane anchoring deferred with single-pane deviation from #1210) |
| Title modes | 4 modes: New message / Reply / Reply all / Forward (`mail-compose.ui.tsx:31-36,118`), 16 px/leading-7 semibold (`:245`) | hardcoded `New message` 16 DemiBold (`:111,115-121`); reply/forward entry points not shipped (`NativeMailActions.qml:47-48`) | GAP-M2 -> #1252 |
| Header controls | minimize + maximize/restore + close, each 28 px slot (`size-7`) `mail-compose-icon` radius 4 `icon-base`, hover/pressed `card-bg-active`, close glyph 14 (`:248-272`, `mail-compose.css:79-100`); maximize box `calc(100% - 24px)` (`css:41-45`) | one close `NativeIconButton` glyph 18 (`:122-129`) | GAP-M2 -> #1252 |
| Minimized dock pill | portalled Button right 16 / bottom 16, max-width `min(320px, 100%-32)`, drafts icon 18 + truncated subject-or-title + chevron-up 16, aria `mail.compose.restoreDraft` (`:208-225`) | none (close discards nothing, keeps draft silently) | GAP-M2 -> #1252 |

### Envelope fields

| Property | Reference (file:line) | Native (file:line) | Verdict |
| --- | --- | --- | --- |
| To label + input | label `text-xs` 12 `text-muted` (`recipient-field:147`); input h-10 rounded-lg bg `color-mix(text-primary 5%)` (`mail-compose.css:66-69`), placeholder `Name or email address`/`Имя или никнейм участника` (`:155`) | label 13 `text-secondary` (`:131-135`), field h 40 with placeholder `Names or email addresses` (`:136-147`) | DELTA-M3 -> #1253 |
| Recipient chips | h-8 rounded-full bg faint, avatar 24 px indicator blue/purple/green + `on-accent` initial, name xs, remove 24 px glyph 12 (`recipient-field:208-241`) | plain comma-separated text only | GAP-M4 -> #1253 |
| Suggestion combobox | max 6 matches (name+email, minus used), listbox top-16 max-h-44 radius 8 `bg-elevated` p-1 shadow, ArrowUp/Down wrap + Enter/,/; commit + Escape-collapse-only-with-matches + Backspace-removes-last + paste split (`recipient-field:47-143,189-202`) | none; blur validation only | GAP-M4 -> #1253 |
| Invalid recipient line | `text-danger text-xs` `Enter a valid email address or choose a contact.`/`Укажите корректный адрес или выберите контакт.` on invalid commit/blur (`recipient-field:167,203-207`) | `Enter at least one recipient.` after blur (`:148-155`) | DELTA-M3 -> #1253 |
| Cc/Bcc/From rows | appended above subject when expanded or non-empty; From = Select bg faint (name + email description), toggle buttons Bcc/From/Cc in subject-row tail, From disabled with no senders (`fields:17-104`) | not present | GAP-M4 -> #1253 |
| Subject row | min-height 31 pb-3 border-b `border-subtle`, label `text-muted` 14/18 inline, placeholder `Email subject`/`Тема письма` (`fields:78-88`, `css:106-117`) | RowLayout label 13 + underline-accent-on-focus field h 36 (`:156-184`) | DELTA-M3 -> #1253 |
| Draft wire (cc/bcc/sender) | `mail-draft-sync.lib.ts:98-108` PUT/POST body carries `to_addresses`/`cc_addresses`/`bcc_addresses`, folder resolved from the sender mailbox | shipped (#1253): `MailStore::saveDraft(uuid,to,cc,bcc,subject,body,accountUuid)` adds `cc_addresses`/`bcc_addresses` + account-scoped drafts folder (`mail-store.cpp:1395-1465`); folder catalog is loaded per active mailbox (#1244) so a sender whose folders are not loaded falls back to the active drafts folder (tracked on #1253) | DELTA-M4 |
| Focus outline | 2 px accent outline offset -2 inside main (`css:58-64`) | Basic accent border on focus | covered by #1210 DELTA-4 |

### Insert toolbar, format toolbar, editor

| Property | Reference (file:line) | Native (file:line) | Verdict |
| --- | --- | --- | --- |
| Insert tools | attach files (glyph 23), insert link (18x12), Drive disabled, calendar event disabled, emoji menu (fixed 6), mention menu (`@email ` insert), attach images (17), signature disabled, schedule (21) - order + disabled set (`toolbar:104-183`); buttons 24 px slot radius 4 hover `card-bg-active` (`css:79-95,135-145`) | single attach button glyph 18 (`:186-193`) | GAP-M5 -> #1254 |
| Format tools | style p/h1/h2/h3; sizes 10..48 default 15 checkbox menu; bold/italic/underline/strike `aria-pressed`; colors default + #111111/#ef4444/#f97316/#15803d/#2563eb/#9333ea; separators 1x24 `border-subtle`; alignment 4; outdent/indent; numbered+bulleted; quote; code (`toolbar:185-318`) | not present | GAP-M5 -> #1254 |
| Editor body | contenteditable min-height 126 mt-2, 14/20, plain-text paste, Ctrl+B/I/U, h1 24/h2 20/h3 16 weight 600, blockquote 2 px `border-subtle` inset 12, links accent underline, selection memory (`editor.hook.ts`, `css:185-247`) | plain `TextArea` 14 (`:265-285`) | GAP-M5 -> #1254 |
| Sub-dialogs | link (max-w-md, http/https/mailto allowlist, Cancel/Insert, insert on remembered range); schedule (max-w-sm, DateTimePicker min = next whole minute); discard confirm (Cancel + danger Delete) (`dialogs.ui.tsx:22-168`); send split menu holds Schedule (`ui.tsx:444-475`) | not present | GAP-M5 -> #1254 |

### Attachments

| Property | Reference (file:line) | Native (file:line) | Verdict |
| --- | --- | --- | --- |
| Card | AttachmentCardList gap 8; card height 56 border 0 bg `color-mix(text-primary 5%)`; status file (size+type), queued (`Uploading…`/`Загрузка…`), error (`Choose the file again` + Retry per slot) (`ui.tsx:328-378`, `css:147-156`) | Flow gap 8; card 52 px `card-bg` radius 8 width<=244, glyph+name(elide middle)+displaySize 11+remove 16 (`:194-259`) | DELTA-M6 -> #1255 |
| Draft save with attachments | drafts working copy carries attachments (`props.hook.ts:165-167`) | save refused while attachments present with `Attachments cannot be saved with drafts yet...` notice (`:33-45`) | GAP-M6 -> #1255 |
| Drop target | files insert, plain text typed into body (`ui.tsx:278-286`) | none | GAP-M6 -> #1255 |

### Footer, send phases and draft conflict

| Property | Reference (file:line) | Native (file:line) | Verdict |
| --- | --- | --- | --- |
| Send button | min-height 40, min-width `min(124px, 100%-44)`, send_outline 28, label Send / Send to all (replyAll or >1 to) (`ui.tsx:430-443`, `css:257-264`); phases preparingSend/checkingSend/retrySend disable it except retry (`:58-62,125,432-435`); split chevron 44 px (`css:266-274`) | Send permanently disabled + notice `Sending mail is unavailable in this preview.` (`:288-303`) — client send API not shipped | GAP-M7 -> #1256 (dormant-first per #1243 precedent) |
| Discard footer button | neutral bg `card-bg-active` text `indicator-red`, delete glyph 20, opens discard confirm (`ui.tsx:477-487`, `css:276-285`) | none (closing keeps the draft; delete only from list rows) | GAP-M5 -> #1254 |
| Draft conflict panel | role=status `This draft was edited in another client.` + details server copy (subject + 3-line clamp) + Keep my version / Use the server version (`ui.tsx:400-427`) | flat `draftError` line only (`:313-320`); native token/session guard `saveSession`/`saveSnapshot` (`:22-79`) is a native-only contract with no reference counterpart - keep, no restyle | GAP-M8 -> #1258 |
| Outgoing toasts | Sent / Queued success; failed/retryable error toast with Open outbox action (`notifications.hook.ts:72-115`, `props.hook.ts:51-64`) | none | GAP-M9 -> #1256 |

### Outbox view

| Property | Reference (file:line) | Native (file:line) | Verdict |
| --- | --- | --- | --- |
| Header + filter | p-5 gap-3; h2 sm semibold Outbox + mailbox label + description xs secondary; segment `w-80` grid-2 radius 8 bg `card-bg`, active `card-bg-active` text-primary (`outbox:121-161`) | no outbox surface in native (mail-store has no send/outgoing API) | GAP-M9 -> #1256 |
| Rows | min-h-14 px-1 py-3 border-b `border-subtle`; subject semibold break-words, fallbacks Message {{id}} first-8 / No subject; warning glyph 18 `indicator-yellow` + primary text when retryable/failed; 5 status labels (`outbox:10-16,60-97`) | n/a | GAP-M9 -> #1256 |
| Actions / states | sm outline Retry original send (retryable) / Create draft copy (failed) right-aligned, busy; error row role=alert + Retry; empty/loading status line with Spinner sm (`outbox:82-95,162-191`) | n/a | GAP-M9 -> #1256 |

### Connect dialog and account actions

| Property | Reference (file:line) | Native (file:line) | Verdict |
| --- | --- | --- | --- |
| Connect form | required email/password/imapHost/smtpHost order, INPUT_CLASS full-width rounded-lg `border-subtle`/`bg-elevated` py-2.5 focus ring 2 accent (`connect:11-20,87-100`); Advanced details (auto-open on invalid) = username optional + ports default 993/465 (1..65535) + TLS/STARTTLS Select per protocol in grid-2 gap-3 (`:101-146`); alerts failed/forbidden as `notice-base`; full-width submit Connect/Connecting…, close on created, close button hidden while submitting (`:71-155`) | not present | GAP-M10 -> #1257 |
| Account actions | ghost trigger moreVert 18 `icon-base` px-2 revealed on hover/focus-within/menu-open (`mail-sidebar.css:9-17`); Delete connection danger / Disconnect mailbox; confirm dialog: delete needs exact address typed (button disabled until trimmed match), disable primary; descriptions per `mail.account.deleteConfirm`/`disableConfirm` (`account-actions:44-144`) | not present (closes the #1210 `Account actions` GAP row) | GAP-M10 -> #1257 |

CTest pinning plan (numbers pinned by the fix lanes #1252-#1258; no pins in this docs-only lane):
dialog box 762/700 minus 24 margins (DELTA-M1), chip 32 + avatar 24 (GAP-M4), suggestion list cap 6
(GAP-M4), attachment card 56 (DELTA-M6), outbox row min-height 56 + segment 320 (GAP-M9), connect
ports default 993/465 (GAP-M10), title/mode strings (GAP-M2).

## Reader delta table (#1212, measured at ad280b0)

Reference `packages/web/src/applications/mail/features/reading/` (`mail-reader.ui.tsx`,
`mail-reader.css`, `mail-reader-props.hook.ts`) + `features/actions/mail-actions.ui.tsx`
vs native `packages/native/qml/NativeMailReader.qml`, `NativeMailActions.qml`.
Palette hexes are the ones listed in the #1210 table above.

The reference page feeds the reader a single-message thread
(`mail-reader-props.hook.ts:67-100` builds `messages: [message]` and never sets
`collapsedMessageCount`), so the thread-level UI (subject-row back visibility,
`show/hide messages` disclosure, `mail.reader.empty`) is dormant in the shipped
app and is deliberately NOT ported (see Dormant states below).

### Container and subject

| Property | Reference (file:line) | Native (file:line) | Verdict |
| --- | --- | --- | --- |
| Reader padding | `mail-reader.css:7` `padding: 20px 20px 0`; `@media (max-width:767px)` `padding-inline: 12px` (`:277-280`) | page-level margins on the pane, uniform (`NativeMailPage.qml:415-416` left/right 20 for the list pane; reader uses pane padding, no narrow-width step) | DELTA-1 (no narrow-width step; documented: native single pane never reaches 767 px) |
| Subject | `mail-reader.ui.tsx:321-323` h2 + `mail-reader.css:43-50` font 22/600, line-height 1.18, `overflow-wrap: anywhere`; subject-row `min-height: 33px`, `margin-bottom: 20px`, `gap: 8px` (`:34-41`) | `NativeMailReader.qml:55-64` font 22 DemiBold, Wrap; no row min-height/margin contract | MATCH (font), DELTA-1 (row metrics not pinned) |
| Back button | right side of the subject row, ghost 32x32, chevron-right rotated 180 at 16 px (`mail-reader.ui.tsx:324-336`, `mail-reader.css:52-57`); only rendered when `onBack` set | always top-left above the subject, `NativeIconButton` glyph 20 (`NativeMailReader.qml:34-44`) | DELTA-2 |
| Focus gutter | scroll area margin `-4px` + padding 4 px + `:focus-visible` outline 2 px accent offset -2 (`mail-reader.css:19-32`) | plain ScrollView (`NativeMailReader.qml:6-17`) | DELTA-1 (minor) |

### Author block

| Property | Reference (file:line) | Native (file:line) | Verdict |
| --- | --- | --- | --- |
| Layout | CSS grid `32px minmax(0,1fr) auto`, areas `avatar name . / avatar addresses date`, col-gap 8, row-gap 4, `min-height: 37px` (`mail-reader.css:78-88`) | vertical stack: avatar left + `From:`/`To:`/`Date:` rows, spacing 10/3 (`NativeMailReader.qml:65-105`) | DELTA-3 |
| Avatar | 32 px circle `bg-bg` + `border-border-subtle`, initial at 12 px semibold (`avatar.tsx:8` size sm; `mail-reader.ui.tsx:189-193`) | 32 px circle `accent-soft`, no border, initial 14 px (`NativeMailReader.qml:68-81`) | DELTA-3 |
| Sender name | bold, name falls back to email; email only shown when it differs from name (`mail-reader.ui.tsx:160,198`) | single `From: %1` row (`:89`) | DELTA-3 |
| Recipients | `mail.reader.recipients` `To: {{names}}`/`Кому: {{names}}` joined by `Intl.ListFormat` (comma + "and" / "и") (`:164,201`) | `To: %1` with `", "` join (`:97`) - no localized list join | DELTA-3 |
| Address separator | `span + span::before` middle dot `·` 4 px (`mail-reader.css:110-113`) | n/a single row | DELTA-3 |
| Date | right grid cell, `text-secondary` 14 px, nowrap; `formatDateJoined` = locale `{year numeric, month short, day numeric}` (`datetime.lib.ts:16`); when `sentAt` absent: `mail.reader.recordedAt` `Saved in Workspace: {{date}}`/`Сохранено в Workspace: {{date}}` (`mail-reader.ui.tsx:205-209`) | `Date: %1` full-width row, raw DTO date/time (`:99-103`); no `recordedAt` variant | DELTA-3 |

### Body rendering

| Property | Reference (file:line) | Native (file:line) | Verdict |
| --- | --- | --- | --- |
| Paragraphs | split on blank lines into `<p>` in a grid `gap: 12px`, `white-space: pre-wrap`, `line-height: 1.36` (`mail-reader.ui.tsx:105-145`, `mail-reader.css:129-139`) | one wrapped `Text`, `lineHeight: 1.35` (`NativeMailReader.qml:119-125`) | GAP-6 |
| Inline links | URL scan `readMailMessageBody` -> `<a class=text-accent underline underline-offset-2 target=_blank>` (`mail-reader.ui.tsx:122-128`) | `Text.PlainText`, links inert (`:121`) | GAP-6 |
| Oversized notice | not rendered anywhere in the reference reader (grep at `ad280b0`: no oversized/attachment-load notice) | `mailReaderOversizedNotice` line 112-118 (`#1037`) | DELTA (native-only affordance; keep - the DTO flag is real on our server, documented in `docs/NATIVE_DESKTOP_MAIL_OVERSIZED_NOTICE.md`) |

### Attachments

| Property | Reference (file:line) | Native (file:line) | Verdict |
| --- | --- | --- | --- |
| Collapsible trigger | `<details>` summary: `attach` icon 18 + `mail.reader.attachments` `{{count}} attachment(s)`, `min-height: 32px`, `padding: 4px 8px`, radius 8, `bg-bg-elevated`, chevron after-element 6x6 rotates when open (`mail-reader.ui.tsx:225-254`, `mail-reader.css:145-174`) | always-visible `Attachment: %1` text rows (`NativeMailReader.qml:126-134`) | GAP-3 |
| Attachment cards | `AttachmentCard status=file` with fileName, contentType, `sizeBytes`; unavailable -> `status=error` + `mail.reader.attachmentUnavailable` (`mail-reader.ui.tsx:234-252`) | file name text only, no size/content-type/error state | GAP-3 |
| Download | click -> metadata + authenticated `downloadWorkspaceFile`, content-disposition filename; 403/404 -> unavailable + toast `mail.reader.attachmentUnavailable`, other errors toast `mail.reader.attachmentDownloadFailed`; in-flight abort on message change (`mail-reader-props.hook.ts:112-173`) | no attachment activation in the reader | GAP-3 |
| Fallback name | `mail.reader.attachmentName` `Attachment {{number}}`/`Вложение {{number}}` when the urn has no name (`mail-reader-props.hook.ts:89`) | absent | GAP-3 |

### Response row (per message)

| Property | Reference (file:line) | Native (file:line) | Verdict |
| --- | --- | --- | --- |
| Buttons | footer `reply` / `replyAll` / `forward`, `Button size=lg` neutral `bg-bg-elevated hover:bg-card-bg`, `gap: 10px`, `min-width: 60px`, `padding: 0 15px`, weight 500, reply/forward icon 22 in a 28 px box (`mail-reader.ui.tsx:257-282`, `mail-reader.css:186-210`) | reply/forward action-bar buttons disabled with notice `Reply and forward are unavailable.` (`NativeMailActions.qml:47-48,85`) | GAP-4 |
| Reply-all gate | hidden unless `canReplyAll` (`cc.length > 0 || to.length > 1`) (`mail-reader.ui.tsx:167,260`, `mail-reader-props.hook.ts:65-78`) | no replyAll anywhere | GAP-4 |
| Quote from selection | non-empty in-body selection is quoted; else full body (`mail-reader.ui.tsx:169-184`, `mail-reader-props.hook.ts:106-111`) | no compose-response wiring | GAP-4 |

### Calendar invitation card (dormant until backend; contract for #1243)

The reader renders an `InvitationCard` above the body whenever
`message.invitation` is set (`mail-reader.ui.tsx:212-218`). The shipped page hook
never supplies the field (`mail-reader-props.hook.ts:66-103` maps sender/recipients/
body/attachments only) and never passes `onOpenCalendar`/`onRsvp`, so the card is
dormant in the shipped desktop app exactly like the thread-level surfaces above;
the full reference measurements are recorded here because the backend DTO is the
only thing missing - when invitations land, this table is the port contract and
#1243 carries the acceptance story.

| Property | Reference (file:line) | Native (file:line) | Verdict |
| --- | --- | --- | --- |
| DTO contract | `MailReaderInvitation { id, title, dateLabel, location?, response?, pendingResponse? }`, `MailReaderRsvp = accepted\|declined` (`mail-reader.types.ts:20-30`); card renders only when `invitation` is set (`mail-reader.ui.tsx:212`) | no invitation concept anywhere in native mail (`packages/native/qml/NativeMailReader.qml` has no branch; repo grep for `invitation` hits only `NativeCalendarMeetingDialog.qml:219`) | GAP-9 -> #1243 |
| Card container | grid `gap: 20px`, `padding: 18px` (12 px under 767 px), `border: 1px` `color-mix(in srgb, --color-text-primary 10%, transparent)`, radius 8, background `color-mix(in srgb, --color-text-primary 5%, --color-bg)`, `overflow-wrap: anywhere` (`mail-reader.css:229-238`, `:296-299`) | absent | GAP-9 -> #1243 |
| Heading | `h3` flex gap 4: `calendar` icon 24 `text-accent` + `invitation.title`, font 16/600 line-height 1.25 (`mail-reader.ui.tsx:45-48`, `mail-reader.css:240-248`) | absent | GAP-9 -> #1243 |
| Detail lines | grid gap 8, `--color-text-secondary`, line-height 1.22: `dateLabel` line, optional `location` line (`mail-reader.ui.tsx:49-52`, `mail-reader.css:250-259`) | absent | GAP-9 -> #1243 |
| Open in Calendar | ghost Button `justify-self: start`, gap 4, `min-height: 17px`, `height: auto`, `padding: 0`, text key `mail.reader.openCalendar` `Open in Calendar`/`Открыть в календаре` + decorative `↗`; disabled without `onOpenCalendar` (`mail-reader.ui.tsx:53-60`, `mail-reader.css:261-269`) | absent | GAP-9 -> #1243 |
| RSVP row | flex wrap gap 8 (`mail-reader.css:271-275`), two `Button size=lg appearance=outline`: Accept variant `primary` when `response=accepted` else `neutral`; Decline `danger` when `response=declined` else `neutral`; `aria-pressed` mirrors current response; both disabled while `pendingResponse` set, per-button `loading` on its own pending value (`mail-reader.ui.tsx:62-87`) | absent | GAP-9 -> #1243 |
| Result announcement | `sr-only role=status` announces `mail.reader.accepted` `Accepted`/`Принято` / `mail.reader.declined` `Declined`/`Отклонено` once a response exists; keys `mail.reader.accept` `Accept`/`Принять`, `mail.reader.decline` `Decline`/`Отклонить` (`mail-reader.ui.tsx:88-91`, `i18n/locales/{en,ru}.json` `mail.reader`) | absent | GAP-9 -> #1243 |

### Reader action bar

| Property | Reference (file:line) | Native (file:line) | Verdict |
| --- | --- | --- | --- |
| Action set | `enabledActions = flagActions + reader.commands` (server-driven; incl. archive/reportSpam/react/reply) rendered from `MailActions` (`mail-action-props.hook.tsx:202-210`) | fixed set mark/delete(-restore)/star/move + disabled reply/forward (`NativeMailActions.qml:24-52`) | GAP-7 |
| Button geometry | ghost 40x40 (`size-10`), `bg-bg-elevated hover:bg-card-bg-active`, icons: archive 28, mail_activity 28, report 28, delete 18 (danger tone), star_outline 24, reply 22, react 21, forward 22 (`mail-actions.ui.tsx:44-107`) | 20 px glyphs, radius 8 `card-bg` bg (`NativeMailActions.qml:93-111`) | GAP-7 |
| Read toggle dot | unread targets show `size-2` dot `bg-sidebar-unread` on the toggleRead icon (`mail-actions.ui.tsx:97-101`) | label swap only | GAP-7 |
| Move | 40x40 ghost `folder_open` 24 -> DropdownMenu of folders (`mail-actions.ui.tsx:120-144`) | `NativeSelect` combo (max-width 200) (`NativeMailActions.qml:54-68`) | GAP-7 |
| Delete forever | shown only when `deleteForever` enabled; opens `AppDialog` confirm `mail.actions.deleteConfirm`/`deleteSelectedConfirm` + `common.cancel`/`mail.actions.deleteForever` (`mail-actions.ui.tsx:119,154-181`) | native delete = move to trash, no permanent-delete path or confirm dialog | GAP-7 |
| Pending line | `mail.actions.pending` `Applying changes…`/`Применяем изменения…` while a batch runs (`mail-actions.ui.tsx:146-150`) | `mailReaderActionError` line only (`NativeMailActions.qml:70-79`) | GAP-7 |

### Dormant states (component-level, not in shipped flow)

`mail.reader.empty` `No messages in this conversation`/`В этой цепочке нет писем`
and the `show/hide hidden messages ({{count}})` pill (28 px radius-full, chevron 16
secondary, `mail-reader.css:217-227`) exist in the reader component but the page hook
always supplies exactly one message and no `collapsedMessageCount`
(`mail-reader-props.hook.ts:67-100`), so neither renders in the shipped desktop app.
Verdict: NOT_APPLICABLE until the backend delivers multi-message threads; contract
recorded here so a future thread-aware DTO re-checks this section. The calendar
invitation card is the same dormant class (backend DTO payload missing, not a port
gap) but carries its own measured contract above and follow-up #1243.

### CTest pinning plan (pinned by the fix lanes, same precedent as #1210)

- Author grid `32px minmax(0,1fr) auto`, row min-height 37 (DELTA-3 / #1 header lane).
- Attachments trigger min-height 32, radius 8, padding 4x8 (GAP-3).
- Response buttons min-width 60, gap 10, padding 0 15 (GAP-4).
- Action buttons 40x40 with per-icon sizes from `mail-actions.ui.tsx:44-55` (GAP-7).
- Subject 22/DemiBold + body lineHeight 1.35 already hold (MATCH rows) - pin so
  later lanes cannot regress them.
- Calendar invitation card pins (container 18/20, heading 16/600, RSVP outline
  buttons) are deferred to #1243 - blocked-on-backend until the DTO carries
  `invitation`; the table above is the pin source.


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