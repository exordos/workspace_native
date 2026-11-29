# Mail: oversized-message attachments notice (#1037)

Status: implemented on this branch. Reference: no reference-app oracle exists for
this surface - the reference desktop app renders mail as a sandboxed
`EmbedFrame` webview (`workspace_ui` `packages/web/src/pages/mail/mail-page.ui.tsx`)
and never calls the Workspace mail REST API. Per the design rule, brand-new
functionality driven by a new backend field may be designed natively; this notice
follows the existing mail notice/label styling (same `ReaderLine` muted text as
the action notice), no restyle of existing mail UI.

## Backend contract (substitute oracle)

`workspace_backend` `docs/en/mail_api.md` at tip `1ff958b` (PR #345, 2026-11-29):
when the provider reports a message larger than 16 MiB, Workspace imports the
headers plus the supported text and HTML sections and exposes
`attachments_not_loaded: true` on the message DTO and on its realtime snapshot.
An absent field (older events, normal imports) means `false`. The field is
read-only. The contract states: "Clients can display an attachment notice from
this read-only field."

## Data flow

- `packages/native/src/mail-store.cpp` `workspaceMessage()` parses the flag onto
  the row as `attachmentsNotLoaded` (absent means false).
- Realtime mail events refresh the workspace page through the same parse path,
  so a refreshed DTO re-derives the flag; the notice can never stick on a row
  whose latest server state dropped the flag.
- Preview/sample mailbox paths (older servers) never fabricate the flag: the
  sample DTOs carry no `attachments_not_loaded` key, so they render the normal
  state.

## Placement decision: message-level, not row-level

The notice was placed in the reader (`NativeMailReader.qml`, new `ReaderLine`
with objectName `mailReaderOversizedNotice`, between the header separator and
the body) instead of the list row:

1. The flag describes the opened message's content completeness. The list row
   already packs sender, subject, snippet, time and unread marker; a status
   badge there competes with the unread marker for the row's corner slot.
2. The body is where attachments would have been; a note directly above the body
   explains the missing content at the point where the user looks for it.
3. Rejected alternative: row-level icon - no reference design exists to copy
   (webview oracle gap), and an undesigned icon in the densest row of the app
   would violate the "never restyle existing features" rule at higher cost than
   a muted one-line notice inside the reader.

## Wording (both locales)

- en: `Attachments were not loaded for this oversized message.`
- ru: `Вложения не были загружены для этого слишком большого письма.`

The strings live in `NativeMailReader`'s translation context; the Russian entry
is in `packages/native/translations/workspace_ru.ts` (catalog guard
`native-native-locale`).

## States

- flag true: notice visible under the header, above the body, light + dark.
- flag absent / false: no notice, layout identical to before this change.
- refresh while open: notice follows the freshest DTO.

## Acceptance

CTest group `native-native-mail` (binary `native-mail-test`), case
`oversizedMessageNoticeTracksBackendFlag` (data rows `en`, `ru`): a workspace
DTO with `attachments_not_loaded: true` surfaces the flag on the row and the
reader paints the exact localized notice; a DTO without the flag paints none;
a refresh that drops the flag clears the notice.
