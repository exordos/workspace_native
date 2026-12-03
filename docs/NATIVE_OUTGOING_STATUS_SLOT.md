# Outgoing message feedback

An outgoing message preview pulses the bubble background between 6% and 46%
accent opacity while Workspace is waiting for send confirmation. Text and
timestamp stay still.
With reduced motion enabled, the preview uses a steady accent highlight.
The preview exposes the pending state to assistive technology.

During an ordinary send via Enter or the send button, the button pulses until
the message reaches the timeline. If realtime delivers it before its confirmation read,
the pulse moves to that row. The floating recovery dock (#1090) shows failed
sends and exposes their actions. Its preview uses the captured send intent so
the retry payload stays stable during edits.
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

The Linux window tests hold a send response and check that the send button
pulses, the history and composer stay in place, and the confirmed bubble
appears once. They also verify the reduced-motion highlight. The recovery
tests cover retrying the original payload after editing the draft. The encrypted UI test covers
pending, confirmed and failed previews with the existing encrypted fixture.
