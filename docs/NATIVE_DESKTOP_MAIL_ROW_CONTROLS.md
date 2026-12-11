# Mail list: per-row read dot and hover checkboxes (issue #1473)

Status: implemented on this branch (#1473, P2-high, parity). Reference: workspace_ui
`48e49874aeffeae3d16960e0f7e05aea81e0bb44` (upstream PR #473). Design fidelity
case: parity-preserving mirror of upstream, no native deviation proposed.

## Reference contract

- `mail-list-toolbar.ui.tsx`: the Select/Done toggle Button (leadingIcon
  list_checks, aria-pressed) is deleted. The toolbar keeps search, the
  All/Unread filters and the select-all-visible checkbox.
- `mail-list.ui.tsx:172-235`: selecting is derived as `selectedIds.size > 0`
  - the first row checkbox click starts selection implicitly. Escape (and
  `toggleVisibleSelection` clearing the set) exits selection and, when focus
  fell to the body, refocuses the list's search input.
  `selectable = !draftsView` (:540), `onToggleRead = toggleRead` (:544).
- `mail-message-row.ui.tsx:105-131`: new read-toggle button
  (`mail-message-read`): aria-label `"<readLabel>: <subject>"` where readLabel
  is `mail.actions.markRead` for an unread row else `mail.actions.markUnread`;
  `title = readLabel`; disabled + aria-busy while that row's action is pending.
  Visual: 8 px rounded dot - filled `bg-sidebar-unread` when unread,
  transparent with a `border-text-muted` outline when read.
  Placement (`mail-list.css:38-53`): 20 x 32 px hit area, left -6 px from the
  row, vertically centred; disabled -> cursor wait + opacity 0.6.
- Selection checkbox (`mail-list.css:56-86`): 32 x 32 overlay on the avatar
  slot (left `0.5rem + 12px` gap), opacity 0 and pointer-events none by
  default, revealed on hover / focus-within / selected, always revealed under
  `(hover: none)`; when revealed the avatar is hidden. aria-label
  `mail.list.selectMessage` interpolated with the subject.
- `mail-list.ui.tsx:370-390`: a FloatingLoadingOverlay (top-right) is visible
  while rows are visible and `refreshing || loadingMore`; label is
  `mail.list.gap` when a page gap precedes, else `mail.list.loadingMore`.
  The inline "loading more" boundary text is removed - the boundary div
  collapses to 1 px unless a gap or an error carries copy (:303-309). The
  gap notice ("Some messages have yet to be loaded.") stays inline.
- Locale values (en.json / ru.json at the sha): markRead = "Mark as read" /
  "Отметить как прочитанное"; markUnread = "Mark as unread" /
  "Отметить как непрочитанное"; selectMessage = "Select {{subject}}" /
  "Выбрать письмо «{{subject}}»". loadingMore/gap strings already shipped.

## Native mapping (packages/native/qml/NativeMailPage.qml)

- Toolbar: delete the `mailSelectButton` Select/Done toggle; the
  `MailSelectAllCheckbox` row becomes visible on non-draft folders
  independently of selecting (reference keeps it in the toolbar). The
  "Selected messages: N" strip and the bulk move/delete path are unchanged.
- `page.selecting` becomes derived (`selection.count > 0`); all writes
  (`Select` toggle click, Escape flip) disappear; Escape keeps its existing
  refocus contract (#1247) but now targets `mailSearchField`, mirroring the
  reference search-input refocus. Escape is view-scoped: a dispatched
  single-row read toggle keeps its `readOperation` token through the exit,
  so a failure that lands afterwards still surfaces via `mailReadNotice`.
- Row activation while a selection is live clears the selection (view-scoped,
  same token preservation as the Escape exit) and opens the clicked message
  immediately: the reader pane and selection mode are exclusive in the native
  page (`reading` requires `!selecting`), so a row click can never show the
  reader behind a live selection. While a batch operation is in flight the
  selection is frozen (dispatched-set contract) and activation stays inert:
  the click neither touches the selection nor arms the reader, so the clicked
  row does not pop open once the batch settles and drains the selection.
- Row delegate: the flow leading column becomes the 20 x 32 read-toggle hit
  area (`mailRowReadToggle-<uuid>`, Button-style transparent background +
  MouseArea per house pattern): the 8 px dot stays filled
  `sidebar-unread` when unread and becomes a `text-muted` outlined ring when
  read (reference shows the ring for read rows). `Accessible.name` =
  `qsTr("Mark as read")/qsTr("Mark as unread") + ": " + subject`; enabled only
  while `!mail.actionBusy`; click drives
  `mail.applyMessageBatch(unread ? "read" : "unread", [uuid])` (the store
  action set already carries read/unread, mail-store.cpp:955).
- Checkbox reveal: the checkbox + avatar share one 32 px slot
  (`mailMessageCheckbox-<uuid>` over `mailRowAvatar-<uuid>`); checkbox visible
  when `!modelData.draft && (messageRow.hovered || messageRow.visualFocus ||
  selected)`, avatar hidden whenever the checkbox is revealed. A click toggles
  `selection.toggle(uuid)` and must not fall through to row activation.
- Continuation: remove `mailContinuationStatus` inline text; add a floating
  overlay (`mailListBusyOverlay`) anchored top-right of the list viewport
  (BusyIndicator + label), visible while rows are visible and
  `continuationLoading`; label = gap text when `mail.listTruncated` else
  "Loading more messages…". Mapping note: the reference overlay also covers a
  row-visible background refresh, but native has no such state - a folder
  refresh always renders the full `mailLoadingState` cover - so only the
  loadingMore leg has a native counterpart. The inline
  `mailListTruncatedNotice` stays.
- Divider rule (#1250/#1275 pins) unchanged.

## i18n

New user-visible strings: "Mark as read", "Mark as unread",
"Select %1" (selection aria name). All three go into
packages/native/translations/workspace_ru.ts with the reference ru values.

## Acceptance / tests

Window cases in the native-mail buckets (native-mail-test.cpp reader set):
(a) toolbar exposes no mailSelectButton and the select-all checkbox is
visible without selecting; (b) the row read toggle flips the unread flag via
the store and exposes the "Mark as read: <subject>" name; a read row shows
the outlined ring; (c) the checkbox is hidden by default, appears on hover,
the first click starts selection, drafts rows expose none, and the avatar is
hidden while the checkbox is revealed; (d) with rows visible a background
refresh shows the top-right overlay with the load-more label and no inline
boundary text remains. The `mailWindowColumnsAndControlsAreWitnessed` control
pins are updated in the same PR (#1095 family).

## Interaction contract

Keyboard operation. The read dot (`mailRowReadToggle-*`) and the row
checkbox (`mailMessageCheckbox-*`) join the tab chain
(`activeFocusOnTab` gated on availability) and activate on Space/Enter,
mirroring the reference <button>/<input>. Focus rings paint from
`activeFocus`; activation follows the reference click semantics rather
than key-release delivery.

Reveal and checked state. `avatarSlot.checkboxRevealed` reveals on hover,
visual focus, focus of either control, or membership in the SELECTION set
(`selection.contains(uuid)`) - the reader's open row is not a selection
and never renders or claims a checked box (`Accessible.checked` follows
the same set). The checkbox keeps the item focusable while hidden
(opacity mirrors `mail-list.css:62-66`) and its MouseArea mirrors the
reference's pointer-events gating.

Availability guards. `readToggle.supported` is false on draft rows and in
the drafts folder (the reference renders no button there), and
`actionAvailable` additionally requires `state == "ready"` plus both
store busy gates (`actionBusy`, `pagePending`), so the control never
invites a click the store would silently reject.

Selection during an in-flight batch. Row checkboxes (pointer and
keyboard), the row select state, and select-all are busy-guarded while a
batch is in flight, so the selection at completion is exactly the set
that was dispatched: failed ids stay in the selection for retry, the
succeeded ones leave, and `batchNotice` reports partial failures with
counts.

Failure notices. A failed single-row read toggle keeps its token
(`page.readOperation`) and surfaces `mailReadNotice`
("Could not update the message. Try again.") where the user acted.

Witnesses (native-mail-test): `mailRowControlsAreKeyboardOperableAndSelectionDerived`,
`mailRowReadToggleMirrorsStoreGuards`, `mailRowSelectionIsFrozenWhileBatchPending`
(driven through the selection/dispatch seams, no pointer input),
`mailRowReadToggleFailureIsAnnounced`, alongside the existing
row/selection pins (hover reveal, tri-state, 50-cap, read flip).
