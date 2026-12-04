# Mail reader attachment chips (issue #1241, GAP-3 of #1212)

Design doc for the first code commit of issue #1241 ("Mail reader: attachment
chips with authenticated download and unavailable state"). Follow-up to
#1212 / part of #1208; the gap rows this doc closes are GAP-3 in
`docs/NATIVE_DESKTOP_MAIL_WORKSPACE.md`.

## Reference oracle

Reference revision `ad280b0294f45616babb7bfd1e32a0fc144e1179` (workspace_ui).
Figma access on this host returns HTTP 403 (known since 0.6x cycles), so the
reference source code is the design oracle for this surface, per the standing
rule.

### Collapsible trigger (`mail-reader.ui.tsx:224-255`, `mail-reader.css:143-184`)

- `<details>`/`<summary>` semantics: the files list is collapsed until the
  trigger is activated.
- Trigger row: `attach` icon at 18 px + count label `mail.reader.attachments`
  (en: "{{count}} attachment" / "{{count}} attachments"; ru: 1 "вложение",
  2-4 "вложения", 5+ "вложений"), `display: inline-flex`, `gap: 6px`,
  `min-height: 32px`, `padding: 4px 8px`, `border-radius: 8px`,
  background `bg-elevated` (native `NativeTheme.qml`: light `#ffffff`,
  dark `#333333`), hover switches to `card-bg` (light `#f5f5f5`,
  dark `#373737`).
- Chevron: 6x6 px border-right/bottom 1 px `currentColor`, rotated 45 deg
  closed (points down-right) and 225 deg open; margins `2px 3px` inline.
- Focus: `outline: 2px solid accent; outline-offset: 2px` -> native uses the
  palette `accent` `#ff8438` (orange-warm) as the visual-focus ring.
- Files list block: `margin-top: 8px`, `padding: 3px`.

### Attachment cards (`shared/ui/attachment-card/attachment-card.ui.tsx`, `shared/lib/attachment-card-meta.lib.ts`)

- Card frame: `height: 58px`, `width: 240px` (`w-60`), `max-width: 100%`,
  `border-radius: 8px` (`rounded-lg`), border `border-subtle`
  (native orange-warm: light `#d9d9d9`, dark `#3f3f45`),
  background `composer-outer` (light `#ffffff`, dark `#333333`),
  `padding: 8px`, preview/details gap 12 px.
- Preview tile: 40x40 `rounded-lg` on `bg-bg` (native `bg`: light `#e6e6e6`,
  dark `#1b1b1d`) carrying the 18 px `files`/`images`/`videos` glyph in
  `text-muted`; the media kind resolves from the name extension and the
  content type (`resolveAttachmentMediaKind`, attachment-card-meta.lib.ts:45-61).
- Name line: 12 px / 14 px line height, medium weight, truncated (elide).
- Details line: 12 px / 15 px, `text-muted` (dark `#707070`), content is
  `formatLabel · sizeLabel` (` · ` separator is `aria-hidden`).
  `formatLabel` is the uppercased name extension (max 4 chars), else the
  `FORMAT_BY_CONTENT_TYPE` map (PDF/ZIP/DOC/...), else `FILE`
  (`getAttachmentExtensionLabel`, attachment-card-meta.lib.ts:62-66); the raw
  content type is NEVER shown. Size label omitted when `sizeBytes` is absent
  (`AttachmentMetadataText`, attachment-card.ui.tsx:87-102).
  Deviation: native formats the size with `QLocale::formattedDataSize`
  (localised, the shipped compose-card precedent and the
  `native-mail` compose test pin) instead of the reference's raw
  `formatAttachmentSize` strings (`2 KB`, `1.5 MB`).
- Unavailable card: `status="error"` -> `border-radius: 12px`
  (`rounded-xl`), border `danger` (`#d92d20`), same `composer-outer`
  background, the details line is the message
  `mail.reader.attachmentUnavailable` (en "Attachment unavailable",
  ru "Вложение недоступно") in `text-danger`
  (`AttachmentErrorCard`, attachment-card.ui.tsx:170-196); the preview tile
  keeps `bg-bg` and shows the 18 px upload-error glyph.
- Name fallback: when the urn carries no `name` parameter the row is labelled
  `mail.reader.attachmentName` ("Attachment {{number}}" / "Вложение {{number}}",
  1-based index of the urn WITHIN the `attachment_urns` array, dropped urns
  included - the reference numbers by the `flatMap` index)
  (`mail-reader-props.hook.ts:83-97`).
- Card list layout: ONE non-wrapping row, `gap: 10px`, horizontally scrollable
  when it overflows (`AttachmentCardList`, attachment-card.ui.tsx:412-424),
  `margin-top: 8px; padding: 3px` (`mail-reader.css:176-180`).

### Download flow (`mail-reader-props.hook.ts:112-173`)

- Click on a file card (per attachment):
  1. Dedup: ignore the click while a download for the same file uuid is in
     flight.
  2. `GET /files/{uuid}` metadata, then `GET /files/{uuid}/actions/download`
     through the authenticated transport; the saved name is derived as
     content-disposition filename > metadata `name` > urn `name` fallback.
  3. Success: the reference hands the blob to the browser download manager,
     i.e. it lands in the user's default download directory without a dialog.
  4. Failure `403`/`404`: the attachment is marked unavailable for the opened
     message (union with the previously unavailable set), the card flips to
     the error variant, error toast `mail.reader.attachmentUnavailable`.
     Other failures: error toast `mail.reader.attachmentDownloadFailed`
     ("Couldn't download the attachment. Try again." /
     "Не удалось скачать вложение. Попробуйте ещё раз.") and the card stays
     clickable.
  5. Abort: in-flight downloads are cancelled when the opened message changes
     (`isCurrent()` guard fails on message change).

### Native data source

- The reader message DTO (`packages/native/src/mail-store.cpp:118-133`)
  currently flattens `attachment_urns` to bare `"urn:file:{uuid}"` strings and
  the reader renders plain `Attachment: <urn>` lines (`NativeMailReader.qml:126-134`).
- The urn query carries the card payload (reference
  `workspace-message-file-reference.lib.ts:66-110`): `name`, `content_type`,
  `size` parameters; urn shape `urn:(image|video|file):<uuid>[?<params>]`.

## Native design

- **DTO (`mail-store.cpp`)**: parse each attachment urn (uuid plus the
  `name`/`content_type`/`size` parameters) into a QVariantMap
  `{urn, fileUuid, fileName, contentType, fallbackNumber, sizeBytes, displaySize}`.
  `urn:file|image|video` all produce a row (reference
  `parseWorkspaceFileUrn` accepts all three); `fileName` is the raw urn `name`
  (empty when absent) and `fallbackNumber` is the urn's 1-based position in
  `attachment_urns`, so the QML label fallback `Attachment <n>` reproduces the
  reference `flatMap` numbering including dropped urns. `displaySize` is
  `QLocale().formattedDataSize(sizeBytes)` (empty when size is absent, the
  recorded deviation above). Rows without a parseable urn stay dropped, as
  today.
- **Reader UI (`NativeMailReader.qml`)**: replace the Repeater of text lines
  with a `Column`:
  - `mailReaderAttachmentsTrigger`: flat `Button` (Qt Quick Controls Basic,
    reused rather than hand-rolled so hover/pressed/visual-focus states and
    keyboard activation come from the control) with the reference geometry
    above (min-height 32, radius 8, padding 4x8, icon 18). The chevron is the
    bundled `chevron-down` glyph rotated -45 deg closed / 135 deg open, which
    points down-right / up-left exactly like the reference border glyph at
    45/225 deg. Label = the house plural
    `count === 1 ? qsTr("%n attachment") : qsTr("%n attachments")`
    (Main.qml:453 pattern).
  - `mailReaderAttachmentFiles`: `Flickable` (the reference row scrolls
    horizontally) visible only when the trigger is open; the cards form one
    `Row` with spacing 10 and the Repeater populates only while open (Qt 6.10
    leaves delegates incubated under a hidden ancestor unplaced).
  - `mailReaderAttachmentCard-<i>` delegate: `Button`, 240x58 (width clamped
    against the Flickable, never the Row's implicit width - that circularity
    freezes cards at 0 px), 40x40 `bg` icon tile + name line +
    `formatLabel · displaySize` line (metadata ported in `NativeMailReader.qml`
    helpers); when the controller reports the attachment unavailable the
    delegate repaints the error variant (radius 12, danger border, danger
    message line) and is disabled. Clicking a normal card emits
    `attachmentDownloadRequested(messageUuid, attachment)`.
- **Store (`mail-store.cpp/.h`)** (placement deviation from this doc's first
  draft, recorded during implementation): the flow lives on `MailStore`, not
  `NativeController`, because the mailbox owns `selectedMessageUuid` (the
  abort trigger) and the reader page is already bound to `mail`.
  `Q_INVOKABLE void downloadAttachment(const QString &messageUuid, const QVariantMap &attachment)`
  reuses `FileClient::downloadBytes` (same authenticated metadata+download
  transport as chat media, memory-capped). A per-message in-flight ledger keyed
  by file uuid dedups clicks; opening a different mail message cancels all
  in-flight mail attachment operations (reference abort semantics). On success
  the bytes are written to `QStandardPaths::writableLocation(DownloadLocation)`
  with the derived filename (content-disposition > metadata name > urn name >
  `Attachment <n>`, sanitized to a safe basename with the browser's
  `name (1).ext` collision renaming); this is the native equivalent of the
  reference's browser download-to-default-directory behaviour (no dialog - the
  reference has no "Save as" step, so no QFileDialog is involved and there is no
  standard-component deviation).
  Failures `403`/`404` append the uuid to a per-message unavailable set exposed
  through `Q_INVOKABLE QStringList unavailableAttachmentUuids(messageUuid)`
  with `attachmentStatesChanged`; the reader shows the error toast
  `Attachment unavailable`. Other failures surface the toast
  `Couldn't download the attachment. Try again.` (via
  `attachmentDownloadFinished(messageUuid, success, failureKind)`) without
  marking the attachment.
- **i18n**: new user-visible strings
  (`%n attachment(s)`, `Attachment %1`, `Attachment unavailable`,
  `Couldn't download the attachment. Try again.`) are added to
  `packages/native/translations/workspace_ru.ts` with the reference ru texts
  and plural forms, keeping the catalog guard green.
- **Test seam**: `mailAttachmentSavePathForTest` (QString, no NOTIFY
  consumers): reading records the final destination of the last completed
  download so window cases can pin the derived filename; writing a directory
  redirects where later downloads land (QStandardPaths caches special
  locations per process, so an in-test env override cannot work).

## Acceptance -> tests (`native-mail` group)

| Acceptance item | Test |
| --- | --- |
| 32 px trigger with plural count, collapsed by default, toggles open | `mailReaderAttachmentTriggerCollapsesFilesList` |
| card shows name + content type + human size; fallback name `Attachment N` | `mailReaderAttachmentCardsShowNameTypeSize` |
| click downloads metadata+file and saves under the server filename | `mailReaderAttachmentClickSavesWithServerFilename` |
| 403 marks the card unavailable with the reference text; other attachments survive | `mailReaderAttachmentUnavailableSurvivesRow` |
| 500 shows the retry toast and keeps the card clickable | `mailReaderAttachmentDownloadFailureKeepsCard` |
| opening another message cancels in-flight downloads | `mailReaderAttachmentChangeCancelsInFlightDownload` |

Trigger geometry (min-height 32, radius 8) and the card size (58 px height)
are pinned inside the first two cases against the numbers above.
The existing pin of the pre-feature text `Attachment: urn:file:...`
(`native-mail-test.cpp:273-276`) is updated in the same PR because the
rendering invariant it encodes is exactly what this issue replaces.
