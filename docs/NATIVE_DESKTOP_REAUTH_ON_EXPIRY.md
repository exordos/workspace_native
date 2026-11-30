# Mark reauth-required on idle and token expiry (part 2 of #1067)

Status: design + controller wiring in this change (detector layer).
Issue: #1071 (parent #1067). Ledger part:
`docs/NATIVE_DESKTOP_REAUTH_SESSION_LEDGER.md` (#1070, landed).
Reference: `workspace_ui` `ffac91ae1ed3d8776e8ff20ebe459706744fe09d`,
`packages/web/src/widgets/layout/layout-auth-guard.hook.ts`.

## Why

Today both idle paths wipe the user: the inactivity guard expires through
`NativeController::logout()` (`native-controller.cpp:10816`, wired per #165)
which forgets the account and wipes credentials and the storage scope
(`logout()` -> `cache->forgetAccount(...)`, `native-controller.cpp:13324-13335`),
and the token-expiry timer in `Session` calls `fail("Your session has expired.
Sign in again.")` (`session.cpp:56-60`), which drops the live session the same
way. The reference client instead calls `requireReauthorization(accountId)`
when the idle deadline passes (layout-auth-guard.hook.ts `:51-63`): the account
keeps every credential and its data scope and only gains the ledger flag that
part 1 (#1070) persists. Re-entering the password restores the session with the
cached conversation data intact.

## Reference contract (workspace_ui ffac91ae)

`layout-auth-guard.hook.ts`:

- Activity writes are throttled: `ACTIVITY_WRITE_INTERVAL_MS = 30_000` (`:10`);
  a persisted value is only rewritten once `lastActivityAt - persistedAt`
  crosses it (`:84`), and persist also runs on `visibilitychange`/`pagehide`
  and on teardown (`:43-50`, `:93-95`, `:104`).
- The key is `workspace-auth-last-activity-at:` + `workspaceRuntimeOwnerKey(session)`
  (`:31`); a non-finite or non-positive stored value reads as 0 (`:12-20`).
- The first deadline seeds from `max(persistedAt, session.authorizedAtMs)`
  falling back to now (`:34`), so a restart does not silently buy a fresh
  timeout, and an account authorized after the stored activity is not expired
  early.
- Deadline expiry calls `requireReauthorization(accountId)` for the CURRENT
  selection only (`:51-63`; selection identity is re-checked on every fire).
- Power resume re-arms/re-checks immediately (`onPowerResume(reschedule)`, `:96`).
- The stored per-account state (`workspace-auth.model.ts` `:280-299`, part 1)
  keeps the stored session data untouched; only the flag moves.

## Native design

Files: `packages/native/src/native-controller.{h,cpp}`,
`packages/native/src/native-auth-guard.{h,cpp}`, `packages/native/src/session.{h,cpp}`.
No UI (the "Sign in again" form is #1072).

### 1. Guard expiry marks instead of signing out

`NativeController::requireCurrentSessionReauthorization()` (new): resolve the
current remembered account (`Session::savedAccountId()`), mark it
reauth-required through the same vault seam `logoutWorkspaceSession()` uses,
then retire the live runtime through `Session::detach()` - the existing
no-wipe teardown (used by the Add-server/detach paths at `:11098`/`:13153`).
Unlike `logout()` it performs no `cache->forgetAccount`, no secret removal and
no scope deletion: the ledger row flips one flag and everything else survives
byte-intact (contract difference pinned by the acceptance tests). A guard or
token expiry for a session with no remembered account (anonymous/public flows)
keeps the legacy full-sign-out behaviour - there is no ledger row to mark.

The wiring at `native-controller.cpp:10816` becomes
`m_authGuard->setExpiryAction([this] { requireCurrentSessionReauthorization(); })`.

### 2. Token-expiry timer marks instead of dropping

`Session` gains a `reauthOnExpiry` mode toggle (default off, controller turns
it on when the live session has a remembered-account row). The expiry timer
callback (`session.cpp:56-60`) consults the toggle: with the mode on it emits
the existing session-retirement signal through the same detach path without
`fail(...)`; with it off behaviour is byte-identical to today (public sessions,
window fixtures). The controller observes the retirement exactly like the idle
guard and runs item 1.

### 3. Last-activity persistence in `NativeAuthGuard`

Optional seam on the guard (it owns the deadline; the controller owns scope):

    void setActivityPersistence(std::function<qint64()> readMs,
                                 std::function<void(qint64)> writeMs);

- The controller wires read/write to `QSettings` under
  `workspace-auth-last-activity-at:<ownerKey>` in the same private per-owner
  store the session vault metadata uses, ownerKey being the verified owner the
  controller already tracks (`m_sessionGenerationOwner`).
- On `setSessionActive(true)` the guard seeds its deadline from
  `max(readMs(), authorizedAtMs) + timeout` (reference `:34`); `authorizedAtMs`
  is passed with the activation (ledger field from part 1).
- Activity writes follow the reference throttle: in-memory deadline always,
  persist only when the stored value lags by >= 30000 ms, plus persist on
  session deactivation and window-visibility loss (reference pagehide/visibility).
- A fired deadline never blocks the app: the guard fires once (as today) and
  the mark/detach in item 1 disarms it through `signedOut`.
- Power resume: the controller already consumes `PowerWatcher::resumed`
  (`native-controller.cpp:3549+`); the same handler now also re-checks the
  guard deadline (`noteResumeCheck()` -> immediate `schedule()` + fire if the
  deadline passed while suspended), mirroring `onPowerResume(reschedule)`.

### 4. Reauthorize plumbing on successful login

The controller gains an explicit reauth target (set by the #1072 form; tests
drive the seam directly):

- A successful credential login whose verified owner equals the reauth target
  calls `restoreReauthorizedSession(id)` (part 1 seam: clears the flag, stamps
  `authorizedAtMs`), re-arms the guard from the fresh authorization, and the
  owner's cached data scope opens through the existing cache-open path without
  a re-bootstrap (the scope was never deleted by item 1, so bootstrap is a
  no-op read).
- A successful login whose verified owner differs from the reauth target does
  not authenticate: the controller reports the `reauthDifferentUser` result on
  the login completion (reference `reauthDifferentUser` signal value) and
  leaves the ledger untouched. With no target set, logins behave exactly as
  today.

## Acceptance -> tests (native-native-controller group)

1. `reauthGuardFireMarksOnlyCurrentAccountAndKeepsScope`: two remembered
   accounts; drive the guard clock past the deadline; assert the current row
   carries `reauthRequired`, the other row stays unflagged, the secret store
   recorded no write/remove (in-memory fake counts operations) and the cache
   directory still holds the owner's rows (no `forgetAccount` ran).
2. `reauthTargetRestoredLoginClearsFlagAndReopensCachedScope`: mark an account,
   set it as reauth target, complete a credential login for its own user;
   assert `reauthRequired` false, `authorizedAtMs` bumped, and the cached
   conversation opens with zero new bootstrap requests (traffic pin).
3. `reauthTargetRejectsDifferentUser`: mark account A, target A, log in as
   another user; assert the completion carries `reauthDifferentUser`, A keeps
   its flag and `authorizedAtMs`, and no session became authenticated.

## Item 3: last-activity persistence and power-resume re-check

The reference keeps the inactivity baseline in `localStorage` under
`workspace-auth-last-activity-at:<ownerKey>` (layout-auth-guard.hook.ts:30):
the mount baseline is `max(persistedAt, session.authorizedAtMs) || now`
(hook:31-32), gestures are re-stored at most every `30000` ms (hook:10, 84-85),
the effect mount/teardown and visibility-change points persist the delta
(hook:87-90, 92, 109), and a power resume re-checks the deadline without
extending it (hook:101).

Native shape (native-auth-guard.cpp + the controller wiring):

- `NativeAuthGuard::setLastActivityPersistence(readMs, writeMs)` - the guard
  owns the deadline math, the write interval and the persist points; the
  embedder owns storage. The controller wires QSettings as the native
  localStorage, using the literal key above with `ownerKey()`; empty owner
  keys (window fixtures without a verified identity) skip persistence.
- `NativeAuthGuard::setActivitySeedMs(authorizedAtMs)` - the current
  saved-account row's `authorizedAtMs`, set by the controller just before
  `setSessionActive(true)` so the arm uses the reference baseline. An expired
  carried deadline fires the reauth at mount, matching the reference's
  first `checkDeadline` at mount.
- `NativeAuthGuard::recheckDeadline()` - wired to `PowerWatcher::resumed`
  before the realtime-reconnect gating: a deadline that passed during suspend
  marks the account reauth-required immediately; a live deadline is only
  rescheduled.

Preexisting semantics kept: a preset change while armed still re-arms from
`now` (the pinned `presetChangeRearmsTheLiveDeadlineImmediately` contract).

Tests: `persistedActivityArmsDeadlineFromCarriedBaseline`,
`authorizedAtSeedOverridesStalePersistedActivity`,
`carriedDeadlineAlreadyExpiredFiresAtMount`,
`powerResumeRechecksExpiredDeadline`,
`powerResumeLeavesLiveDeadlineUntouched` (native-auth-guard group) and
`reauthGuardLastActivityPersistsPerOwnerAcrossLifetime`
(native-native-controller group).

## Out of scope (sibling parts)

- #1072: the "Sign in again" form, its routing and the user-facing copy of
  `reauthDifferentUser`.
- Any change to `logout()` semantics or the scope directory layout.
