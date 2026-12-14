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

## Fix round 8 (review finding, 14.12)

The residual claim on thread 4904093260: a catalog read can COMPLETE before
the interrupted POST commits on the server. Rounds 4-7 let any successful
settle deliver the terminal verdict - "created" when the refreshed catalog
listed the attempt's row, "failed" when it did not. The absence branch was
still wrong: a reply listing no row today does not prove the server will not
commit the aborted POST a moment later, and verdicting "failed" there invites
exactly the duplicate submission the reconcile exists to prevent.

Final contract - absence is never proof:

- A successful catalog settle announces ONLY "created" (a row this attempt
  could have created landed). A settle that lists no matching row - or only
  the pre-existing-id rows pinned by round 5 - leaves the attempt pending;
  the dialog keeps its round-6 recheck affordance and every later read (an
  external refresh or `retryCatalogVerification()`) can still settle
  "created" when the late commit appears.
- The only path that maps an unproven interrupted attempt to "failed" is the
  store retirement in `reset()` (`settleConnectReconciliation(true)`): at a
  true close no later read can come, so the pending state ends there, with
  the modal already dismissing and no retry advice presented.
- The genuine server-answer verdicts are untouched: a POST that gets an error
  reply still settles "failed"/"forbidden" synchronously from that reply, and
  the round-2 dispatch-guard seams still answer rejected dispatches.

Round-8 oracles (group `native-controller-inbox`, all RED on the pre-fix
head `72060b6c` at exactly the early-verdict assert, green after):
`mailboxConnectInterruptedReloadBeforeCommitKeepsVerdictPending` (reload read
lands before the commit -> verdict stays pending; the later recheck lists the
late-committed row -> "created"), `mailboxConnectInterruptedByCatalogRefresh`
(absence -> pending, store close retires as "failed"),
`mailboxConnectReconciliationIgnoresPreExistingAddressRow` (pre-existing id
proves nothing, absence proves nothing -> pending until close),
`mailboxConnectCatalogRetrySettlesAfterFailedVerification` (a recheck with no
row keeps the pending state and the offered retry; the recheck that lists the
row settles "created"; the no-op-after-settle traffic pin moved to the
settled state).

## Fix round 9 (review findings 4909444384 + 4909444394, 14.12)

Round 8 made absence at a catalog read never verdict, but left two wedges
around the still-pending state:

1. While the store reports verification pending it kept the modal
   `NoAutoClose`: if the mailbox is never created, no later read can ever
   prove it and the dialog blocks dismissal AND submission forever.
2. The store retirement in `reset()` mapped the unproven attempt to
   "failed" - an ADVISORY verdict whose alert says "check the settings and
   try again". The still-loaded dialog (e.g. the folders disappeared while
   the verdict waited) was told to retry an attempt that may still commit.

Final contract - unresolved is its own outcome, and it never locks the modal:

- The store retire verdict is "unresolved" (verdict set:
  "created"|"forbidden"|"failed"|"unresolved"). "failed" remains reserved for
  declines the client OBSERVED (error reply, dispatch-guard rejections),
  where retry advice is honest. The dialog answers "unresolved" with the
  unknown-outcome notice (the round-6 string, no new catalog entry) and no
  retry advice.
- The reconciliation lives in the STORE, not in the modal: the dialog keeps
  `NoAutoClose` only while the submit is IN FLIGHT. Once the store only waits
  for verification evidence (`connectVerificationPending` while idle) the
  close policy restores Escape/click-away dismissal - a safe dismissal. The
  rail shows `mailConnectUnresolvedNotice` (bound directly to
  `connectVerificationPending`) so the unresolved status stays visible after
  the dismissal, and a later catalog read that lists the row still settles
  "created" outside the modal (the notice clears with the flag).

Round-9 oracles: group `native-controller-inbox` -
`mailboxConnectStoreClosedWhilePendingVerdictRetiresUnresolved` (interrupt ->
empty reads -> folder-driven close retires as "unresolved", recheck action
inert afterwards, late reply cannot double-verdict), and the three
close-verdict asserts of `mailboxConnectInterruptedByCatalogRefresh`,
`mailboxConnectReconciliationIgnoresPreExistingAddressRow` and
`mailboxConnectReconciliationSurvivesFailedCatalogRefresh` moved from
"failed" to "unresolved" (all four RED on `bcc86372` at exactly the verdict
assert, green after). Group `native-mail` -
`mailConnectPendingVerificationStaysDismissible` (in-flight submit pins
NoAutoClose; verification-pending releases it; Escape dismisses; the rail
notice states the status afterwards and clears with the flag).

## Fix round 10 (review findings 4909632147 + 4909632156, 14.12)

Round 9 made the pending verdict dismissible, which exposed two holes around
the still-unresolved attempt:

1. A reopened dialog could submit a DIFFERENT mailbox while the earlier
   attempt was still unresolved, and the fresh dispatch cleared that
   reconciliation - the earlier attempt's possible late commit could no
   longer be tracked.
2. The DIRECT close path (folder loss while the connect POST is in flight:
   `close()` -> `reset()` -> `cancel(false)`) aborted the attempt before any
   reconcile was armed, and the abort emitted the advisory "failed" - retry
   advice for a write whose server answer was never observed.

Final contract - the unresolved attempt owns the verdict slot, and an
unanswered abort is never advisory:

- `connectMailbox` refuses a submission whose address differs from the
  pending attempt's while `connectVerificationPending`: no POST leaves the
  client (neither write can race the write whose outcome is unknown) and the
  refusal answers with the non-advisory "unresolved" verdict. A same-address
  resubmit stays allowed - the round-4 fresh-intent contract: the new
  dispatch re-arms the reconcile on that address with a later
  pre-existing-id snapshot, so the earlier late commit still settles
  "created" (the #4904041692 stale-reply witness pins this shape).
- `abortConnectAttempt`'s non-reconcilable terminal - a dispatched POST
  dropped without any server answer (the direct-close shape) - now retires
  as "unresolved", never the advisory "failed". "failed" remains reserved
  for declines the client OBSERVED (error replies, guard rejections) and
  for refusals of a never-dispatched write.

Round-10 oracles: group `native-controller-inbox` -
`mailboxConnectDirectCloseDuringInFlightDispatchIsUnresolved` (direct close
with the POST held: verdict "unresolved", store closed, late reply cannot
double-verdict) and `mailboxConnectResubmitWhileVerificationPendingIsBlocked`
(different-address resubmit refused with "unresolved" and zero extra POSTs;
the FIRST attempt still settles "created" on the next recheck). Both RED on
`46bbbacc` at exactly the verdict assert, green after; 78/78 group green.
The round-5 stale-reply witness (`mailboxConnectStaleReplyLeavesNewerAttemptIntact`,
same-address resubmit) went RED under the first whole-slot guard and drove
the same-address exception above.

## Fix round 11 (review residual claim 4909632147 + finding 4909767810, 14.12)

Round 10 refused different-address resubmits but kept the same-address
exception, and exordy showed the exception still discarded the unresolved
attempt: `connectMailbox` cleared the pending reconcile the moment the second
POST started, so if that dispatch was answered (either way), the first
attempt's late commit was never tracked again. Two fixes:

- **Store:** the pending reconcile now CARRIES across a same-address dispatch
  (`native-external-accounts.cpp`): the dispatch no longer clears it, and the
  recomputed pre-existing-id snapshot still proves a late commit - while a
  reconcile is pending no row for the address has surfaced (every settle runs
  the reconciliation and absence never settles, round 8), so the current
  pre-existing ids are exactly the ids neither attempt committed. When the
  resubmit is ACCEPTED, the echoed row IS the proof the carried attempt
  waited for (a row for the address exists), so the reconcile retires as
  PROVEN inside the accepted branch without a second verdict - this dispatch
  already answers "created" and the later settle must not re-answer it. A
  declined resubmit leaves the carried reconcile pending: the second POST
  proved nothing about the first.
- **Dialog:** dismissal DESTROYS the dialog (the page's Loader is `active:
  false` when closed), and a reopened dialog is a fresh instance with
  `pending=false` - the retry affordance was gated on that flag, so the
  unresolved attempt had no recheck path after dismiss+reopen.
  `verificationRetryVisible` (`NativeMailConnectDialog.qml`) now derives from
  store state alone (`connectVerificationPending && !loading`); `pending`
  plays no part. The in-modal notice binds the same property and rehydrates
  with it.

Oracles: `mailboxConnectSameAddressResubmitKeepsReconcileArmed` (interrupt A
-> resubmit same address -> pending survives the second dispatch -> second
interrupt -> late commit settles "created", stale replies cannot
double-verdict) and `mailboxConnectSameAddressAcceptedResubmitRetiresReconcile`
(accepted resubmit: exactly one "created" verdict, reconcile retired as
proven) - both RED on `c5ef960a` at exactly the claim assert (`connectVerifi-
cationPending()` read right after the resubmit dispatch), green after; group
`native-controller-inbox` 80/80. `mailConnectReopenedDialogOffersVerificationRetry`
(interrupt -> dismiss -> reopen the fresh dialog -> retry visible + drives
`retryCatalogVerification()`) is RED pre-fix at the post-reopen visibility
QTRY, green after; `mailConnectPendingVerificationStaysDismissible`,
`mailConnectWithoutPresetsKeepsCustomOnlyShape` and
`mailConnectAdvancedTabRevealsFocusedFieldInViewport` stay green unchanged.
Witness note: dismissing really destroys the dialog object (Loader), so the
window case must re-look-up the handle after reopen - the first draft's
stale-pointer reads segfaulted in teardown, which confirmed the finding's
premise mechanically.
## Fix round 12 (review finding 4909967123, 14.12)

Round 11 made the retry affordance store-derived, but the binding ignored the
store's in-flight flag: with a carried reconcile pending and the SAME address
resubmitted, `verificationRetryVisible` stayed true while the fresh connect
POST was in flight. Two live harms: the Retry button was clickable, and its
`retryCatalogVerification()` calls `open()`, which cancels that in-flight
POST; and `closePolicy` flipped back to dismissible (it only holds
NoAutoClose while `!verificationRetryVisible`), so Escape could strand the
POST mid-flight - the exact hole round 9 closed for the first submit.

- **Dialog:** `verificationRetryVisible` (`NativeMailConnectDialog.qml`) now
  also requires `!store.busy`: the retry affordance and its notice are silent
  while ANY store request is in flight, and return once it goes idle. With
  that, the existing `closePolicy` expression is correct unchanged - during a
  resubmission `pending` is true and `verificationRetryVisible` is false, so
  the modal is NoAutoClose-locked again for the whole life of the POST; the
  round 9/11 dismissal contract (verification-pending WHILE IDLE is safely
  dismissible) is untouched, because `connectVerificationPending && !loading
  && !busy` is exactly that idle state.
- The dialog's Retry button is the only call site of `retryCatalogVerification()`, so hiding it while busy removes the cancel hazard at its source;
  no store-side gate is needed.

Oracle: `mailConnectVerificationControlsQuietDuringResubmit` (window layer,
`native-mail-test.cpp`) - attempt 1 interrupted with the reconcile left
armed, then the same address resubmitted: while the store is busy the retry
button and notice are hidden and the modal is click-locked (closePolicy 0,
Escape does not close); once the store idles with the reconcile still
pending, both the affordance and the safe dismissal return. RED on
`42b7d32b` at exactly the claim assert (retry still visible mid-POST).

## Fix round 13 (review claims A/B on c71b14f2, thread 4909632147, 14.12)

The round 11 carry preserved the reconcile while a same-address resubmit was
IN FLIGHT, but both answers of that resubmit still discarded the carried
attempt: an acceptance retired the ledger treating the echoed row as proof
(the echo proves THIS dispatch created a row, not the earlier interrupted
attempt - that attempt's late commit would surface as a second, distinct
row nobody tracks anymore), and a decline answered the advisory "failed"
("check the settings and try again") while the earlier attempt's outcome was
still unknown - the exact retry-over-unknown advice rounds 8/9 banned.

- **Accept branch** (`native-external-accounts.cpp`): with a carried reconcile
  the ledger is PRESERVED - the echoed row's id is accounted into the proven
  set (the settle must not re-answer the already-answered dispatch), and the
  reconcile stays armed on the attempt address. The carried attempt's late
  commit later surfaces as a row whose id is in neither set and settles
  "created" exactly like a plain interrupted attempt; store-close final
  retirement still closes an unproven carry. The fresh-connect flow (no carry)
  clears state as before.
- **Decline branch**: while a reconcile is armed, a non-403 decline answers the
  round-9 non-advisory "unresolved" instead of "failed" - the decline is about
  THIS dispatch, and the address' overall outcome remains unknown until the
  ledger settles. A 403 keeps the specific `forbidden` answer; a decline with
  no carried attempt keeps the observed-decline verdicts unchanged.

Oracle: `mailboxConnectSameAddressAcceptedResubmitKeepsLateCommitTracked` and
`mailboxConnectRejectedResubmitOverPendingAttemptIsUnresolved`
(`native-controller-inbox-test.cpp`) - both RED on `c71b14f2` at exactly the
claim asserts (ledger retired right after the acceptance; "failed" verdict
over an unresolved carry), green on the fix; the whole
native-controller-inbox group passes solo (81 functions, 0 failed, 65.5 s).
The round 11 retire witness was superseded by the reviewer's claim A and was
replaced by the preserve witness above.

## Fix round 15 (review findings 4910443038 + 4910443049, 14.12)

Finding 4910443038: the round-4 reconcile was ONE slot - both interrupted
same-address POSTs armed the same flag and the first observed row cleared it,
so a second late commit could surface as an untracked duplicate after the
unresolved notice had already been dismissed. The store now keeps a
per-attempt ledger (`m_connectLedger`): every reconcilable abort pushes its
own entry {address, dispatch-time row-id snapshot}, and a catalog settle
retires each entry only on evidence for THAT attempt - a row for its address
whose id is in neither the entry's snapshot nor the round-13 accounted set,
matched oldest-first with each row proving at most one attempt. Partial proof
keeps the ledger armed and the notice visible (no verdict is honest while
another interrupted attempt may still commit); the ledger empties and answers
"created" only when every attempt has its own witness row, and the round-4
store-close backstop still retires any unproven remainder as "unresolved"
(round 9).

Finding 4910443049: a reopened dialog submitting during a verification reload
or after its failure hit the catalog guard (busy/loading/loadFailed), which
answered the plain advisory "failed" - retry advice - while a carried attempt
could still commit. The guard now answers the round-9 non-advisory
"unresolved" whenever the ledger is armed; the advisory "failed" stays only
for guard rejections with nothing unresolved, so the round-2 wedge contract of
`mailboxConnectGuardRejectsWhileCatalogUnavailable` is unchanged.

Oracle: `mailboxConnectTwoInterruptedSameAddressAttemptsSettlePerAttempt` and
`mailboxConnectGuardRejectOverPendingAttemptIsUnresolved`
(`native-controller-inbox-test.cpp`) - both RED at exactly the claim asserts
(the first row cleared the tracking and answered "created"; the loading-guard
rejection answered "failed"), green on the fix. The round-11 witness
`mailboxConnectSameAddressResubmitKeepsReconcileArmed` encoded the old
single-slot settlement and was re-tuned to the per-attempt contract (one row
keeps the ledger pending, two rows close "created"). Whole
native-controller-inbox group green solo (83 functions, 0 failed, 70 s); the
mail-connect window family (10 cases in native-mail-test, display :31) green
with 0 failures.

## Fix round 16 (exordy mediums 4911124385, 4911124396 on head 446d5d2f)

Finding 4911124385: the form-validation rejection (bad address, blank
password, empty hosts) answered the advisory "failed" before the catalog
guard and before the same-address logic, so an invalid submit while an
interrupted attempt was unresolved told the user to "check the settings and
try again" even though nothing was dispatched and the carried POST could
still commit - the same duplicate invitation round 15 closed for the catalog
guard. The invalid-form branch now mirrors the guard verdict: the advisory
"failed" only with an empty ledger, the non-advisory "unresolved" while any
attempt is tracked. The ledger itself is untouched by the rejection.

Finding 4911124396: the round-15 ledger kept its consumed-witness id set local
to one settle call. A later catalog read that still listed the same single
late-commit row could re-match it as the witness of the next remaining
attempt, so one observed commit retired two interrupted POSTs and the second
attempt's possible late commit went untracked again. Consumed witness ids are
now persisted (into m_connectAccountedIds) at every partial settlement and
stay excluded until the ledger retires, where the full-settle and reset paths
clear them together with the ledger.

Oracle: `mailboxConnectInvalidFormOverPendingAttemptIsUnresolved` and
`mailboxConnectWitnessRowCannotRetireTwoAttemptsAcrossRepeatedReads`
(native-controller-inbox-test.cpp) - both RED at exactly the claim asserts
(the invalid submit answered "failed"; the repeated read answered "created"
after retiring the second attempt on the already-used row), green on the
fix; the second oracle keeps a positive control (B's own late commit still
closes "created"). Whole native-controller-inbox group green solo (85
functions, 0 failed, 73 s).
