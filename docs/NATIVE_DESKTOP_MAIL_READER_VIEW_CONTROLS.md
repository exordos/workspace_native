# Mail reader: Plain/HTML view toggle and reversible external-image control (#1603)

Status: design. Reference oracle: `workspace_ui`
`46cf6b3f0a9f2a8dcc5e23f7ce84e563cc8bd104`
(`packages/web/src/applications/mail/features/reading/mail-reader.ui.tsx`,
`mail-reader-html.lib.ts`, `mail-reader-props.hook.ts`,
`mail-reader-inline-images.hook.ts`). Design fidelity case: parity-preserving
clone of an existing reference surface; no deviation proposed.

## Reference contract (measured)

View state lives in `useReaderBody` (`mail-reader.ui.tsx:157-192`):

- `plainText` starts `false`; `showHtml = hasHtml && !plainText`. HTML is the
  default view whenever the message carries a body the sanitizer accepted.
- The header action block renders only when `hasHtml`
  (`mail-reader.ui.tsx:311-334`): a view toggle labelled
  `mail.reader.plainText` ("Plain text") while HTML shows and
  `mail.reader.showHtml` ("Show HTML") while plain shows, plus a second
  control rendered only when `canToggleExternalImages`
  (HTML view AND the sanitized document references external images),
  labelled `mail.reader.showImages` / `mail.reader.hideImages`.
- `toggleExternalImages` flips `externalImagesFor` between the message body
  and `undefined`. The two document variants come from `prepareMailReaderHtml`,
  which builds the external-image variant lazily
  (`documentWithExternalImages`, `mail-reader-html.lib.ts:419`). Both variants
  are derived from the same sanitized DOM, so hiding images never refetches
  and showing them again after a hide never refetches either.
- `imageFallback`: `mail.reader.imagesOnly` when the sanitizer stripped the
  body down to images only (`{ imagesOnly: true }`,
  `mail-reader-html.lib.ts:394`), otherwise `mail.reader.noPlainText` when the
  sanitized HTML has images but the message has no plain-text part.
- Blocked remote images keep an inline placeholder whose text is the image
  `alt` or `mail.reader.imagePlaceholder` ("Image")
  (`mail-reader-html.lib.ts:314`).

i18n keys with both locales: `mail.reader.plainText` "Plain text" /
"Обычный текст", `mail.reader.showHtml` "Show HTML" / "Показать HTML",
`mail.reader.showImages` "Show images" / "Показать изображения",
`mail.reader.hideImages` "Hide images" / "Скрыть изображения",
`mail.reader.imagesOnly` "This email contains only images, which are blocked."
/ "Письмо состоит из изображений. Их загрузка заблокирована.",
`mail.reader.noPlainText` "This email has no plain-text content."
/ "В этом письме нет текстовой версии.",
`mail.reader.imagePlaceholder` "Image" / "Изображение".

## Native design

The native reader already renders a sanitized HTML body through a CSP-locked
WebEngine view (`NativeMailHtmlBody.qml`) and already keeps a one-shot
"Show external images" button (`NativeMailReader.qml:634-643`) that calls
`MailController::loadRemoteImages`. The feature is an increment of that seam,
not a rewrite of it.

Reader-owned view state (inside `NativeMailReader.qml`, so it resets when a
different message is opened, matching the reference `plainText` state that
belongs to the mounted reader):

- `property bool plainViewRequested: false` - drives which body renders. The
  existing `canRenderHtml` stays the capability check; the rendered body is
  `showHtml = canRenderHtml && !plainViewRequested`.
- `property bool externalImagesAllowed: false` - replaces the current one-way
  `HtmlBody::externalRequested`. Setting it true issues
  `loadRemoteImages` at most once per message (the loaded URLs stay cached in
  `HtmlBody::remoteImages`); setting it false re-renders the document from the
  cached sanitized source without a network request, exactly the reference's
  two-variant contract.
- Two controls in the reader action row, reusing the existing `Button` style,
  each with a fixed `objectName` for the harness:
  `mailReaderViewToggle` (visible when `canRenderHtml`) and
  `mailReaderExternalImagesToggle` (visible when the sanitized document reports
  `externalUrls.length > 0` and HTML is showing). Labels follow the state and
  locale per the table above.
- Fallback notices render through the existing `ReaderLine` muted-text style
  already used by `mailReaderOversizedNotice`: `mailReaderImagesOnlyNotice`
  when the sanitized body reduced to images only, `mailReaderNoPlainTextNotice`
  when the HTML view is active but the message carries no plain-text body and
  the HTML body has no text content of its own.
- Blocked remote images keep the "Image" placeholder: `HtmlBody::replaceImages`
  swaps only loaded sources and leaves unloaded ones as an empty `src`; the
  placeholder text (`alt` or the localised "Image") must survive that swap.

## Data flow

- `MailController::loadRemoteImages(messageUuid, urls)` keeps its current
  single-shot fetch and lands the results in the reader's `remoteImages` map.
  The toggle never calls it while images are already allowed, and never calls
  it again after a hide/show round trip - the request count for a message is
  bounded at one per message regardless of how often the control is flipped.
- Message switching resets `plainViewRequested`, `externalImagesAllowed` and
  the cached `remoteImages`, mirroring the reference where each opened message
  mounts a fresh `useReaderBody`.

## Acceptance

Extend the mail HTML groups in `packages/native/tests` (the `native-mail-html-*`
CTest families declared in `packages/native/CMakeLists.txt`):

1. A message carrying both bodies shows HTML by default; activating
   `mailReaderViewToggle` swaps to the plain body, the toggle label follows the
   locale (en + ru), and the swap is reversible.
2. `mailReaderExternalImagesToggle` is visible exactly when the sanitized
   document references external images. Show then Hide issues no second
   network request - assert the fetch count through the mock defer seam.
3. A message whose sanitized body is images only shows
   `mailReaderImagesOnlyNotice`; a message with HTML images and no plain-text
   part shows `mailReaderNoPlainTextNotice`.
4. Blocked (not yet loaded) remote images render the localised "Image"
   placeholder text.
