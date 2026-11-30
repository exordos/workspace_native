# Outgoing delivery status slot (issue #1091, part of #1087)

Reference contract measured in `workspace_ui` at
`ffac91ae1ed3d8776e8ff20ebe459706744fe09d`:

- `packages/web/src/applications/messenger/features/timeline/workspace-message-outgoing-delivery-indicator.ui.tsx`
  renders the per-bubble delivery state: while `status === "sending"` a 12 px
  `Icon name="more"` sits inside a 14 px (`size-3.5`) slot coloured
  `text-text-muted`; on `status === "failed"` a `text-danger` affordance is
  shown with the error (or `message.notDelivered`) as title. The indicator is
  wired from `workspace-message-bubble-presentation.ui.tsx` next to the row
  time.
- Layout approach follows Telegram Desktop `BottomInfo`:
  `countOptimalSize` (history_view_bottom_info.cpp:594-604 at c73cc479)
  reserves a fixed width for the status icon so paint-time icon swaps never
  change the line geometry.

## Native design

- Every outgoing row in the message list reserves a fixed status slot of
  **14 px width x 16 px height** immediately left of the bubble timestamp
  (4 px gap). The reservation is added to `footerPreferredWidth` for own rows
  in the delegate (`Main.qml`), so the bubble width never depends on the
  current status: the slot geometry delta across `sending -> sent -> failed`
  is 0 px by construction, and status changes cannot shift history.
- Slot states (objectName `message-status-<uuid>`, `statusState` property):
  - `sending` - the row is the durable/optimistic outgoing send for the open
    conversation (`controller.outgoingSend` / encrypted pending send matches
    the row id and carries no error): clock glyph (`schedule.svg`), tint
    `text-muted`.
  - `failed` - same match with a non-empty error: `warning.svg`, tint
    `root.colors.danger`.
  - `sent` - any other own row: `check.svg`, tint `text-muted`.
- The optimistic footer bubble (`outgoingPresentationBubble`, encrypted
  conversations) gained the same bottom meta row (time + slot):
  `encryptedOutgoingPresentation` additionally exposes a display-formatted
  `createdAt`. A plain optimistic bubble is deliberately NOT introduced:
  #1090's pinned contract forbids any history shift while a send is pending,
  and a footer bubble inside the followed content moves the tail (#1090's
  witness reproduced exactly that: last-row scene y 123 -> 139). The plain
  pending status stays on the #1090 overlay panel until #1092 moves its
  actions to the outgoing message context menu.
- The composer-side `pendingOutgoingStatus` panel stays in place in this
  subtask: Check status / Retry / Discard actions move to the outgoing
  message context menu in subtask #1092, and only then is the panel removed.

## Deviations recorded

- Read receipts (two check marks) are NOT shipped: the native message parsing
  receives no per-message read signal for own messages from the server, per
  the parent issue #1087. The slot geometry can host the read state later
  without any layout change.
- The `sent` single check follows the parent contract (Telegram-style one
  check after send confirmation) even though the reference indicator renders
  nothing for the confirmed state; the reserved width makes this difference
  purely a glyph, not geometry.
- The reference uses the `more` ellipsis glyph while sending; the parent
  contract asks for a clock, so `schedule.svg` is used.
- Accessible names/tooltips for the slot (reference `title`/`aria-label`) are
  deferred to #1092 together with the context-menu actions so the ru catalog
  is touched once.
- Call-card and key-control rows do not paint the slot.

Figma token is unavailable on this host (401) - mockups not consulted; the
oracle is the reference source at the sha above (house precedent #986 note).

Test: `NativeWindowTest::outgoingStatusSlotKeepsGeometryAcrossSendStates`
(native-window group) pins slot width, the 0 px bubble/viewport delta across
`sending -> failed`, and full geometry return after discarding the failed
send.
