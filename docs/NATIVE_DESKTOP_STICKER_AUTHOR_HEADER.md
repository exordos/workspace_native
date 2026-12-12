# Sticker bubble: media-aligned author header (issue #1502)

## Reference contract (workspace_ui 035aecdb32595ec5042b031eb07302d93a32dc4b, upstream PR #471)

`packages/web/src/applications/messenger/features/timeline/workspace-message-bubble-presentation.ui.tsx`:

- `authorHeaderOutsideBubble = authorOutside || (stickerReference != null && authorHeader != null)` (line 856-857).
- When the header goes outside: the sticker bubble gets `!max-w-full` and its
  `maxWidth: quickActionsMaxWidth` clamp is removed (line 887-891); the header
  renders as a sibling ABOVE the bubble inside
  `flex max-w-[88%] flex-col items-start gap-1` with `maxWidth: quickActionsMaxWidth`
  (line 1069-1077). `gap-1` = 4 px vertical spacing.
- Pinned upstream by `workspace-message-list.ui.test.tsx`
  "keeps a first-in-group sticker author header outside the quick-action anchor":
  `authorHeader.closest('[data-sticker-only-bubble]')` is null and the header
  wrapper is the bubble's parentElement.

Native is a standalone product; this is a cited borrowing of the reference
media-aligned shape because upstream moved the contract (the header squeezed
into the transparent bubble is pinned to the sticker frame width, which clips
long author labels).

## Native shape (packages/native/qml/Main.qml, messageRow / MessageContentRow)

Today (tip 4ce5f7bd): for `isStickerMessage` the bubble is the chromeless frame
(`width = min(stickerView.frameWidth, 0.88 * (row.width - gutter))`,
`height = stickerView.frameHeight`, line 11624-11637) and `authorHeader`
(line 12012) is a later child of the `bubbleContent` Column, so on a sticker
row it is clamped to the bubble (= sticker frame) width and stacks after the
sticker - the defect this issue records.

Change (incremental, same structures):

- `messageRow.stickerHeaderOutside = isStickerMessage && authorHeader.visible`
  (the header's own visibility condition is reused verbatim:
  `!keyControl && !externalAuthor && groupFirst && (!own || displayedTopic)`).
- The `bubble` rectangle becomes the reference wrapper column for stickers
  with an outside header: it stays chromeless (`color: "transparent"` unchanged)
  and grows to `max(frameWidth, authorHeader.preferredWidth)` capped by the
  existing 88 % available-width cap, and its height grows by 20 px
  (16 px header line + 4 px gap) only in the outside-header shape.
- QtQuick `Column` exposes no ordering attached property (`Column.row` does
  not exist and aborts component compilation with "Non-existent attached
  object"), so for this shape only the header leaves the content Column.
  Because a dynamic reparent back into a Column re-appends the child at the
  END of the child list (a shape flip would bury the header under the body),
  the header Row lives in a shared `authorHeaderComponent` mounted through
  two hosts: `authorHeaderHost` in the content Column slot for every
  non-sticker shape (static declaration order above the body, unchanged) and
  `authorHeaderOutsideHost` at the wrapper top-left while
  `stickerHeaderOutside` is active; the `bubbleContent` Column shifts
  down by the 20 px header band (16 px line + 4 px gap-1), so the frame top
  keeps the reference 4 px gap under the header. Every non-sticker row keeps
  its current Column slot and auto order untouched.
- Everything that rides the sticker frame rides the bubble bottom:
  the time chip is `parent.height - height - 6` from its parent (the sticker
  frame in the outside-header shape, the bubble everywhere else) and the
  quick-reactions capsule mounts at `parent.height + 4` below it - with the
  sticker occupying the bubble bottom these pins stay glued to the sticker
  frame, satisfying the #1168 "media-aligned" contract without touching those
  bindings.

Measured geometry (reference -> native): header line height 16 px (text-xs
line-height 16) -> `height: 16` already pinned at line 12017; gap 4 px ->
Column spacing; column cap 88 % -> the existing
`0.88 * (row.width - (own ? 0 : 56))` cap. The reference additionally clamps
the wrapper with `min(88 %, calc(100 % - 3rem))` only while quick actions
exist; native's 88 % cap already bounds the column and the #1168 pins were
measured against it, so the 3rem DOM guard is not ported (deviation noted).

## States

Light + dark, ru + en: header uses the existing `text-muted` author label and
`accent` topic link tokens (unchanged); sticker frame stays chromeless.
Group-not-first rows and own sticker rows without a topic label keep no header
(`authorHeader.visible` gate unchanged).

## Figma

Figma token unavailable (403 on the files API at run time 2026-12-11) -
mockups not consulted; the reference sha above is the contract.

## Verification

- `native-window` case `stickerAuthorHeaderRendersOutsideTheFrame`: group-first
  peer sticker message with a long author name and a small square frame -
  asserts header-above-sticker order with the 4 px gap and a 16 px header row,
  author label width greater than the sticker frame width (not squeezed - the
  88 % row cap itself is not exercised, the case shapes no oversized frame),
  bubble height equal to the frame height plus 20 px (header band + gap), and
  the time chip still pinned 6 px inside the sticker frame's bottom-right
  corner (the frame bottom and bubble bottom coincide). Existing
  #1168 sticker frame cases must stay green.
- Review round 2 extends the same case: on hover the Reply chip stays 12 px
  above the sticker frame's top edge and 12 px inside its right edge, and the
  quick-reactions anchor sits at the frame's right edge / bubble bottom + 4 -
  all frame-relative, not wrapper-relative (findings 4893185378, 4894191751).
  Finding 4894191761 (header below the body after a sticker-to-text edit) is
  eliminated structurally: no dynamic reparent remains, so the header can
  never re-enter the content Column at its end. The user-visible flip needs
  an editable own sticker with a visible header, which only aggregate
  conversations produce (own headers render only with a topic label), and no
  window-layer aggregate sticker scene exists to drive it.
- Perf A/B via perf_probe on the warm tree (UI rendering change).
