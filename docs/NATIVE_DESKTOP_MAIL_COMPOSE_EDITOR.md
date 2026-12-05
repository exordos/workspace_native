# Mail compose editor core

Part of the compose decomposition (#1254); this is the editor core slice (#1254
subtask build order 1). The reference contract is the React compose editor at
workspace_ui ad280b0294f45616babb7bfd1e32a0fc144e1179
(`applications/mail/features/compose/mail-compose-editor.hook.ts` and
`mail-compose.css:185-247`). The Figma token returned 403 during this slice,
so the mockups were not consulted and the reference source is the oracle.

## Surface

The compose dialog body stays a Qt Quick `TextArea` (`mailComposeBody`) inside
the existing ScrollView - no WebView and no rewrite of the dialog. WebView was
rejected: the compose body needs only a bounded formatting set (bold, italic,
underline), which the codebase already paints inside a `TextEdit` through a
`QSyntaxHighlighter` (the chat composer typography seam,
`src/native-message-typography.cpp`). Metrics follow the reference:
minimum height 126 px, 8 px top margin, 14 px font on a 20 px line
(`lineHeightMode: Fixed`), placeholder text painted in `text-secondary`
(`::before` placeholder in the reference). Ordered and unordered lists,
headings h1-h3 (24/20/16, weight 600, 8 px bottom margin), blockquote
(2 px `border-subtle` inset 12 px) and link painting are toolbar/insert scope
in later subtasks; the editor core guarantees the plain-text contract, the
toggle formatting and the selection invariants they depend on.

## Formatting model

`NativeComposeEditor` (new context property next to `nativeMessageTypography`)
owns the editing state:

- A span ledger of character ranges carrying bold/italic/underline flags. A
  `QSyntaxHighlighter` attached to `body.textDocument` paints the ledger as
  layout formats (the same extraFormats channel the typography uses; document
  content stays plain text, so the draft path never sees markup it cannot
  round-trip).
- The ledger rebases on every `contentsChange`: inserted text inherits the
  caret's pending flags (the reference inherits the char format the same way
  through `execCommand`), deletions clip or shift spans.
- `toggle(format, start, end)` merges complementarily: every char already
  carrying the flag loses it, every char missing it gains it. A collapsed
  range (caret) flips the pending flags and does not paint anything yet.
- `active(format, start, end)` answers the toolbar toggle state; the reference
  reports toggle state on collapsed selections too.
- #1327 toolbar attributes: `strikeThrough` is a fourth toggle bit; `foreColor`
  and `fontSize` are SET operations like the reference and land as per-span
  values (color index 1..6 over the shared hex table, pixel size 10..48;
  0 means default/inherited). Values and bits are orthogonal: splitting a
  range keeps every attribute of the untouched neighbours, merging happens
  only between spans equal in all of them. A set operation on a collapsed
  caret stores the caret's pending value, so the next typed char inherits
  the bits and the values together (`fontSizeAt` / `foreColorIndexAt` answer
  the menu checked states).

## Input contracts

- Ctrl+B / Ctrl+I / Ctrl+U act only while the editor has focus and only
  outside IME composition, mirroring the hook's `onKeyDown`.
- Paste always inserts `text/plain` from the clipboard; rich clipboard
  payloads are normalized, never imported as formatting.
- Selection survives a toolbar/menu focus round trip: the editor remembers
  `selectionStart`/`selectionEnd` on focus loss and restores the exact range
  (plus active focus) on return. That is the reference's `rememberSelection`
  / `restoreSelection` pair, and it is what lets toolbar buttons act on the
  remembered range instead of dropping it.

## Persistence

The visible text keeps flowing through the existing draft save path
(`mail.saveDraft(draftUuid, recipients, subject, body.text)`) unchanged. The
formatting ledger is editor state in this slice: the send path that would
carry composed HTML to the server is still preview-disabled and the server
contract for rich compose bodies is out of scope for the compose subtasks.

## Verification

Window cases in `tests/native-mail-test.cpp` pin the 126 px minimum and the
placeholder colour, plain-text paste normalization of a rich clipboard
payload, Ctrl+B toggling over a selection and at a caret (witnessed through
the laid-out formats, per the highlighter channel), the selection round trip
across toolbar focus, and the unchanged draft save snapshot.
