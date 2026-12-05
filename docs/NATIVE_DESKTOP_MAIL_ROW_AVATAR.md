# Mail list row avatar (native) — #1276, part of #1246

Status: implemented in lane `cassi/mail-row-avatar-1276`.
Reference: `workspace_ui` @ `ad280b0294f45616babb7bfd1e32a0fc144e1179`.

## Reference contract

- `packages/web/src/shared/ui/avatar/avatar.tsx` — `Avatar` base classes:
  `rounded-full bg-bg border border-border-subtle font-semibold text-text-primary`,
  size `sm` = `w-8 h-8 text-xs` (32 px, 12 px text).
- `packages/web/src/applications/mail/features/mailbox/mail-message-row.ui.tsx:29-38,82-84`
  — initials are derived from the sender AFTER the blank-field fallback:
  first code point of each of the first two whitespace-separated words,
  uppercased per locale (`split(/\s+/, 2)` + `toLocaleUpperCase`).
- `packages/web/src/applications/mail/features/mailbox/mail-list.css:34`
  — avatar column is `2rem` (32 px) in the row grid.

## Native design

New page-local component `MailRowAvatar` in `packages/native/qml/NativeMailPage.qml`
(the sidebar account avatar keeps the existing tone-based `MailAvatar`, whose
contract is `mail-sidebar.ui.tsx:97-102` and is pinned by
`accountAvatarToneMatchesReference` in `native-mail-test`).

- 32 px round `Rectangle`, `color: colors["bg"]`,
  `border.width: 1`, `border.color: colors["border-subtle"]`.
- `initials` readonly property mirrors the reference derivation
  (first code point of each of the first two words, `toUpperCase()`); the
  delegate passes `messageRow.displaySender`, so the blank-sender fallback
  row renders `US` / `НО` exactly like the reference fallback-first order.
- Initial text: 12 px `Font.DemiBold`, `colors["text-primary"]`
  (text-xs font-semibold text-text-primary).
- Per-row test handle `mailRowAvatar-<uuid>` on the instance.

## Deliberate deltas

- **No photo variant.** The mailbox wire DTO (`shared/api/mail-resource.types.ts`
  `WorkspaceMailMessageDto`, #1274 evidence) has no sender avatar URL field;
  the reference populates `senderAvatarUrl` only in story fixtures, so on
  real traffic the reference always renders initials. Inventing a wire key
  is out of scope.
- **Thread badge deferred (wire-blocked).** The reference row shows a
  `threadCount > 1` badge (`mail-message-row.ui.tsx:88-96`), but
  `threadCount` likewise exists only in fixtures — no DTO field (#1274).
  The badge ships when the backend adds the field; recorded as the remaining
  half of #1276.
- `toUpperCase()` (Qt JS Unicode-correct) instead of locale-keyed
  `toLocaleUpperCase(locale)`; identical for the shipped locales (en/ru).

## Verification

- Window case `mailRowAvatarMatchesReferenceInitialsAndSurface`
  (en/ru data rows) in `native-window-test`: per-row pins on initials text
  (`BB`, `PT`, fallback `US`/`НО`), 32 px geometry, surface == `bg` token,
  border == `border-subtle` token at width 1, collected as a deviation list
  so every failing row is printed in one run.
- Sidebar tone-avatar regression is impossible by construction: the shared
  `MailAvatar` component is untouched.
