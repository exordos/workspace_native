# Outgoing message feedback

An outgoing message preview pulses the bubble background between 6% and 46%
accent opacity while Workspace is waiting for send confirmation. Text and
timestamp stay still.
With reduced motion enabled, the preview uses a steady accent highlight.
The preview exposes the pending state to assistive technology.

Ordinary sends show the preview in the existing floating dock above the
composer (#1090). If the realtime event arrives before the confirmation read,
the pulse moves to the existing history row. The preview uses the captured
send intent, keeping its contents and the retry payload stable during edits.
Encrypted sends pulse their existing optimistic bubble while the send is
pending. A failed send gains a red outline. The outline stays around the
message during a retry, with the background pulsing while the request runs.
Check status, Retry and Discard remain in the pending message's context menu
(#1092). The plain dock and encrypted optimistic bubble retain their keyboard
and assistive-technology actions. A confirmed bubble shows its timestamp and
uses the ordinary background.

The timestamp width determines the space reserved in the last paragraph and
alongside footer reactions. Right-to-left paragraphs use the footer. The
selectable body contains only whitespace in the reserved area.

The Linux window tests hold a send response and verify the actual change in
background opacity, the reduced-motion highlight, the stationary viewport
and composer, and the confirmed bubble. The recovery tests cover retrying
the original payload after editing the draft. The encrypted UI test covers
pending, confirmed and failed previews with the existing encrypted fixture.
