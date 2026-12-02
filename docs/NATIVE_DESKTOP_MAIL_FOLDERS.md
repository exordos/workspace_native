# Native Mail folders, messages and previews

The desktop Mail section reads the active account's folders and messages. It
opens the Inbox when available and retains the selected folder across refreshes.
The reader displays a local-time date, recipients, plain text and file references.

## Workspace Mail API

The client displays Workspace folders from the selected project. Messages must
also match the selected folder and its linked account. The server can omit
`external_account_uuid` for a local row because the JSON serializer skips null
values. Rows with unusable UUIDs are skipped before
deduplication. Selecting a folder uses the IDs from the loaded mailbox.

The client requests `/api/workspace/v1/mail/folders/` and
`/api/workspace/v1/mail/messages/` through the authenticated session. It follows
`X-Pagination-Marker` using `page_marker` and filters messages by the selected
`folder_uuid`. A repeated marker or authorization error produces a retryable error.
An empty folder collection produces an empty mailbox. A real response from the
folders endpoint keeps all message requests on the Workspace API.

The reader prefers text body parts. For HTML-only messages it converts the body
to plain text locally with resource loading disabled. File URNs are shown as
plain-text references. In a live mailbox, the reader can mark messages read or
unread, change their star, move them to another folder of the same external
account, and move them to or restore them from Trash. The controls wait for
the server response and refresh the mailbox. A rejected operation leaves the
message in place and displays its error. The preview keeps the actions
disabled. Draft actions use the deployed draft collection when a connected
mailbox is available.

## Desktop design

The desktop Mail frames are linked from [issue #851](https://github.com/exordos/workspace_native/issues/851).
The mailbox frame [18705:46468](https://www.figma.com/design/Q3BtN9qwfQV8rAsyBAgCy1/Exordos-Core?node-id=18705-46468)
places a scrollable folder rail next to one content pane. The pane presents
the current folder, all/unread filters, local search and compact message rows.
Live messages with timestamps show local dates and times. The rail groups
folders by connected account and uses the address or label available through
the existing connected-account catalog. Folder names and counts come from
the active mailbox. The sidebar, highlighting and badges use the selected
Workspace palette.

[18687:31139](https://www.figma.com/design/Q3BtN9qwfQV8rAsyBAgCy1/Exordos-Core?node-id=18687-31139)
shows the list in selection mode. Native Mail selects one message at a time
and uses the existing message actions. Search and the unread filter apply
to the loaded folder rows. The partial-list notice remains visible when
pagination reaches the page limit.

In [18687:30325](https://www.figma.com/design/Q3BtN9qwfQV8rAsyBAgCy1/Exordos-Core?node-id=18687-30325),
the reader fills the same pane. Back returns to the list and keeps its
folder and filters. The reader keeps the native plain-text body and supported
message actions. Conversation summaries, calendar invitations and RSVP
depend on message data and operations beyond the current reader contract.

The compose dialog follows
[18687:30635](https://www.figma.com/design/Q3BtN9qwfQV8rAsyBAgCy1/Exordos-Core?node-id=18687-30635)
with a centered editor, compact recipient and subject fields, attachment
cards, and the send control in the footer. The current composer supports
plain-text drafts and local attachment metadata. It shows the reason for
disabled sending. Draft save uses the existing draft endpoint and rejects
attachments it cannot persist. Closing the composer or switching accounts
retires the local input.

## Native design

- C++ `MailStore` (`packages/native/src/mail-store.{h,cpp}`), exposed through
  the existing `controller.mail` property: `folders` (list of
  `{id, title, unread}`), `folderId`, `messages` (list of
  `{uuid, sender, subject, snippet, time, unread}`), `state`
  (`loading|ready|error`), `refresh()` and `selectFolder(id)`. The older preview adapter issues
  `GET /mail/folders` and `GET /mail/messages?folder=<id>` through the
  session `ApiClient` (token renewal Cancel; unauthenticated callers never see
  the page because the rail entry only exists inside a session).
- The store retires its folder list, rows, selection and pending requests
  when the account, server or project changes. It keeps loaded rows on
  same-owner credential renewal. The active Mail route fetches for its new owner.
- The `sectionMailButton` in the desktop shell opens `NativeMailPage.qml`.
  It loads Mail and connected-account labels lazily. Opening an entry shows
  `NativeMailReader.qml` with the subject, sender, optional recipients, date
  and plain-text body. Older summaries use their supplied time and show
  when the body is unavailable. Long headers wrap and the pane scrolls
  vertically. Changing folders clears the selected message.
- States: `loading` (spinner rows), `ready`, `empty` folder state per folder,
  `error` with a retry control re-invoking `refresh()`. A deployment that does
  not serve the endpoints (HTTP 404 on the Workspace collection endpoints falls
  back to the preview calls; HTTP 404, or HTTP 501 - the live deployment
  answers 501 for `/mail/*` until the feature ships, #995; the live mail API is
  #852) falls back to the sample mailbox compiled into the client and reaches
  `ready`: opening Mail in a production build shows the promised folders
  instead of a dead error screen (fix round, exordy finding 4712325987). Real
  transport and server failures (anything but 404/501) keep the `error` + retry
  path. Sample mode is armed solely by the folders response: if
  `/mail/folders` answered `200`, a `404` or `501` on `/mail/messages` stays
  `error` with an empty list, so sample rows can never be listed under
  server-provided folders (exordy finding 4712650373).
- Mail identifies built-in folders, unread counts and messages with a persistent
  localized notice below the header. If only the folders come from the sample,
  the notice identifies only the folder data as examples.
- All server-supplied strings (folder title, message rows, reader headers and body) render with `textFormat: Text.PlainText`, so HTML-shaped
  content can never be interpreted as rich text or request remote images
  (exordy finding 4712325992).
- Fixtures: window tests answer the two endpoints from a deterministic mock
  scenario (six folders, Inbox unread 12 matching the placeholder, three
  inbox messages matching the placeholder senders/subjects/snippets, one
  empty folder, one error folder). The compiled-in sample mailbox mirrors the
  window-test fixtures so both paths render the same contract.

## Verification

- `native-native-mail` exercises the Mail store and Qt Quick components with
  deterministic Workspace API and preview fixtures. Coverage includes folder
  groups, timestamps, unread filtering, message navigation, retry states and
  draft operations.
- The window cases `mailSectionOpensMailboxMatchesReferenceContract`,
  `mailWindowColumnsAndControlsAreWitnessed` and
  `mailRetryButtonRecoversFromServerError` open Mail from the desktop shell
  and drive the list, selection, reader and composer. The first case covers
  both languages, both themes, and a 1024 × 768 window. Set
  `CASSI_NATIVE_TEST_MAIL_SCREENSHOTS` to an existing directory to capture
  the four Mail states while running it.

Mailbox events use the shared Workspace cursor. The open mailbox refreshes
from the service after a change or reconnect. A hidden mailbox refreshes
when it is next opened. A surviving message stays selected, and a deleted
message closes its reader. These collection refreshes leave the local
compose draft intact.
