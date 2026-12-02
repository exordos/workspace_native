# Topic history preload + swap-on-ready (issue #718, slice 2)

Status: implemented on `cassi/topic-history-sidebar-stability`. Companion to
`docs/NATIVE_DESKTOP_HISTORY_PREFETCH.md` (older-page prefetch) and the slice-1
sidebar sort-key fix.

## Contract (issue #718 acceptance)

- A bounded background preload warms a small message-count slice for every
  accessible populated topic (message COUNT selection, so a months-old topic
  stays warm; freshness never excludes a topic).
- Switching to a prepared topic makes its own rows available for layout
  immediately. During a verified opening, the message pane publishes the
  first positioned frame after resolving the unread or remembered anchor.
  Saved history remains available while the cache is marked stale.
- Existing history pagination and NativeCache budgets are unchanged.

## Design decisions (fix round, after the slice-2 CI regression)

1. The prepared slice is provisional. `selectTopic` may publish its rows
   (and the older-page marker the slice legitimately carries), but it does NOT
   set `historyVerified`. Verification stays owned by the page commits of the
   current selection, so:
   - the stale-cache verdict still fires when a saved page expired and the
     revalidation fails (a swap frame must never mask `cacheStale()`);
   - cache-protected mutations keep waiting for the verified page.
2. The reload after a swap runs the normal `loadMessages()` path (saved-page
   shortcut included), not a forced latest-page request. A `m_preparedSwapActive`
   flag lets the first verified page of the selection overwrite the swap frame
   (`fresh` gate and cached-hydration gate). This preserves the pre-existing
   contracts:
   - warm navigation over verified saved pages issues no extra HTTP;
   - the older-page marker of the fresh/hydrated page is what `canLoadOlder()`
     and auto-paging observe (a boundary-free latest reload had dropped it and
     stalled older-page loading, `scrollNearTopAutoLoadsOlderPages` family).
3. Slice lifetime equals saved-page lifetime, never longer. The prepared slice
   is a cached history page, so `invalidateCache`/`staleCache` for the History
   kind drop it with the same (stream, topic) scoping (`dropTopicSlices`).
   Without this, reopening a topic after a confirmed delete resurrected the
   deleted row from the stale slice (red `deletedPeerMessage...`).
4. A trimmed slice never carries the older-page marker. The marker describes
   what lies beyond the FULL window; `rememberTopicSlice` keeps it only while
   the slice holds every row of the window, otherwise older reads would
   silently skip the dropped rows.
5. Sweep scope and determinism. The sweep is scheduled only from the verified
   topic-catalog commit (never from `stateChanged`), concurrency 2, page size 5,
   map budget 64 topics, and each topic is fetched at most once per session
   (skipped set on empty/error). It ships enabled (product default), but the
   exact-request pins in the test harnesses make it non-deterministic where
   they count `/messages/` traffic, so:
   - `support/native-test-harness.h` turns the sweep off for controller
     fixtures (`setTopicPreloadEnabledForTest`); the two sidebar sweep cases
     opt back in;
   - window cases that pin exact page traffic disable it on their local
     controller.
6. Tests that used "rows appeared" as the wait for the verified page must now
   await the async verdict itself (`historyCommitRevision`, `cacheStale()`),
   because the swap frame shows rows earlier than the commit that used to be
   the earliest observable moment. Expectation values were not loosened, only
   the wait points moved onto the commit/stale signals.

## Seams (test-only)

- `hasPreparedTopicSlice(topicUuid)` - slice warmed for the topic.
- `setTopicPreloadIntervalMsForTest(ms)` - compress the sweep pacing.
- `setTopicPreloadEnabledForTest(bool)` - deterministic fixtures (default ON).

## Bounded windows for reopened topics

A topic opened in the foreground retains up to 50 parsed messages for its
next selection. A successful around-message lookup retains up to 50 rows
centered on the anchor where possible. Background warming still fetches five
rows. Recently used previews share a 64-topic limit. Encrypted windows are
excluded. A retained window can paint the first frame while the normal cache
and network path verifies the selected topic. A preview boundary alone does
not cause a network walk back to the oldest preview row.

Across conversation routes, the Qt Quick list clears and appends rows in
batches. In the same conversation, page insertion and UUID reconciliation
continue to preserve existing delegates and the scroll anchor.

Forced geometry settling walks instantiated delegates, so its iteration count
stays tied to the visible region and delegate buffer as loaded history grows.

Reselecting the active topic keeps its history, pending requests and reading
position. The sidebar click can still return from another content surface to
the conversation and cancel a separate pending topic lookup. A topic whose
catalog has not been verified can still retry the catalog request. For a
different topic, the outgoing position is captured
once from instantiated rows, and the incoming position is resolved separately.

During topic navigation, the paging controls retain their layout space until
the destination's history and opening position are ready. An in-flight page
disables paging without collapsing its control. The chat delays its loading
label by 150 ms. Saved history can still be read while revalidation
runs, once its initial layout has settled.

The opening position is resolved from the accepted page while the provisional
layout is hidden. Before revealing the destination messages, the list measures
their position with the destination's paging controls in place. If saved
history was already shown for this opening, it stays visible through
revalidation. A late failure schedules the fallback page even when the
existing notice and viewport size stay the same.

A switch during a same-topic update saves the captured reading position before
the view is replaced. When a realtime notification produces the same rendered
rows and paging state, the list keeps its position and existing delegates.
Avatars follow the actual row and viewport geometry during restoration, so
an avatar stays visible while its message stays in view.
