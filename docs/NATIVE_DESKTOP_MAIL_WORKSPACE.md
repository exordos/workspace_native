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
