# Sticker picker keyboard access (#1160)

Status: implemented on `cassi/sticker-picker-keyboard-1160`.
Scope: restore keyboard selection and the favorite action in the catalog
sticker picker rebuilt by #1147 (`qml/NativeComposerStickerPicker.qml`).
Reference behaviour precedent: the pre-#1147 picker used focusable
`ToolButton` tiles (`bb50b8ab`); the rebuilt tiles were `Item` + `MouseArea`
only, so the focus chain skipped every sticker and the star.

## Focus contract (Qt 6.10 constraints)

Qt 6.10 offers no per-item tab-order API, so the stop order follows scene
order (see the keyboard-focus findings in the native dev skill): search
field, header buttons, then per tile in grid order the tile itself, then
its favorite badge, then load-more. Each stop is an explicit
`activeFocusOnTab: true` item; activation is Enter, Return and Space via the
attached `Keys` handlers in arrow form (`(event) => {...}`).

- Tile (`composerSticker-<uuid>`): activation calls `panel.picked(uuid)` -
  the exact pointer action. `Accessible.role: Button`, the alt/title
  accessible name is kept as shipped by #1147.
- Favorite badge (`composerStickerStar-<uuid>`): activation calls
  `toggleFavorite(uuid)` gated on `!starPending`, mirroring the pointer
  guard against double stars while a mutation is in flight.
- Focus indicator: a `composerStickerFocusRing-<uuid>` border painted from
  `activeFocus` (not `visualFocus`, which stays dark after programmatic
  `forceActiveFocus`), 2 px accent ring, no layout impact.
- Re-incubation: the optimistic favorite flip re-assigns the rows list, so
  delegates may be recreated and focus is not guaranteed to survive; tests
  re-walk from the search field instead of assuming sticky focus.

## Deliberate scope limits

- The accessible NAME still announces only the alt/title text. Announcing
  the favorite state and the available actions as translated text needs new
  ru catalog entries; tracked as an explicit follow-up inside the PR rather
  than smuggling un-translated user text through `Accessible.name`.
- Pointer behavior is byte-identical to master (no handler on the
  `MouseArea`s was touched).

## Verification oracles

Window case `composerStickerGridKeyboardSelectsAndStars`
(`tests/native-window-test.cpp`, `native-native-window` group):
tab-walk search -> tile (bounded 8 stops), focus ring visible, tab -> star,
Enter posts the star invoke exactly once, re-walk to the tile, Space sends
the standalone urn message. Red witness: the case against master QML fails
at the tab-walk assert ("never reached the sticker tile"); green solo on the
lane QML.
