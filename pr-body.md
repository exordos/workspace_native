Closes #1058

## Problem

In the published 0.59.2 build every switch between already-loaded Mail folders
replaced the list with a spinner for ~10 s: `selectFolder()` always entered the
`loading` state and re-paginated the whole unfiltered
`/api/workspace/v1/mail/messages/` collection (the schema exposes no folder
filter) before presenting any rows.

## Reference contract

The Electron reference ships a static Mail demo (no live folder switches to
measure; issue #1058 "Web and design" section), so the contract is the issue's
acceptance list: known rows paint promptly on repeated switches even while a
later network page is deliberately delayed, the selected folder and visible
rows stay in sync, a reply for a previous folder cannot overwrite the visible
folder, and the completed refresh reconciles changed rows. Account/project
isolation, the error + Retry behavior and the #1036 partial-list notice are
preserved.

## Fix

`MailStore` keeps a per-folder snapshot (`FolderSnapshot{rows, truncated}`) of
the last complete view, captured when a folder's message traversal (and, on a
drafts folder, the #1047 drafts merge) completes:

- `selectFolder()` paints the snapshot synchronously - the state stays
  `ready`, no spinner replaces a loaded list - and dispatches a background
  revalidation. A revalidation that fails lands nothing: the known rows stay
  on screen (same philosophy as the drafts-outage rule).
- `refresh()`, the Retry control and post-action reloads deliberately do NOT
  serve the snapshot (`allowSnapshot=false`): they keep the spinner until
  fresh rows land, so a `ready` state never reports pre-action rows.
- Replies for a previous folder are dropped by the existing request-token
  guard; the snapshot map is cleared in `reset()`, so a different account or
  project can never paint another mailbox's rows.
- First visits (no snapshot yet) keep the existing loading/empty/error paths
  untouched.

## Test evidence

New window-layer witness `cachedFolderSwitchPaintsKnownRowsWhileRefreshIsHeld`
drives the visible `mailFolderRow-*` controls with a paginated workspace
fixture and a deferred page (mock `defer`, no sleeps):

- the known inbox rows (and no `mailLoadingState` spinner) stay usable while
  the refresh page is held;
- a rapid round trip paints Archive's known rows immediately and keeps them
  in sync with the selection;
- releasing the held inbox reply afterwards cannot overwrite the visible
  Archive rows;
- a completed refresh reconciles a row that appeared meanwhile
  (`mailMessageRow-*` appears after the release).

Measured: RED at the spinner assert (`QCOMPARE(state, ready)`,
native-mail-test.cpp:970) before the fix; green solo x3 (0.65 s); whole
`native-native-mail` group green solo x2 (12.6 s against its 45 s ceiling).
The pre-fix whole-group baseline was re-measured green x2 on this host to
attribute the intermediate failures to an early variant of this fix (the
snapshot briefly served the refresh path too), which the `allowSnapshot`
gate removes.

## Live verification

PASS (2026-11-30, :31 Xvnc, lane build `build/gate/workspace-native` with this
fix, live account mailbox: INBOX 193 unread, GitHub 9845, paginated).
Timed folder round trip through the visible UI (script
`~/dev/qa/mail_roundtrip_1058.py`, evidence `~/dev/qa/evidence/1058/rt2/`,
oracle: click -> first frame where the destination folder's own content is
on screen, 60-150 ms screenshot polling):

| Trip | INBOX -> Archive | Archive -> INBOX |
| --- | --- | --- |
| 1 | 0.094 s | 0.174 s |
| 2 | 0.065 s | 0.096 s |
| 3 | 0.075 s | 0.099 s |

Settled (list static) at 0.22-0.34 s every time. Compare issue #1058's
published-0.59.2 baseline: 10.42-11.42 s per switch. Final frames confirm a
populated INBOX row set after the round trips (no spinner, no empty-state)
and the folder selection stays in sync with the painted rows
(`rt2_inbox_proof.png`).

