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

## Format toolbar (slice 2 of #1327)

Reference: `mail-compose-toolbar.ui.tsx:185-318` plus `mail-compose.css:158-181`
@ad280b0. Slice 2 renders the controls the ledger already supports: the font
size menu (checkbox items `10 12 15 18 24 32 48`, default pick `15` shown as
the trigger caption), the `bold/italic/underline/strikeThrough` toggle buttons
whose pressed state follows the editor selection (reference `aria-pressed`
from `activeCommands`), and the text color menu (`Default Black Red Orange
Green Blue Purple` -> ledger indexes 0..6). The block-format controls of the
reference row (style menu, alignment menu, indent/outdent, the two lists, and
the quote/code buttons, plus the two 1x24 separators) arrive with slice 3 when
the engine grows block support; the design oracle and row order stay as in the
reference so slice 3 is additive.

- Pressed states are exposed as `boldActive`/`italicActive`/`underlineActive`/
  `strikeThroughActive` Q_PROPERTYs on `NativeComposeEditor`: QML mirrors the
  live selection via `setSelection(start, end)` and the properties answer from
  the mirrored range (collapsed range answers from the pending caret format,
  exactly like `active()`). Every ledger mutation also re-announces them.
- Size check marks and the trigger caption are LOCAL pick state (the reference
  `useState("15")` never follows the caret), so the caption starts at `15` and
  moves only when a menu item is picked.
- Menu actions apply to the range resolved by `formatSelection()`: live
  selection if present, else the remembered range that survived the menu focus
  round trip, else the caret (pending-value application).
- Deviations (visual only, both recorded per the parity rule): the reference
  `.mail-compose-format-scroll` uses `gap: 7px` with `justify-content:
  space-between` at wide widths; Qt Quick has no row with both, so the native
  row keeps the 7 px gap left-aligned inside a `Row`. The reference caret glyph
  carries a negative margin (`-mx-1.5`) that Qt layout spacing cannot reproduce
  exactly; triggers render caption/`2px`/caret with the 44 px minimum width
  from the `aria-haspopup` CSS rule.
- The `foreColor`/`fontSize` SET semantics keep earlier toggle bits (and vice
  versa); the window case re-reads `boldActive` after both SET operations and
  `foreColorIndexAt` after removing bold.

Persistence stays as above: the ledger is editor state, drafts keep flowing
plain text; "applying formatting round-trips through draft save" is pinned as
the unchanged draft snapshot invariant (the rich body transport remains
preview-disabled server-side).

## Slice 3: block formats (#1327 format toolbar)

Reference block contract (workspace_ui `ad280b0`): the style menu items
`p/h1/h2/h3` and the alignment items `left/center/right/justify`
(`mail-compose-toolbar.ui.tsx:214-223`, `:263-272`), outdent/indent steps
(`:274-281`), numbered/bulleted list toggles (`:282-295`), the quote and code
buttons (`formatBlock blockquote/pre`, `:301-316`), and the 1x24
`border-subtle` separators (`mail-compose.css:178-183`). Headings render
24/20/16 px, weight 600, line-height 1.25 and 8 px bottom margin
(`mail-compose.css:203-219`); quote is 12 px `padding-inline-start`
(`:233-237`); lists indent 1.5rem with disc/decimal markers (`:221-231`).

Native model: the block ledger lives in custom `QTextBlockFormat` properties
on the document itself, so a block split (Enter) inherits the formats and a
delete drops them with no rebase bookkeeping (the split-inherits-the-tag
behaviour matches the contenteditable reference). Style and code blocks paint
through the highlighter char formats (font size/weight, monospace family),
alignment lands as a real `QTextBlockFormat::setAlignment`, and indent, list
nesting, quote margin, heading line-heights and margins are applied in
`applyBlockFormats()`. List toggling and quote/code are all-or-nothing toggles
over the blocks intersecting the selection: uniform selection clears, mixed
applies. Indent clamps to 8 steps.

Deviations (recorded per the parity rule):
- List markers (disc/decimal glyphs) are not painted: `QQuickTextEdit` renders
  through `QTextLayout`, which has no list-marker decoration pass; list blocks
  carry the visual indent step instead.
- The quote's 2 px border line has no block-border render path either; the
  12 px left margin is applied as the margin-only approximation.
- Qt's indent unit is the document indent width, not the reference's exact
  40 px browser step; heading line-heights are the fixed-height channel
  (30/25/20 px for h1/h2/body) which matches the 1.25 ratios at the
  reference font sizes.

## Wire serialization (#1374)

The reference round-trips the compose editor through an `html` payload part
(`mail-draft-sync.lib.ts:97-109,136-155 @ad280b0`): `draftContent` writes
`parts: bodyHtml === "" ? [] : [{kind:"html", content: bodyHtml}]` and
`fieldsFromMailDraft` prefers the html part on restore. Native mirrors this:

- `NativeComposeEditor::toHtml()` serializes the document text plus the
  inline ledger as `<b>/<i>/<u>/<s>` tags, `<span style="color:#hex">` and
  `<span style="font-size:Npx">` over entity-escaped text with `<br>` line
  breaks. The color table is the shared `kColorHex` hex list; sizes are the
  `kFontSizes` px values.
- `parseHtml()` is the inverse for that subset plus the QEditor aliases
  (`<strong>/<em>/<strike>/<del>`, `<font color size>` with the legacy 1..7
  size scale, `<span style>` from styleWithCSS output, `rgb()` colors) and
  collapses block tags to line breaks. `loadSpans()` installs the parsed
  spans wholesale (clamped to the document).
- `MailStore::saveDraft` / `sendNewText` and `MailTextSubmission` accept the
  serialized html; with content they emit the html part and replace cached
  text/html parts (other cached parts keep surviving per the #1047 rule).
  A null `bodyHtml` (no editor state, legacy callers) keeps the text-only
  wire; an explicit empty string is an emptied editor document and replaces
  the cached html part too, so a cleared draft does not resurrect its old
  body on reopen (exordy finding 4818903861).
- The draft conflict baseline (#1258) tracks the part kind the last save
  wrote: an html save compares and adopts the html part, not the stale
  plain-text baseline (exordy finding 4818903853). `draftServerDraftChosen`
  carries the server html so an adopted html copy remounts the editor with
  its formatting; a plain server copy still clears the ledger.
- The compose dialog seeds the editor from the draft row's `bodyHtml` field
  and a formatting-only edit marks a late draft reply stale (snapshot gains
  `bodyHtml`).
- Wire fidelity (exordy findings round, fix commit): the serializer encodes
  spaces as `&nbsp;` (4818903867) and walks the ordered span ledger once
  instead of re-scanning it per character (4818903886, guarded by the
  `spanScansForTest` seam); the parser decodes numeric and HTML-4 named
  character references (4818903873), reads quoted attribute values from
  their opening delimiter (4818903855), and restores the enclosing format
  state on closing tags via an open-tag stack (4818903882) - the wire is a
  fixed point of the editor.

Deviations (recorded per the parity rule):
- Block-level formats (headings, alignment, lists, quote/code, indent) are
  not serialized yet - `toHtml` emits their text only and `parseHtml`
  collapses the tags to line breaks; a serializer for the block ledger is a
  filed child task of #1374.
- Link insertion (`createLink`) is not part of the native toolbar yet, so
  `<a>` tags arriving from foreign drafts lose their href and keep the text.
- Newlines are `<br>`, while a Chromium contenteditable serializes block
  `<div>`s; both are accepted by `parseHtml` and both render identically on
  the receiving side.
- exordy finding 4820140155 (whitespace collapsing): outside `<pre>`,
  `parseHtml` treats source whitespace as markup formatting, not content -
  a run of it collapses to one space and a run adjacent to a block boundary
  or an explicit break is dropped, exactly what a renderer with
  `white-space: normal` shows. `<pre>` content keeps its literal
  whitespace, and spaces decoded from character references bypass the
  collapse (the serializer's protected runs survive), so the wire stays a
  fixed point of the editor document.
- exordy finding 4821106581 (amplification bound): a crafted draft of
  repeating format pairs below the 16 MiB response cap must not materialize
  millions of span maps on open. `parseHtml` is bounded twice: html above
  8 MiB parses text-only (no ledger is built), and a parse that crosses
  16384 format runs drops its collected ledger and degrades to the same
  text-only result. The text always survives; formatting is dropped as a
  whole, never half.
- exordy finding 4822726831 (overflow refusal): unlike the ledger bounds,
  the nesting-depth and restored-block bounds can drop CONTENT - the block
  bound freezes the text at a prefix. `parseHtml` therefore reports
  `truncated: true` whenever it froze the text (never for text-complete
  degradations), and the compose dialog refuses to save or send while that
  flag is set, with a visible notice. An incomplete restore can never
  replace the intact server draft; the flag clears when a source that fits
  lands (draft switch re-seed or adopted server copy).
