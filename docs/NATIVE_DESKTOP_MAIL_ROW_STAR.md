# Mail list row: 28x28 star toggle (issue #1277, part of #1246)

Reference contract measured at workspace_ui `ad280b0294f45616babb7bfd1e32a0fc144e1179`:

- `packages/web/src/applications/mail/features/mailbox/mail-message-row.ui.tsx:45-49,114-141` -
  ghost button `size-7` (28x28, `p-0`), icon 24 px (`star` filled / `star_outline`),
  `text-accent!` when starred. Reveal: the button carries `opacity-0` with
  `group-hover:opacity-100 group-focus-within:opacity-100` while unset; it is fully
  opaque when the row is selected, the message is starred, or the star action is
  pending. `aria-pressed={starred}`, `aria-busy` + `disabled` while pending, the
  icon swaps to `Spinner size="sm"` for the whole in-flight window.
- Read-only variant (`showReadOnlyStar`): when the list hands the row no star
  handler and the message is starred, the reference renders a 28 px `role="img"`
  span with the filled star and `aria-label={t("mail.list.starred")}`. In the
  shipping workspace every list wires `toggleStar` (mail-list.ui.tsx:416-418,
  mail-workspace.ui.tsx:192), so the span is the component-level fallback for a
  mutation-less row - natively mapped onto draft rows, which the store refuses
  to star (`MailStore::applyMessageBatch` marks drafts failed).
- Placement (`mail-list.css:39-46`): the control is absolutely positioned so it
  ends 16 px before the sender column's right edge, vertically centered; it does
  not consume a grid column. Native reproduces this as an overlay anchored to
  the sender column end inside the row delegate, keeping the #1275 grid columns
  byte-stable.
- Wire (reference `shared/api/mail-messages.api.ts` `setMessageFlag`):
  `POST /mail/messages/{uuid}/actions/star/invoke` or `.../unstar/invoke`
  (star = set, unstar = clear). Commit is on the reply, not optimistic: the row
  keeps its previous flag + spinner until the response lands; failure surfaces a
  toast and the flag never flips. Native rides the existing
  `MailStore::applyMessageBatch` one-uuid batch (same endpoint, same
  commit-on-reply contract, `starred` flips when the refreshed page returns).
- Labels (`mail.list.*`): en "Star {subject}" / "Unstar {subject}" / "Starred";
  ru "В избранное: {subject}" / "Убрать из избранного: {subject}" / "В избранном".
  Blank subject falls back to the #1275 displaySubject contract. The read-only
  "Starred" name uses a dedicated translation context `MailRowStar`
  (`qsTranslate`) because the `NativeMailPage` context already reserves the
  source "Starred" for the #1300 filter label with a different Russian
  rendering - the reference keeps these as two separate i18n keys as well.

Native mapping:

- `Accessible.role: Button`, `checkable: true`, `checked: starred` is the Qt
  analogue of the reference `aria-pressed` toggle semantics; the read-only span
  maps to `Accessible.role: StaticText` and is not focusable.
- Reveal oracle: the control root exposes `opacity` (0 while unset and the row
  is neither hovered nor focus-carrier) - hover reveal is driven by the
  ItemDelegate `hovered` flag and focus reveal by `activeFocus`/`visualFocus`;
  Space/Enter activates through `Keys.onActivated` (`activeFocusOnTab`).
- Pending oracle: `page.starPendingUuid` is set from the accepted
  `applyMessageBatch` token and cleared in `onMessageBatchFinished`; the pending
  window renders a spinner ring in place of the glyph. A second star commit is
  refused while one is in flight (reference disables the pending control; the
  store serialises batches anyway).

Deliberate deltas (native is a standalone product): the spinner is a static
ring geometry with a rotation animator instead of the web Spinner glyph, and
the reveal uses Qt hover/focus flags instead of CSS group pseudo-classes - both
keep every observable state of the reference contract.

Window case: `mailRowStarToggleRevealPendingAndReadOnly` in
`native-window-test.cpp` pins 28x28 geometry, the hidden->hover/focus reveal,
the accessible checked state, the deferred-reply pending window with the
`actions/star|unstar/invoke` endpoint, commit-on-reply and the read-only draft
span.
