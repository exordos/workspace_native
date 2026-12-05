# Mail compose window chrome: mode titles, minimize/maximize, dock pill

Issue: #1252 (Part of #1208, delta GAP-M2 of `NATIVE_DESKTOP_MAIL_WORKSPACE.md`).
Reference: workspace_ui `ad280b0294f45616babb7bfd1e32a0fc144e1179`.

## Reference contract (measured)

Source: `packages/web/src/applications/mail/features/compose/mail-compose.ui.tsx`
and `mail-compose.css` at the sha above.

- Titles: `TITLES = { new: "mail.compose.newTitle", reply: "replyTitle",
  replyAll: "replyAllTitle", forward: "forwardTitle" }`
  (`mail-compose.ui.tsx:31-36`, resolved at `:118`). Strings (en | ru):
  New message | Новое письмо; Reply | Ответить; Reply all | Ответить всем;
  Forward | Переслать.
- Header (`:244-273`): title (text-base 16/600 truncate) left; right group of
  three 28 px (`size-7`) icon buttons, gap 8 px: minimize, maximize/restore,
  dismiss. Glyph style `mail-compose-icon`: radius 4, color `icon-base`,
  hover/aria-pressed bg `card-bg-active` (`mail-compose.css:85-100`);
  dismiss glyph 14x14 (`:97-100`).
- Default box (`mail-compose.css:8-23`): width `min(762px, calc(100% - 24px))`,
  height `min(700px, calc(100% - 24px))`, padding 20, radius 12, 1 px border
  10 % text-primary mix, bg `bg-elevated`.
- Large flag (`:41-45`): `data-large` sets width and height to
  `calc(100% - 24px)`; toggled by the maximize button whose label flips to
  `mail.compose.restore` (Restore size | Восстановить размер) and whose glyph
  swaps expand/collapse icons. The flag resets on close (`ui.tsx:137-143`).
- Minimize (`ui.tsx:208-225`): dialog hides; a dock pill is portalled at
  fixed right 16, bottom 16, `max-width min(320px, calc(100% - 32px))`
  (`mail-compose.css:287-293`): neutral Button, aria-label
  `mail.compose.restoreDraft` (Restore mail draft | Развернуть черновик),
  contents `drafts` icon 18 + truncated (subject else mode title) +
  `chevron-up` icon 16. Clicking restores the dialog with its state.
- Close policy: `onPointerDownOutside` is prevented - only Esc and the
  dismiss button close the dialog (`ui.tsx:238`).
- Deviation (kept, recorded): the reference anchored variant offsets the dialog
  by `--mail-compose-pane-offset` (default 62.5 px) inside the mail pane
  (`mail-compose.css:27-39`). The native compose dialog is window-overlay
  centred (existing shipped behaviour); pane-relative vertical offset needs a
  pane geometry seam and is intentionally out of scope here (acceptance pins
  (a)-(c) of #1252 do not include it). Title uses en locale in tests; ru comes
  from the catalog.

## Native design

`packages/native/qml/NativeMailComposeDialog.qml`:
- `property string mode: "new"` with `readonly property string composeTitle`
  mapping the four reference titles; header Text (objectName
  `mailComposeTitle`) and the dialog's `Accessible.name` bind to it.
- Geometry: default `min(762, parent.width - 24)` x `min(700, parent.height - 24)`
  (reference box), `property bool large` -> `parent.width - 24` x
  `parent.height - 24`. `onClosed` resets `large` and `minimizeRequested`.
- Header right group: minimize (`composer-minimize.svg`), maximize/restore
  (`composer-expand-content.svg` / `composer-collapse-content.svg`), existing
  close, each 28 px slot with objectNames `mailComposeMinimize`,
  `mailComposeMaximize`.
- `property bool minimizeRequested`: minimize sets it then `close()`;
  `readonly property string dockLabel` = subject text else `composeTitle`.

`packages/native/qml/NativeMailPage.qml`:
- `property bool composeMinimized`. Loader `onClosed`: when
  `item.minimizeRequested` keep the component alive (state preserved) and set
  `composeMinimized`; otherwise deactivate as today.
- Dock pill `mailComposeDockPill`: bottom-right 16/16 of the page, max width
  `min(320, page.width - 32)`, neutral look (bg-elevated, border-subtle),
  drafts glyph 18 + elided `dockLabel` + chevron-up glyph 16,
  `Accessible.name` = qsTr("Restore mail draft"); click clears
  `composeMinimized` and re-`open()`s the dialog.

`packages/native/CMakeLists.txt`: `composer-minimize` joins `native_icons`
(the svg already exists in `packages/web/src/shared/assets/icons/`).

## Test seams (native-mail-test.cpp)

1. `composeModeAwareTitles`: title Text equals "New message" by default;
   setting `mode` to reply/replyAll/forward announces + renders Reply /
   Reply all / Forward.
2. `composeMinimizeShowsDockPillAndRestores`: typing a subject then minimize
   hides the dialog, the pill shows the subject, its width stays <= 320;
   clicking the pill reopens the dialog with the subject preserved and hides
   the pill; close (not minimize) still disposes the loader (regression pin).
3. `composeMaximizeTogglesBox`: default width/height equal
   `qMin(762, page width - 24)` / `qMin(700, page height - 24)` derived at
   runtime (font-derived-oracle rule, no hardcoded host metrics); maximize ->
   page minus 24 on both axes; second click -> default; close resets the flag.

## Catalog

New user-visible `qsTr` strings must ship with their ru pair in
`packages/native/translations/workspace_ru.ts`: Reply | Ответить,
Reply all | Ответить всем, Forward | Переслать, Minimize | Свернуть,
Maximize | Развернуть, Restore size | Восстановить размер,
Restore mail draft | Развернуть черновик. (`New message` already exists.)
