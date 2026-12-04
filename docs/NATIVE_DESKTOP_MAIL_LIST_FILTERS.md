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

## Deferred split-off

The contract also names the search scope line ("In downloaded mail from this
folder"/"Server filters..."/"Messages checked: N") and the 200 ms debounced
server mode. The native store has no server search surface yet
(`setFolderSearchMode` only switches paging), so that half is tracked as a
follow-up subtask of #1248 rather than invented here without the wire format.

## Test pins

`native-mail` CTest group: `mailTuneFilterMenuKeepsOpenAndCombinesWithUnread`
- menu opens; toggles keep it open; badge "1"/"2" with accent background;
AND semantics empty the list; Esc closes with filters applied; reopening and
dropping the last filter hides the badge; outside press (unread segment click)
closes the menu and combines with it.
