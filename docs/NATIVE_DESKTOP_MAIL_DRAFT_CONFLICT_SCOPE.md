# Mail draft conflict resolution scoped to the owning composer (issue #1359)

Bug-fix design for the #1258 draft conflict panel (first landed in
`docs/NATIVE_DESKTOP_MAIL_WORKSPACE.md`, section "Footer, send phases and draft
conflict"). The panel and the store baseline shipped with the last-saved draft
as their only anchor, so a conflict for draft A could surface in a composer
editing a new message or draft B, and resolving there rewrote unrelated text
(issue #1359).

Reference baseline: `workspace_ui ad280b0294f45616babb7bfd1e32a0fc144e1179`.

## Reference oracle

`packages/web/src/applications/mail/model/drafts/mail-drafts.model.ts`:

- Conflict state lives **on the draft record**, not on a store-global slot:
  `readonly conflict?: WorkspaceMailMessageDto` per draft (`:61`), written only
  through `conflict: (uuid, message) => ...` which looks the draft up by uuid
  and persists `{ ...draft, conflict: message }` (`:236-238`).
- Resolution takes the owning composer's draft uuid:
  `resolveConflict(uuid: string, choice: "local" | "server")` (`:711-729`) reads
  `draft.conflict` of **that** draft, bails (`return false`) when the draft or
  its conflict is absent, and for `"server"` replaces that draft's fields with
  the remote copy and clears `conflict`. A composer that is not editing the
  conflicting draft can resolve nothing.

## Native design

Keep the single store-level conflict slot (native observes divergence while
refreshing the drafts folder, `observeDraftConflictRow` already keys the match
on the saved baseline uuid `m_draftBaseUuid`), but make the uuid an identity
that both the UI and the store must match — mirroring the reference
draft-keyed contract:

1. Store gate (`src/mail-store.cpp`):
   `resolveDraftConflict(const QString &draftUuid, bool useServer)` - the UUID
   of the draft the calling composer is editing. The method is a no-op unless
   `m_draftConflict` is non-empty and its `uuid` equals `draftUuid`. An empty
   `draftUuid` (new message) can therefore never match, because a conflict row
   always carries a real draft uuid. Keep-my-version / use-server semantics for
   the matching owner are unchanged.
2. Owner-carrying signal: `draftServerDraftChosen(const QString &draftUuid,
   const QString &subject, const QString &body)` (uuid first). Only the compose
   session whose `draftUuid` equals the emitted uuid replaces its fields - the
   existing consumer leg had no identity check and could rewrite any composer
   that received the signal.
3. UI gate (`qml/NativeMailComposeDialog.qml`): the conflict panel is visible
   only when the conflict uuid equals `dialog.draftUuid`; both resolution
   buttons pass `dialog.draftUuid` to the store. The `draftServerDraftChosen`
   handler replaces subject/body only for the matching `dialog.draftUuid`.
4. Retirement: the store already clears the conflict on the next successful
   save (`finish()` sets `m_draftConflict = {}`), so switching the composer to
   another draft and saving retires stale state; while unsaved, the uuid gates
   above keep it invisible and inert for every other composer.

## Acceptance mapping (issue #1359)

- "A's panel absent in a new/B composer; no resolution can change it":
  UI uuid gate hides the panel for `dialog.draftUuid != conflict uuid`; store
  gate makes a mismatched `resolveDraftConflict` a no-op. Pinned by store test
  `draftConflictResolutionRequiresOwnerMatch` and window case
  `mailDraftConflictPanelScopedToOwningComposer`.
- "Opening A shows its own conflict; use-server changes only A's editor":
  matching uuid shows the panel; the consumer leg replaces subject/body only
  when the emitted uuid equals the dialog's. Pinned by
  `draftConflictTracksServerDivergence` (updated to the owner-passing
  signature) and the same window case.
- "Pending refresh cannot deliver a resolution to an unrelated editor": the
  consumer leg and the store gate both require the live uuid match at
  delivery/apply time, so a late reply for A lands nowhere while B is open.
