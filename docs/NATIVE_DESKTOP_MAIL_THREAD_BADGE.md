# Mail list row: thread-count badge (issue #1246)

Reference contract measured at workspace_ui `ad280b0294f45616babb7bfd1e32a0fc144e1179`:

- `packages/web/src/applications/mail/features/mailbox/mail-message-row.ui.tsx:88-96` -
  the flags cell (`mail-message-flags`, `h-7 shrink-0 items-center justify-end`, width
  `3.5rem` per `mail-list.css:25-27`) renders a `Badge` only when `threadCount > 1`
  (`threadCount ?? 0` at :41). Overrides on the default `Badge`: `h-6` (24 px),
  `min-w-6` (24 px), `px-2` (8 px inline), `text-xs` (12 px), `bg-card-bg-active`,
  `text-text-primary`; base badge contributes `rounded-full` + `font-medium`
  (`shared/ui/badge/badge.tsx` at the same sha). `formatCount(count)` without a
  display limit is the raw decimal string (`shared/lib/count-format.lib.ts`).
- Flags-cell geometry (`mail-list.css:20-24,39-46`): the cell is the last `56 px` of the
  sender column. The star control sits at cell left (`[senderEnd-56, senderEnd-28]`
  for the 28 px control) and the badge is flush with the column right edge
  (`[senderEnd-w, senderEnd]`, min width 24). With the minimum-width badge this leaves
  exactly a 4 px gap between star and badge; wider counts (3 digits) overlap the star
  hit-box by a few px in the reference itself - that behaviour is inherent to the
  source numbers and is reproduced, not redesigned.
- Wire: the production reference never populates `threadCount` (only
  `mail-workspace.fixtures.ts` / stories set the field; `MailListItem.threadCount` is
  optional at `mail-list.ui.tsx:27`). The mailbox message DTO has no thread field on the
  server, so on real traffic the reference shows no badge. Native parses the wire
  defensively: `workspaceMessage` reads `thread_count` as int with an absent-means-0
  rule, and the badge stays hidden for 0/1 - identical observable behaviour on live
  data while the component contract is ported for a future server field (same pattern
  as the #1276 photo-avatar variant: contract ported, data plumbing ready, hidden
  today).

Native mapping:

- `NativeMailPage.qml` row delegate: overlay `Rectangle` sibling of the #1277 star cell,
  `objectName: mailThreadBadge-<uuid>` (text: `mailThreadBadgeText-<uuid>`), right edge
  flush with the sender column right edge, vertically centered, radius = height/2
  (`rounded-full`), `Accessible.role: StaticText` with the count as the name.
- `MailStore::workspaceMessage` (`src/mail-store.cpp`): `threadCount` from
  `thread_count`, default 0.

Star placement correction:

- #1277 documented and shipped the star "ending 16 px before the sender column right
  edge" (`x: senderEnd - 44`). The source arithmetic (`mail-list.css:39-46`:
  `0.5rem + 2rem + 2 * 12 + senderWidth - 3.5rem`) ends the control `56 - 28 = 28 px`
  inside the column, not 16. The mismeasure was invisible until the badge (this
  issue) needed the same flags cell: with the shipped 16 px inset the star box
  penetrates the badge zone by 8 px on every hovered starred thread row (a real UX
  collision). The star overlay moves to `senderEnd - 56` (left edge), restoring the
  source computation; its 28x28 size, reveal, a11y and commit-on-reply contracts from
  #1277 are unchanged and re-pinned by the same window case.

Acceptance (`native-window-test.cpp`, window group):

- `mailThreadBadgeCountsOnlyMultipleMessages`: a row with `thread_count: 12` shows a
  24 px-tall badge of min width 24 whose text is the raw count, coloured
  `card-bg-active`, right edge flush with the sender column right edge; rows with
  `thread_count: 1` and without the field show no badge; a 3-digit count grows the
  badge past 24 px (min-w) while staying flush; the corrected star control remains
  28x28 and ends 28 px inside the sender column right edge.
