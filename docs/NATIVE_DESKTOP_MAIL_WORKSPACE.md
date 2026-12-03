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
