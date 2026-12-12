# Poll creation dialog (issue #215)

Ports the Reference create-poll flow onto the native desktop composer. The
oracle is `workspace_ui` at sha `230e02b8b0273dee556a406746d122180a68b3e7`:

- `packages/web/src/features/workspace-message-poll/create-poll-dialog.ui.tsx`
  (dialog body, QuestionEditor/OptionEditor, submit + error mapping)
- `packages/web/src/features/workspace-message-poll/create-poll.lib.ts`
  (`preparePollSend`: per-attempt canonical UUIDs + wire payload)
- `packages/web/src/features/workspace-message-poll/poll-form-controls.ui.tsx`
  (`PollToggle`, `PollDeadline`)
- `packages/web/src/features/workspace-message-poll/create-poll-dialog.ui.test.tsx`
  (behaviour contract: ordered draft, correct-answer marks, retry semantics)
- `packages/web/src/widgets/message-composer/message-composer.ui.tsx:470`
  (`!isEditing && onCreatePoll ? <PollButton/>` visibility gate)
- `packages/web/src/widgets/message-composer/message-composer-toolbar.ui.tsx:151`
  (poll trigger sits after the emoji trigger in the toolbar order)
- `packages/web/src/pages/chat/chat-page-workspace.ui.tsx:1858-1925`
  (`canCreatePoll` gate + `pollAttemptRef` retry identity)
- locales `packages/web/src/i18n/locales/{en,ru}.json` `pollForm.*`

The REST foundation already merged in #214 (`docs/NATIVE_DESKTOP_POLLS_FOUNDATION.md`):
`NativeController::sendPoll`, `supportsMessengerPolls`, `canCreatePoll` and the
`pollActionFailed(messageUuid, action, detail, questionUuid)` signal (`http-<status>` detail;
`questionUuid` is empty for create failures).

## Composer trigger

`NativeIconButton` with `objectName: "pollButton"` in the composer toolbar row of
`Main.qml`, after the emoji trigger (toolbar order file/call -> emoji -> poll).
The reference glyph is vendored verbatim:
`packages/web/src/shared/assets/icons/poll.svg` from the contract sha (added to
the `native_icons` CMake list), matching `Icon name="poll"` sized 24 in
`message-composer.ui.tsx:131-144`. Help/aria text is `pollForm.title`.

Visibility mirrors `message-composer.ui.tsx:471`: hidden while an edit session is
open (`root.controller.editingMessageId.length > 0`) and hidden when
`canCreatePoll` is false. `canCreatePoll` is exposed to QML as
`Q_PROPERTY(bool pollCreationAllowed READ canCreatePoll NOTIFY stateChanged)` so
the binding re-evaluates on selection/stream updates (the `Q_INVOKABLE` from #214
stays untouched). Clicking opens the dialog; the composer text/draft is untouched.

## Dialog geometry (NativePollDialog.qml)

Cloned from `AppDialog` + `create-poll-dialog.ui.tsx` + `app-dialog.ui.tsx`:

- Centered modal Popup (`Overlay.overlay` parent, dim `#80000000`), body
  `max-w-[600px]` -> `width: Math.min(root.width - 48, 600)`, vertical center
  (`top-1/2 -translate-y-1/2`).
- Title `pollForm.title` "Create poll", header/body horizontal padding 24
  (`px-6`), footer `border-t border-border-subtle bg-bg-elevated px-6 py-4`
  right-aligned `gap-2`: Cancel ghost button + Create primary button
  (`rounded-lg bg-accent px-4 py-2 text-on-accent`, disabled opacity 0.5).
- Colours are palette tokens only (`NativeTheme.qml`): `bg-elevated`,
  `text-primary`, `text-secondary`, `text-muted`, `border-subtle`, `accent`,
  `on-accent`, `danger` (blue-cold light: accent `#7087ff`, danger `#d92d20`).
- Scrollable body (`scrollBody`); errors render as `role=alert` danger lines
  above the form (`pollForm.sendFailed` / `validationFailed` /
  `creationUnavailable`).
- `PollToggle` (poll-form-controls.ui.tsx): 30x18 rounded track (`border-subtle`
  off / `accent` on) with a 14x14 white knob inset 2px, shifted +12px when
  checked; label `text-sm` semi-bold `text-primary`, hint `text-xs`
  `text-secondary`; clicking the label toggles the switch.

## Form rules (create-poll-dialog.ui.tsx)

- Opens with one question and one empty answer row (issue #215 acceptance; the
  React test file queries a single answer placeholder before the first input,
  see Deviations).
- Question text max 1000, answer text max 200 (`maxLength` on both inputs).
- Whenever every answer row of a question is non-empty, a fresh empty row is
  appended (auto-append, mirrors `options.push(newOption())`); removing the last
  non-empty row also keeps a trailing empty row.
- Extra question rows only (question count > 1) expose move up/down/remove; the
  answer rows expose move/remove and the "Mark as correct" checkbox only while
  the row is non-empty.
- "Add question" appends a question; "Poll settings" expands the settings block:
  toggles Multiple answers / Anonymous poll / Allow revoting / Allow adding
  options, the Results select (`after_vote` default, `always`), and the closing
  deadline block. All settings are dialog-wide (not per question).
- Create enabled == every question non-empty AND every question has >= 2
  non-empty answers AND (no deadline OR deadline is valid and in the future)
  AND not pending AND not creationUnavailable (submitDisabled line 171).
- Deadline: "Poll closing date" with Set a deadline / Remove deadline action.
  While enabled, an invalid (past/unparseable) value disables Create and shows
  `pollForm.futureDate`.

## Send semantics (chat-page-workspace.ui.tsx:1888-1908, create-poll.lib.ts)

The reference keeps a `pollAttemptRef`: while the submitted draft object is
unchanged the attempt (canonical message uuid + question/option uuids) is
reused; a changed draft rotates it. The native port mirrors this in the
controller (`m_pollSendAttempts` keyed by owner and conversation):

- `sendPoll` first validates (existing #214 guards), then serialises a draft
  signature (trimmed question/option texts + settings + closes_at). An existing
  attempt with the same signature is replayed with its stored message uuid and
  the same question/option uuids; otherwise a fresh attempt is generated.
- The POST `/messenger/messages/` body now carries `"uuid"` (the canonical
  client message uuid, same contract as the text-send body), and question rows
  carry `correct_option_uuids` when answers are marked correct
  (`preparePollSend` wire shape).
- A confirmed create clears the stored attempt; the next identical submit is a
  new attempt with new uuids.
- Error mapping in the dialog (submit catch, create-poll-dialog.ui.tsx:131-151):
  `http-409` -> `pollForm.creationUnavailable` and Create stays disabled;
  `http-400`/`http-422` -> `pollForm.validationFailed`, form remains editable
  so the user can correct and re-submit (new attempt uuids); any other failure
  (incl. `invalid-response`) -> `pollForm.sendFailed`, the form locks and
  pressing Create resends the identical attempt (identical uuids).
- Success or Cancel closes the dialog and resets all form state (draft cleared,
  `close(false)`/`reset()` semantics).

## Interrupted creation lifecycle (issue #274)

A form submission carries a local operation token, separate from the canonical
message/question/option UUIDs. The dialog handles completion only for its current
submission. Reopening the root-owned overlay creates a new form lifetime; an
older success or error cannot close or unlock its pending submission.

The controller settles pending create operations when the API generation changes,
even though the retired transport callbacks are discarded. A same-owner token
replacement keeps the submitted draft locked and shows the existing uncertain-send
alert, with Create enabled for a retry using the identical canonical UUIDs. The
server may already have committed the first POST; interruption never means that it
is safe to generate a second identity for that attempt.

The dialog captures its authenticated owner when opened and closes and resets its form
when that owner disappears or changes. Logout also clears the controller's poll
attempt cache; retry identities cannot migrate into another login or project.
Owner/route keys and the existing API-generation callback fence keep old responses
out of a successor session.

`pollCreateDialogSettlesInvalidatedSend` uses the rendered application and held
HTTP POST responses for token replacement, sign-out/relogin and an explicitly
reopened form. It checks recovery controls, byte-equal retry bodies, the successor
submission's lock and exactly one visible confirmed poll.
`sendPollRetryIdentityDoesNotSurviveSignOut` independently exercises the controller's
attempt-cache lifetime. Existing dialog error mapping, cancellation and unrelated
message-completion tests remain part of the focused validation.

## i18n

All new `qsTr` strings land in `translations/workspace_ru.ts` using the
`pollForm.*` RU texts of the contract sha (en.json/ru.json). The locale guard
(`native-native-locale`) requires every extracted key translated with arguments
preserved (`Question %1`).

## Deviations

- Initial answer rows: the React `newQuestion()` at the contract sha opens two
  empty option rows, but its own test file and issue #215 acceptance ("1
  question + 1 empty option row") assume a single empty row before the first
  keystroke. Native opens with one row; the auto-append rule makes the visible
  behaviour converge after one keystroke either way.
- Deadline editor: mirrors the reference compact `PollDeadline` variant with
  the shared `NativeDateTimePicker` (#1527, subtask A) plus a localized
  compact chip (`pollDeadlineChip`) whose click toggles the picker surface,
  exactly like the reference expanded-state toggle. The chip text reproduces
  the reference `Intl.DateTimeFormat` medium-date + short-time rendering via
  per-locale CLDR patterns because QJSEngine `Intl` ignores those styles
  ("Jan 1, 2099, 10:00 AM" / "1 янв. 2099 г., 10:00"); the chip is a
  `NativeButton` (house control, keyboard-operable) rather than the
  reference's bare button in a `CompactTextField` box. The produced ISO
  `closes_at` and the validation semantics (future-only, blocks Create) are
  unchanged from the interim text-fields editor the subtask-A placeholder
  used; that interim is removed here (subtask B, #1526).
- Drag-and-drop answer reordering (HTML5 `draggable`) is represented by the
  reference's own move-up/move-down buttons only; native implements those.
- Reference results select is a custom keyboard Combobox; native uses the
  themed `ComboBox` with the same two options and `after_vote` default.
- Sections and answer rows are instantiated with `Instantiator` (QtQml), not
  `Repeater`: in this Qt 6.10.2 build the `Repeater` delegates inside this
  surface never incubate (the delegate model reports the right count but
  instantiates no items), while `Instantiator` behaves correctly. Behaviour is
  identical; the difference is tracked here so a future Qt bump can revisit it.
- `QQuickPopup` marks its close-event hook as non-overridable in this Qt, so
  the "cannot dismiss an in-flight create" rule is implemented by switching
  `closePolicy` to `NoAutoClose` while a create attempt is pending, which yields
  the same observable behaviour (Escape and outside-click ignored in-flight).
- The reference question caption template `Question {{number}}` is rendered as
  the literal `Question` label plus the 1-based number (RU `Вопрос` + number
  via the catalog), because QML `qsTr` argument substitution is per-call.

## Shared DateTimePicker (subtask A of #1518)

Reference contract (`workspace_ui` sha `fa6eb9f6ca71cf667c0032d6a8197182401bfed5`):

- `packages/web/src/shared/ui/date-time-picker/date-time-picker.ui.tsx:38-88` -
  root `role=group`, `w-[371px] max-w-full flex-col`; default accessible name
  key `dateTimePicker.label` (en "Date and time", ru "Дата и время");
  `DatePicker !rounded-b-none` stacked directly above
  `TimePicker -mt-px !rounded-t-none` (one shared 1 px seam).
- `date-time-picker.lib.ts` - the value-merge contract reproduced verbatim:
  `timeBound` rounds `min` up / `max` down to the available minute (second
  when `showSeconds`); `dayValue(day, time, min, max)` combines the clicked
  day with the currently selected time-of-day (midnight when no value),
  clamps the result into `[min, max]` and yields NOTHING when the clamp
  crosses to a different day; `mergeDateAndTime(day, "HH:mm[:ss]")` sets the
  wall time and yields NOTHING when the local clock skipped that time
  (daylight-saving spring-forward guard).
- The time column is disabled while no date exists and while the surface is
  unavailable (`disabled`, or `min > max`); per-time disabledness goes through
  the same `mergeDateAndTime` guard, so DST-skipped slots are unreachable.
- Geometry: date panel `w-[371px] rounded-xl p-5`, month heading
  `text-base leading-9`, "today" button `h-6`, day cells `h-7` (`text-sm`),
  header arrows `size-7`; time controls `h-8`.
- States: `readOnly` renders the stored value statically (no interactive
  targets); `min`/`max` unset means unbounded on that side.

Native: `qml/NativeDateTimePicker.qml`. Composition mirrors the reference
(7-column month grid above an hours:minutes[:seconds] row inside one group).
The grid is NOT a fork of a new keyboard model: it reuses the #925 roving
contract pinned by the calendar release - one tab stop for the whole grid,
roving state kept as ONE date (never 42 stops), arrow keys roam it,
Enter/Space/Select run the same action the pointer uses, losing focus resets
the roving date, and while focused the grid announces the active cell's date
as its accessible name (`Accessible.role: Accessible.Table` - no Grid role in
QAccessible::Role). Out-of-range cells are disabled and keyboard roaming
skips them (DOM parity: disabled cells are not focusable).

Testable surface (window-layer oracle):

- `value` (date), `hasValue`, `readonly property string isoValue` - the UTC
  ISO rendering of `value` (`toISOString()`), the exact string the deadline
  consumer puts on the wire (`deadlineIso` precedent in `NativePollDialog`);
  empty when the picker holds no value.
- `minimum`/`maximum` (`var`, null = unbounded), `disabled`, `readOnly`,
  `showSeconds` mirror the reference props.
- `invalidSelectionCount` - int counter bumped on every selection attempt the
  merge contract rejected (out-of-range clamp landing on another day,
  DST-skipped time, time edit without a date). This is the property oracle
  the acceptance names: a past-day attempt marks the value invalid through
  this counter instead of silently dropping, and never mutates `value`.
- `selectDay(day)` / `selectTime(hours, minutes, seconds?)` are the public
  seams used by pointer delegates and by tests alike, so the clamp contract
  is assertable without synthetic pointer geometry. Editor commits route
  through `selectTimeEdited(editedPart, hours, minutes, seconds)` where
  `editedPart` names the edited field. Following the reference `resolvePart`,
  an edited time step that crosses a same-day bound lands ON the bound when
  the bound keeps the edited field's part (hour up at 10:45 within
  10:40-11:20 yields 11:20), so narrow ranges stay reachable through
  two-field edits; an edit whose own part cannot survive the clamp is
  rejected and the fields restore from `value`. The 3-arg `selectTime`
  commits with no edited part and is therefore reject-only across bounds.
- The shown month follows the value's instant (reference
  `date-picker.ui.tsx` navigation/valueTime sync): whenever the selected
  instant changes - host assignment or internal selection - the month
  cursor re-anchors to it; pure browsing leaves the instant untouched and
  keeps the browsed month.

Deviations (recorded per docs-first):

- The reference time field is an input with hover-up/down arrows
  (`size-4` buttons appearing on hover); native uses the house editable
  `SpinBox` precedent (`NativeComposerTimePicker`) with the same
  `Accessible.name` labels ("Hours"/"Minutes"/"Seconds"). Behaviour
  (editable digits + stepper) is equivalent.
- Reference tabular-nums on the time digits is not portable: Qt 6.10
  `Text.font` exposes no `fontFeature` (recorded precedent).
- The reference date grid honours `Locale.firstDayOfWeek`; the native grid
  keeps the calendar release's pinned Monday-first matrix (do not fork the
  keyboard model), identical to `NativeCalendarPage` mini-grid.
- Reference `role=group` maps to `Accessible.role: Accessible.Grouping` on
  the root with `Accessible.name` defaulting to `qsTr("Date and time")`.
- `readOnly`: the reference renders each time segment as static text with a
  short unit caption next to a formatted `<output>` summary; the native
  readOnly surface hides the editors and separators and shows one static
  `yyyy-MM-dd HH:mm[:ss]` label bound directly to `value` (no per-segment
  captions), matching the static-only intent without inventing new type roles.

i18n: new `qsTr` strings ("Date and time", "Previous month", "Next month",
"Today", "Hours", "Minutes", "Seconds") land in `translations/workspace_ru.ts`
in this PR with the reference RU texts ("Дата и время", "Предыдущий месяц",
"Следующий месяц", "Сегодня", "Часы", "Минуты", "Секунды").

Wiring the poll deadline editor onto this component is subtask B (#1526) and
is intentionally NOT part of this change.
