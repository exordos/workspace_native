# Reauth-required session ledger (part 1 of #1067)

Status: implemented in this change (ledger layer only).
Issue: #1070 (parent #1067). Reference: `workspace_ui`
`ffac91ae1ed3d8776e8ff20ebe459706744fe09d`,
`packages/web/src/entities/workspace-auth/workspace-auth.model.ts`.

## Why

An expired or idle-invalidated Workspace account is today answered with a full
sign-out: credentials and the owner's storage scope disappear, and the user
re-enters everything. The reference client instead marks the account
`reauthRequired` in the remembered-accounts ledger, keeps every credential and
scope byte-intact, and lets a lightweight reauth form (`restoreReauthorizedSession`)
bring it back. This change ships only the ledger; the idle/token-expiry
detector (#1071) and the "Sign in again" form (#1072) are the sibling parts.

## Reference contract (workspace_ui ffac91ae)

- `StoredWorkspaceAuthState` splits remembered state into `sessions` plus
  `reauthRequiredAccounts` (model.ts `:45-52`, `:160-190`); each session
  carries `expiresAtMs` and `authorizedAtMs` unix-millis fields (`:32-35`).
- `requireReauthorization(accountId)` moves the account into the reauth list
  without touching its stored session data (`:280-299`).
- `restoreReauthorizedSession(accountId)` removes the reauth mark and stamps
  `authorizedAtMs = Date.now()` (`:280-296`).
- Anything marked reauth-required is excluded from the current account
  selection (`:199`, `:214`) - the scope-preserving difference from logout.

## Native design

Files: `packages/native/src/session-vault.{h,cpp}`,
`packages/native/src/workspace-sessions.{h,cpp}`. No UI, no auth-guard wiring.

- `SavedAccount` gains `reauthRequired` (bool), `expiresAtMs` and
  `authorizedAtMs` (qint64 unix millis, 0 = unknown). The fields persist in
  the private per-account metadata INI next to the existing identity keys, so
  the ledger survives an app restart. `save()` carries them through unchanged
  (`normalizedAccount` preserves unknown members of the struct).
- `SessionVault::markReauthRequired(accountId)` sets the flag on one account,
  persists the metadata and emits `accountsChanged`. It performs no secret
  store operation at all: no refresh-token rewrite, no removal, no scope
  directory deletion (that is the contract difference from `logout()`).
- `SessionVault::restoreReauthorizedSession(accountId)` clears the flag and
  refreshes `authorizedAtMs` to the current UTC millis, persisted.
- Both operations refuse unknown or forgetting-in-progress accounts with the
  standard "no longer available" error text, mirroring `setCurrentAccountId`.
- `WorkspaceSessions` (the controller-side multi-account manager) forwards
  both seams 1:1 for the sibling lanes (#1071 detector, #1072 UI) so they never
  reach into the vault directly.

## Acceptance -> tests

Session-vault ledger cases (`session-vault-test.cpp`, headless group):

1. `markReauthRequiredPersistsFlagAndLeavesEveryOtherAccountIntact` - flag on
   A only, survives a vault reopen on the same file, secret-store saw no
   remove/rewrite, B untouched (acceptance 1).
2. `restoreReauthorizedSessionClearsFlagAndStampsAuthorizedAt` - flag clear,
   `authorizedAtMs` refreshed and persisted (acceptance 2).
3. `reauthLedgerMetadataSurvivesRoundTrip` - `expiresAtMs`/`authorizedAtMs`
   values come back byte-exact (acceptance 3).
4. `reauthLedgerOperationsRejectUnknownAccounts` - error contract.

Ledger-coordination contracts (exordy findings on PR #1076, fix round):

5. `savingAnExistingAccountPreservesPersistedReauthLedger` - `save()` owns
   identity and credential only: committing a save for an existing account
   always inherits that row's `reauthRequired`/`expiresAtMs`/`authorizedAtMs`
   from the current in-memory ledger, so an identity-fields save can never
   erase a persisted mark.
6. `inFlightSaveAndReauthMarkBothCommitWithoutSupersede` - the ledger API does
   not revision-fence saves (fencing after the credential write already landed
   would report a false "superseded" while the credential changed anyway).
   A save in flight while `markReauthRequired` runs commits fully, then the
   mark survives through the inheritance in contract 5; both operations
   report their real outcome.
7. `metadataWriteFailureKeepsPreviousLedgerFileIntact` - `writeMetadata` is
   all-or-nothing: the table is staged in `<file>.new`, permissions are
   tightened there, and only then is the live file replaced atomically
   (POSIX rename; Windows two-step fallback). A sync, permission or rename
   failure leaves the previous ledger byte-identical on disk, so the failed
   operation can never leave the persisted ledger ahead of the rolled-back
   in-memory state. Exercised through the
   `setFailMetadataPermissionsForTest` seam.

Controller-side seam (`native-controller-sessions-test.cpp`):

8. `sessionSwitcherForwardingSeamsPersistLedgerState` - `WorkspaceSessions`
   forwarding marks and restores through the shared vault (seam contract).

Secure-store ledger cases: none exist today for the vault metadata, so the
acceptance lives in the headless groups above; the secure-store platform
group is unaffected (no keychain behavior changed).

## Out of scope (sibling parts)

- #1071: mark the account when idle/token expiry proves renewal is dead.
- #1072: the "Sign in again" reauth form and its routing.
- Any change to `logout()` or the scope directory layout.
