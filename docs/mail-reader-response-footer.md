# Mail reader response footer (#1242)

Reference contract: `workspace_ui` ad280b0294f45616babb7bfd1e32a0fc144e1179.

## Reference behaviour measured

- `mail-reader.ui.tsx:257-282`: every message article ends with a footer
  holding the response buttons `reply`, `replyAll`, `forward`; `replyAll` is
  filtered out unless `canReplyAll`. A non-empty text selection inside the
  body is passed as the quote, otherwise the response carries the full body
  (`selectedQuote()` + `respond()`).
- `mail-reader-props.hook.ts:65-78`: `canReplyAll` is true when the reply-all
  recipient expansion has `cc.length > 0 || to.length > 1` after removing our
  own mailbox address.
- `mail-draft-response.lib.ts`: reply targets the sender only; reply-all folds
  sender + original `to_addresses` (+ `cc_addresses`) with dedup; forward
  starts with no recipients. Subject gets `Re: `/`Fwd: ` unless it already
  starts with the prefix (case-insensitive). The quote renders as a
  blockquote preceded by an empty paragraph.
- `mail-reader.css:186-210`: footer row `gap: 8`; respond buttons
  `gap: 10` (icon to label), `min-width: 60`, `padding: 0 15px`,
  background `--color-bg-elevated`, hover `--color-card-bg`, weight 500.
  The icon is 22 px inside a 28 px box (`grid size-7 place-items-center`,
  icon size 22 at mail-reader.ui.tsx:269-271).
- Strings: `mail.reader.reply` "Reply"/"Ответить", `mail.reader.replyAll`
  "Reply to all"/"Ответить всем", `mail.reader.forward` "Forward"/"Переслать".

## Native design

- `NativeMailReader.qml` renders the footer after the body/attachment
  sections. The native reader shows one message at a time, which corresponds
  to the reference last-child rule (`margin-inline-start: 0`), so the row is
  left aligned with `spacing: 8`. Each button is a `NativeButton` with an
  overridden `contentItem` (28 px icon box with a 22 px tinted glyph +
  label, `spacing: 10`), `Layout.minimumWidth: 60`, `horizontalPadding: 15`,
  `bg-elevated` background with `card-bg` hover.
- Clicking emits `responseRequested(draft)` with `{uuid: "", recipients,
  subject, body}`; `NativeMailPage` feeds the existing compose dialog
  prefill (`initialRecipients/initialSubject/initialBody`), so the response
  reuses the draft save path unchanged.
- Quote: `selectByMouse` body paragraphs report their selection into
  `bodySelections`; a non-empty selection quotes only the selection,
  otherwise the full body is quoted.

## Recorded deviations

- The native composer is plain text, so the blockquote renders as `"> "`
  prefixed lines after a blank line instead of `<blockquote>` HTML.
- The message DTO carries no own mailbox address, so the reply-all gate is
  computed on the raw DTO lists (`cc.length > 0 || to.length > 1`); for every
  message where the reader is in `to` or `cc` this matches the reference
  verdict. The reply-all recipient list may include our own address as the
  first dedup survivor until the account DTO exposes it.
- `cc` addresses are folded into the single compose recipients field because
  the Cc/Bcc rows land with the compose envelope work (#1253).
- The footer is visible for live mail accounts only; the sample-preview mode
  keeps the existing unavailable notice (draft saving requires live mail).

## Verification

- `native-mail` CTest group: footer renders reply + forward for a single
  recipient message and gains replyAll when `cc_addresses` or a second `to`
  is present; clicking reply opens the compose dialog prefilled with the
  sender, `Re: ` subject and the quoted body (selection override covered);
  geometry pins respond-row spacing 8, button minimum width 60 and
  icon/label spacing 10.
- Live verification through the native client on workspace.exordos.com.
