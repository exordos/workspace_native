# Mail compose: attachment upload states and draft-with-attachments save

Design doc for issue #1255 (Part of #1254, follow-up to #1213, delta row GAP-M6 in
`docs/NATIVE_DESKTOP_MAIL_WORKSPACE.md`).

## Reference contract

Measured from `workspace_ui` at sha `ad280b0294f45616babb7bfd1e32a0fc144e1179`:

- Drop target (`features/compose/mail-compose.ui.tsx:274-286`): a drop on the
  compose body adds files when the payload carries files; otherwise a
  `text/plain` payload is inserted into the editor as text.
- Attachment list (`mail-compose.ui.tsx:328-378`, `mail-compose.css:147-156`):
  `flex-wrap` with `gap: 8px`; every card is `height: 56px; border: 0` on top of
  the shared attachment-card surface (background `color-mix(text-primary 5%)`).
- Card states (`mail-compose.ui.tsx:334-376`):
  - `file` - resolved attachment: name plus the size and contentType line;
  - `queued` - upload in flight: detail text `mail.compose.attachmentUploading`
    ("Uploading..." / "Загрузка...");
  - `error` - upload failed: when the File handle is gone (page re-load path)
    the card shows `mail.compose.reselectAttachment` ("Choose the file again" /
    "Выберите файл заново") and Retry re-picks the file for that slot
    (replacementId flow, `mail-compose.ui.tsx:302-308`); when the handle is
    still present Retry re-runs the upload (`workingCopy.retryAttachment`,
    `mail-drafts.model.ts:676-680`).
- Upload mechanics (`mail-drafts.model.ts:552-583`,
  `shared/api/messenger-files.api.ts:94-99`): adding a file starts the upload
  immediately through `POST /files/` (multipart `file` +
  `acl={"mode":"owner"}`); the returned `uuid` becomes `urn:file:<uuid>` on the
  draft attachment entry. A draft save/send is gated on every attachment having
  a resolved urn (`mail-draft-sync.lib.ts:131`).
- Draft wire shape (`mail-draft-sync.lib.ts:109,153`): the save body carries
  `attachment_urns: ["urn:file:<uuid>", ...]`; reopening a draft reads
  `message.attachment_urns` back (entries fall back to the urn as display name
  when no richer metadata is cached).

## Native design

- Transport: reuse the authenticated multipart transport in `ApiClient`
  (`startFileUpload` family, `src/api-client.h:75-97`) with the `/files/`
  collection and `acl {"mode":"owner"}`, mirroring the reference form fields.
- `MailStore` (`src/mail-store.{h,cpp}`): a compose attachment is a slot
  `{id, name, size, type, path, state(uploading|ready|error), urn, retryable}`.
  Adding files starts the upload per slot immediately; the reply publishes the
  urn on success (name/size kept from the local row) and an error state
  otherwise. `saveDraft` gains the urn list: it refuses while any slot is
  uploading or missing its urn (same gate as `mail-draft-sync.lib.ts:131`),
  sends `attachment_urns` in the create/edit request, and the QML refusal
  notice ("Attachments cannot be saved with drafts yet...") is removed. The
  draft-open path reads `attachment_urns` from the server row back into slots
  as ready cards (urn-name fallback like the reference).
- QML (`qml/NativeMailComposeDialog.qml`): replace the 52 px chips with the
  56 px reference card (border 0, surface `color-mix` equivalent from the
  palette), one per slot: name, displaySize + contentType line, remove button,
  `Uploading...` detail while uploading, error card exposing Retry. Retry on a
  slot with a readable file re-uploads; a slot whose file handle is gone opens
  the system file dialog for that slot only (standard-component reuse: the
  existing native `FileDialog`, the slot is kept in place - reference
  replacementId flow). Drop handling follows the reference rule: files drop to
  the attachment slots, plain text drops to the editor.
- i18n: new `tr()` strings ("Uploading...", "Choose the file again", error
  notice) must be added to `packages/native/translations/workspace_ru.ts`
  (guard: `native-native-locale`; after any lupdate merge strip
  `type="vanished"` per the catalog rule).
- Deviations: none planned; the current native 52 px chip grows to the
  reference 56 px card as part of this change.

## Acceptance (mirrors the issue)

`native-mail` window cases pin: (1) card height 56; (2) an uploading card shows
the `Uploading...` detail (mock `POST /files/` held with `Response.defer`);
(3) an error card exposes Retry that re-arms the same slot (mock 500, then
retry succeeds on the same slot index); (4) a draft saved with an attachment
re-opens showing that attachment (mock echoes `attachment_urns`); (5) the
saveDraft refusal notice is gone. Window cases are added inside
`NativeWindowTest` and registered through `gen-test-buckets.py`.

Landing note (#1358): the window cases landed in the `native-mail` GUI group
(`native-mail-test`), which already hosts every compose-dialog window case and
runs headless without a bucket layout; no `NativeWindowTest` additions were
needed and none were made.
