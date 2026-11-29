# Mail: partial message list at the pagination page cap (#1036)

Status: implemented on this branch. Reference: no reference-app oracle exists
for this surface - the reference desktop app renders mail as a sandboxed
`EmbedFrame` webview (`workspace_ui` `packages/web/src/pages/mail/mail-page.ui.tsx`)
and never calls the Workspace mail REST API itself. Per the design rule, this
brand-new mitigation is designed natively; it follows the existing mail
muted-text styling (same size/color family as the empty-state label), no
restyle of existing mail UI. Figma: token unavailable on this host at the time
of writing - the reference-code styling is the oracle (same note as
`NATIVE_DESKTOP_MAIL_OVERSIZED_NOTICE.md`).

## Problem

`MailStore::loadWorkspacePage` accumulated pagination pages and flipped the
whole mail state to `error` once `markers.size() >= 500`
(500 pages x `page_limit=100` = 50,000 rows) - so a mailbox above that
threshold showed nothing. The shipped backend list schema has no server-side
folder filter (`docs/en/mail_api.md` 3.4.0; folder-filtered queries are
rejected with `ValidationFilterIncompatibleError`), so the client must
traverse the collection and cannot page around the cap. Backend twin
`workspace_backend` #346 requests a folder filter; the issue body sanctions a
client-side mitigation in the meantime: show a partial result with an
explicit notice instead of a hard error.

## Decision

Stop-and-keep-partial:

- The page budget becomes an internal cap (`m_pageCap`, default 500) with a
  `setPageCapForTest(int)` seam so the corridor is testable without a 50k
  mailbox. Hitting the cap is no longer a hard error: pagination stops, the
  rows already fetched for the current collection are kept, and the state
  proceeds to `ready`.
- The marker-cycle corruption guard (a repeated `page_marker`) stays a hard
  error - that shape means server-side pagination corruption, not a large
  mailbox.
- New store flag `listTruncated` (Q_PROPERTY, `mailChanged` NOTIFY like every
  other mail property): true only when the *messages* traversal stopped at
  the budget. It resets at the start of every load cycle (`refresh`,
  `loadMessages`, `reset`) and whenever the error path clears the rows.
- Folder traversal keeps the pre-existing hard error at the budget. A capped
  folder traversal would otherwise present an incomplete folder set as
  complete (later folders silently missing from the sidebar and move
  targets), and the banner describes the message list only, so it cannot
  cover that case. >500 folders is not the issue's scenario.

## UI contract

`NativeMailPage.qml`: an inline notice `mailListTruncatedNotice` above the
message rows inside `mailMessageList`, visible when
`state === "ready" && mail.listTruncated`. Text `qsTr("Not all messages were
loaded for this folder.")`, 12 px muted (`page.mutedColor`), word-wrapped,
matching the empty-state label styling (`NATIVE_DESKTOP_SCREENS.md` mail
muted 12-13 px family). ru catalog entry added in
`packages/native/translations/workspace_ru.ts` ("Загружены не все сообщения
этой папки.").

The empty-folder claim `mailEmptyState` is additionally gated on
`!mail.listTruncated`: rows are filtered after pagination, so a truncated
traversal can legitimately end with zero visible rows and asserting "no
messages in this folder" there would be a lie.

## Acceptance (all in `native-mail-test`)

- `pageCapStopsWithPartialMessages`: with cap 2, state `ready`, the 2 fetched
  rows visible, `listTruncated` true, and page three never requested.
- `pageCapNotHitKeepsListUntruncated`: a load that completes inside the
  budget leaves the flag false.
- `qmlPageShowsPartialNoticeAtPageCap`: the page renders the rows + notice at
  the cap, and a later complete reload hides the notice.
- `pageCapKeepsFolderTraversalHardError`: a folder traversal that hits the cap
  ends in state `error` with no folders kept, and `listTruncated` stays false.
- `qmlPageHidesEmptyClaimWhenTruncated`: with the cap hit and every fetched
  row filtered out (foreign folder), the page shows the truncation notice and
  never the empty-folder claim.
