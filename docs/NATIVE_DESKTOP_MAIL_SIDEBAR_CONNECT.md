# Mail rail Connect mailbox action in the populated state (#1569)

Reference contract: workspace_ui `6e5392e2fe85a69611b22d14b199d1f88f6fbd0f`
(local review tree, files read at that sha). Figma `Exordos-Core` node
`18705-46468` (current Mail frame) shows no dedicated add-mailbox action; per
the issue the released web entry is adopted as a UX-parity improvement, kept
compact and secondary so the rail hierarchy survives.

## Reference source measured

- `packages/web/src/applications/mail/pages/mail-session-page.ui.tsx:443-452`:
  with `hasMailboxes` (`tree.mailboxes.size > 0`) the sidebar receives
  `connectAction`; the empty state instead shows it inside the welcome notice
  (`:455`, the shape native already ships via #1257).
- `packages/web/src/applications/mail/features/mailbox/mail-sidebar.ui.tsx:643`:
  the action renders as the last `<li>` of the account `<ul>` (the list with
  `gap-5 pb-4` that native mirrors as `mailFolderGroups`), i.e. AFTER every
  account group and inside the same scroll area.
- Button styling (`mail-session-page.ui.tsx:43-50`): `variant neutral`,
  `appearance ghost`, `fullWidth`, `size lg`, leading `plus` icon 20 px with
  3 px padding, `h-[42px]! justify-start! text-text-secondary!`.
- Focus contract: a single `connectTrigger` ref; dialog close restores focus
  to it (`onRestoreFocus`, `:522`), so Escape from the dialog lands back on
  the action even when it sits below the rail fold (700x600 minimum window).
- Labels: `mail.connect.action` = "Connect mailbox" / "Подключить ящик" - the
  catalog already carries this string pair (workspace_ru.ts, #1257), no new
  user-visible strings are added here.

## Native design

- Surface: `packages/native/qml/NativeMailPage.qml`, sidebar `folderScroll` /
  `mailFolderGroups` only.
- The action is a trailing row of the existing `folderGroups` Repeater:
  `model: folderGroups.length + (folderGroups.length > 0 ? 1 : 0)`, delegate
  gains `readonly property bool isConnectRow: index >= page.folderGroups.length`.
  A static item declared after the Repeater would NOT work - Repeater appends
  its delegates to the parent Column after the static siblings - so the
  last-item ordering (reference `<ul>`) is expressed inside the model. The
  out-of-range `modelData` fallback already keeps every other group element
  invisible on that row; the two elements whose guards could still match the
  empty fallback account (`mailOutboxRow-` `shown`, `mailNewFolderButton-`)
  additionally gate on `!isConnectRow`.
- Visual: mirrors the shipped ghost action `newFolderButton` (which is itself
  the reference `:369-387` h-42 ghost): height 42, padding 0 with 12 px side
  padding, RowLayout spacing 8 [Glyph plus 20 tinted `text-secondary`, Text
  14 `text-secondary`], radius 8 `sidebar-item-hover` fill on hover, and the
  #1222 2 px inset `accent` focus ring on `visualFocus`.
- Focus plumbing: `page.connectFocusTarget` records the trigger that opened
  `connectLoader`; the dialog's existing restore (`focusReturnTarget`,
  onClosed) lands on it, welcome path keeps its #1257 target. On
  `activeFocusChanged` the trigger calls `page.revealStopInFolderScroll(...)`,
  the same viewport-reveal idiom as the connect dialog Tab ring (#1388):
  compare the stop box in Flickable viewport coords, move `contentY` only
  across the crossed edge, never for stops already inside.
- Empty state, Compose, folder controls and the external-account management
  route are untouched; opening and closing the dialog never mutates the
  account catalog (it is the same dialog the welcome path already uses).

## Acceptance oracle

`native-mail-test.cpp` case `mailSidebarConnectActionOpensDialogAndReturnsFocus`
(group `native-native-mail`): populated seed of 4 accounts x 2 folders at
700x600 (list overflows), `mailSidebarConnectButton` visible after the groups
while `mailConnectButton` (welcome) is hidden; `forceActiveFocus` reveals it
into the viewport (scene bottom <= window height); click opens
`mailConnectDialog`; Escape closes it, restores `activeFocus` to the trigger,
and leaves the seeded account groups present.

## Fix round 2 (review findings, 13.12)

- Closed-store offer (exordy finding 4903692071): a local-folder-only page
  closes the account store (Main.qml `needsMailAccounts`), and a closed store
  cannot accept a connect. The store exposes `listOpen` (open catalog on the
  current owner/generation); Main.qml mirrors it into the page's
  `accountStoreOpen` seam and the rail action's `enabled` gates on it, so the
  row waits (inoperable, opens nothing) exactly like the loading/failed states.
- Verdict for invalid context (same finding): `connectMailbox` answers a
  dispatch with no established owner/ticket with
  `mailboxConnectFinished("failed")` instead of a silent return - an open
  dialog (closePolicy NoAutoClose while pending) can always recover.
- Interrupted attempt (coderabbit architecture finding): when the tracked
  connect POST is dropped at `cancel()` (e.g. a realtime-triggered catalog
  refresh), the attempt gets its terminal "failed" verdict at the drop point
  (`abortConnectAttempt`); a late reply for the cancelled request cannot
  double-verdict.
- Connect-delegate purity (coderabbit 4903414005 / exordy NativeMailPage:1831):
  beyond `mailNewFolderButton-`, the account-only Outbox row and the folder op
  pending/error lines also gate on `!isConnectRow` - the empty-account fallback
  must not paint a second Outbox above the connect action.

Round-2 oracles: `mailSidebarConnectActionWaitsWhileStoreIsClosed`,
`mailSidebarConnectDelegateRendersNoAccountContent` (group `native-native-mail`,
walks the item tree - Repeater delegates are outside the QObject tree, #879),
`mailboxConnectRejectedWhenStoreIsClosed`,
`mailboxConnectInterruptedByCatalogRefresh` (group `native-controller-inbox`,
mock `defer` gate for the in-flight POST).

## Fix round 4 (review finding, 13.12)

- Interrupted-connect reconciliation (exordy finding 4904093260): a connect
  POST dropped by a catalog refresh is not a proven decline - the server can
  commit the mailbox after the client aborts the request, and the round-2
  drop-point "failed" verdict then tells the dialog to retry a submission that
  already succeeded (duplicate mailbox). The re-fetching cancel paths
  (`refreshIfOpen` / in-place `open` refresh) now mark the abort reconcilable:
  the verdict defers to the catalog settle that always follows. If the re-fetched
  catalog lists an `imap_smtp` row whose address matches the attempt email
  (case-insensitive), the verdict is "created"; an absent row settles the
  genuine "failed" (unchanged advice for real declines). `reset()` is the
  backstop: a pending reconcile can never survive the store closing, so the
  dialog (closePolicy NoAutoClose while pending) still always recovers, and a
  late reply for the cancelled POST still cannot double-verdict.

Round-4 oracle: `mailboxConnectInterruptedAfterServerCommitReconcilesAsCreated`
(group `native-controller-inbox`, mock `defer` gate + commit-on-refresh handler;
the absence shape stays pinned by `mailboxConnectInterruptedByCatalogRefresh`).

## Fix round 5 (review findings, 13.12)

- Reconcile correlation (exordy finding 4904223534): the address-only settle
  must not accept a row that already existed before the POST. `connectMailbox`
  snapshots the ids of `imap_smtp` rows already listing the attempt address at
  dispatch (the busy/loading/loadFailed guard proves the catalog valid there);
  the settle reports "created" only for a row this attempt could have created
  (id absent from the snapshot). A pre-existing row - a resubmission of a known
  address with different settings that got rejected - honestly settles
  "failed", keeping the dialog's retry path instead of closing as saved.
- Unproven settle (coderabbit finding 4904257101): the promised catalog settle
  only counts when the catalog read SUCCEEDED. A failed or paging-truncated
  load leaves the verdict unresolved (no false "failed" while the POST may
  have committed); a later successful read, or the `reset()` backstop at store
  close, still delivers the terminal verdict, so the dialog never wedges.
- Stale-reply ownership (coderabbit finding 4904041692): a cancelled attempt's
  queued completion may land after a newer attempt already owns the in-flight
  state (a background `open()` swap drops the loading gate, so a fresh attempt
  can start within the same loop turn). The dispatch records its ticket; the
  late callback aborts only its OWN attempt and leaves the newer one's
  request/busy state and verdict untouched.
- Connect-row form purity was already covered on this head by round 4
  (`folderFormColumn`, `newFolderButton` and `outboxRow` all gate on
  `!mailbox.isConnectRow`; coderabbit finding 4903999716).

Round-5 oracles (group `native-controller-inbox`):
`mailboxConnectReconciliationIgnoresPreExistingAddressRow`,
`mailboxConnectReconciliationSurvivesFailedCatalogRefresh`,
`mailboxConnectStaleReplyLeavesNewerAttemptIntact` (mock `defer` gates pin all
three races deterministically).

## Fix round 6 (review findings, 13.12)

Two findings closed the last wedge paths of the interrupted-connect contract:

- Unproven "failed" on a same-owner reload (coderabbit): after the
  refresh-driven catalog read failed (round 5 keeps the verdict unresolved),
  the rows sit cleared, so the next same-owner `open()` (mail invalidation)
  took the full-reload path where the round-4 `reset()` backstop settled the
  pending reconcile against the EMPTY rows - a terminal "failed" fired
  synchronously before the reload's own reply could prove anything. `open()`
  now marks that path `preserveReconcile`: a reload is not a store close, so
  the reconcile survives and the reload's successful read delivers the verdict
  (created/failed from real evidence). An owner change or dead ticket is still
  a context loss and settles through the close backstop.
- In-modal catalog retry (exordy medium): a pending verdict whose
  verification read failed used to wedge the modal (pending + NoAutoClose,
  no recourse until an external refresh). The store now publishes
  `connectVerificationPending` (true exactly while the reconcile is pending)
  and a `retryCatalogVerification()` invokable; the dialog shows
  `mailConnectRetryVerification` ("Retry") plus a neutral notice while the
  flag is set and the store is idle. The retry re-runs the catalog read and
  that read settles; with nothing pending it is a no-op. The flag is set
  before the announcing `changed()` in the abort path and retired before the
  verdict announce in the settle, so the QML binding never lags one event.

Round-6 oracles (group `native-controller-inbox`):
`mailboxConnectReconcileSurvivesSameOwnerReload` (RED on pre-fix code - the
synchronous no-verdict-during-reload witness - green after),
`mailboxConnectCatalogRetrySettlesAfterFailedVerification` (retry settles
"failed" from proven absence; no-op after settle; late reply cannot
double-verdict). The retry button's visibility binding reads the same
`connectVerificationPending`/`loading` pair the controller case pins.
