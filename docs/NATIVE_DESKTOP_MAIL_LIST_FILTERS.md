# Mail list tune filter menu (issue #1248)

Reference contract: `workspace_ui` @ `ad280b0294f45616babb7bfd1e32a0fc144e1179`.
Figma token unavailable at implementation time (401) - mockups not consulted;
the reference source is the design oracle for this parity scope.

## Reference measurement

- `packages/web/src/applications/mail/features/mailbox/mail-list-toolbar.ui.tsx:119-163`
  - Trigger: ghost Button `size-10` (40x40), `Icon name="tune" size={32}`,
    `text-icon-base` inactive; active (`filterCount > 0`) becomes `filled`
    (`card-bg-active` background in native terms) with `text-accent`.
  - Badge: `count Badge size="sm"` at the trigger top end,
    `bg-accent` background + `on-accent` text; count =
    `Number(starredOnly) + Number(attachmentsOnly)` (:107-108). Only the two
    menu filters count - the unread segment is not part of the badge.
  - Menu items (:129-146): two checkbox rows - Starred
    (`mail.list.filterStarred`, ru "Избранные") and Has attachments
    (`mail.list.filterAttachments`, ru "С вложениями") - with a SQUARE
    `CheckboxIndicator`, `keepOpenOnSelect: true`: toggling never closes the
    menu; outside click / Esc close it. Hidden for the drafts view (:120).
- `mail-list-search.hook.ts:33-46,66-88` - local filter semantics over the
  cached rows: every active condition ANDs
  (`unreadOnly`, `starredOnly`, `attachmentsOnly` via `hasAttachments`, query).
- i18n (`en.json`/`ru.json` @ad280b0, `mail.list.*`): Filters / Фильтры,
  Starred / Избранные, Has attachments / С вложениями.

## Native mapping (NativeMailPage.qml)

- Page state `starredOnly` / `attachmentsOnly`, reset with the folder switch
  like `unreadOnly`; `menuFilterCount` drives the badge + accent states.
- `filteredMessages` extends the existing local filter (unread + query) with
  `row.starred === true` and `row.attachments.length > 0`, ANDed - the row DTO
  already carries both flags (`mail-store.cpp` `starred`, `attachments`).
- Tune trigger `mailFilterButton`: 40x40 Item + MouseArea (menu-trigger
  precedent in this page), 32 px `tune.svg` glyph tinted via the page `Glyph`
  (icon-color tint, no MultiEffect), `activeFocusOnTab` + Enter/Space open,
  2 px accent focus border (deviation: Qt borders cannot offset outside, the
  reference renders a focus ring via outline - same precedent as #1250).
- `tune.svg` vendored byte-identical from the reference asset set and
  registered in the `native_icons` bundle (byte-parity mirror rule, #1082).
- Menu `mailFilterMenu`: page-level Menu on Overlay.overlay (mailFolderMenu
  precedent); `closePolicy: CloseOnPressOutside | CloseOnEscape`; rows are
  NON-checkable `ItemDelegate`s so Qt's auto-close never fires - that is how
  `keepOpenOnSelect` is reproduced. The square check reuses the row-selection
  checkbox shape from #1247 (16 px, radius 3, accent fill, `check.svg` glyph
  inset 2 px in `on-accent`).
- Empty list: the "No matching messages" notice now keys off `localFiltering`
  instead of duplicating the unread/query condition.

## Search scope line (local half, #1301)

The local half of the contract now ships: the text query scans the cached
rows (already true since #1248), and a status line under the toolbar names
the scope and coverage exactly where the reference places it
(`mail-list.ui.tsx:459-466` @ad280b0 - a `text-sm text-text-secondary`
status `<p>` between the toolbar and the body, joined by ` · `):

- `mailSearchScopeLine` (Text, 14 px, `text-secondary` token) appears while
  any local scan filter is active (text, unread, starred, attachments) and
  hides on drafts (the reference drafts view searches loaded rows without a
  scope line, `mail-list-search.hook.ts:25`).
- Label `In downloaded mail from this folder` (key
  `mail.list.searchDownloadedFolder`; ru `В скачанных письмах этой папки`).
  The mailbox variant `... this mailbox` is catalogued for account-level
  views without a folder; every native view today is a folder.
- `Messages checked: N` (key `mail.list.searchScanned`, ru
  `Проверено писем: %1`) appends once the scan settles: N is the number of
  cached rows scanned (`mail.messages.length`), matching the reference
  coverage count, and it stays hidden while the debounce window slides.
- The settle window is the 200 ms debounce from
  `mail-list-search.hook.ts:99-104` (the pre-#1301 native value 260 ms
  measured nothing and is replaced); it restarts on every text change and
  every menu-filter toggle, so a keystroke burst produces exactly one
  reopen (`searchScanReopens` counts the settles as the test oracle).

Deviation (recorded per the parity rule): the reference keys the line per
query shape - text/attachments go local, unreadOnly/starredOnly alone go to
a server scope labelled "Server filters in this folder". The native store
executes every filter over the cached rows today, so labelling flag-only
queries as server scope would misrepresent behaviour; every active scan
here carries the downloaded-scope label. The server scope mode, its labels
and the server-side coverage arrive with the backend wire format (#1321).

## Test pins

`native-mail` CTest group: `mailTuneFilterMenuKeepsOpenAndCombinesWithUnread`
- menu opens; toggles keep it open; badge "1"/"2" with accent background;
AND semantics empty the list; Esc closes with filters applied; reopening and
dropping the last filter hides the badge; outside press (unread segment click)
closes the menu and combines with it.

`mailSearchScopeLineScansCacheAndSettlesCounter` - the scope line appears with
the first query keystroke and names the folder scope; the scanned counter
stays hidden through a 60 ms-per-keystroke burst, publishes "Messages
checked: 4" ~200 ms after the last change, re-hides on one more keystroke and
republishes; each burst counts exactly one reopen (`searchScanReopens`); the
Starred menu filter + query narrow to the AND; clearing the text keeps the
line while the menu filter stays, and the line hides when the last filter
drops. `mailSearchScopeLineRussianCatalog` - the three catalog entries match
the reference ru strings verbatim (the window-level ru pin is blocked by
#1302).
