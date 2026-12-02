# Native Calendar

[Issue #851](https://github.com/exordos/workspace_native/issues/851) links the
desktop Calendar frames. The native page keeps the existing Workspace shell and
calendar API. Its panels use the user's Workspace palette and adapt to the
available window width.

- [Day and event details](https://www.figma.com/design/Q3BtN9qwfQV8rAsyBAgCy1/Exordos-Core?node-id=18693-32760).
  The left rail contains creation, mini-calendar navigation and filters. The
  center shows date-grouped events. An opened meeting appears in a right
  panel on wide windows and in a bounded card on narrow windows.
- [Week](https://www.figma.com/design/Q3BtN9qwfQV8rAsyBAgCy1/Exordos-Core?node-id=18693-32323).
  The week uses seven date columns on a local-time axis. Overlapping meetings
  share their column and all-day events appear above the timed grid. A wide
  window also shows the events panel beside the schedule.
- [Month](https://www.figma.com/design/Q3BtN9qwfQV8rAsyBAgCy1/Exordos-Core?node-id=18693-33825).
  The month grid fills the schedule area and displays timed event titles
  inside its cells. A narrow window places the agenda below the grid.
- [Create](https://www.figma.com/design/Q3BtN9qwfQV8rAsyBAgCy1/Exordos-Core?node-id=18693-33117)
  and [edit](https://www.figma.com/design/Q3BtN9qwfQV8rAsyBAgCy1/Exordos-Core?node-id=18693-33682)
  share a centered dialog with themed fields and footer actions. Available
  fields and actions follow the calendar service and ownership.

The mini-calendar can browse months without changing the selected date.
The calendar filters and the event cards share colors derived from the
current calendar catalog. Day and Week load events six days before and six
days after the selected date. Upcoming includes the selected date, and Past
shows the preceding days. Month loads the dates shown in its grid and includes
the selected date when browsing with the keyboard. The narrow Month agenda
shows the selected date.

The normal `native-window-test` Calendar scenarios cover switching sections,
date navigation, all three views, event selection, keyboard focus, changes
to supported meetings, and empty and retry states. The Day detail regression
measures that the right panel sits beside the agenda on a wide window.
Set `CASSI_NATIVE_TEST_CALENDAR_SCREENSHOTS` to an existing directory to
capture Calendar states from the sample meeting cases.

## Feed availability

A successful empty response shows the empty agenda and is cached for the
requested date range. HTTP 501 also shows the empty agenda. Returning to
Calendar requests that range again so an endpoint deployed during the session
can supply events. Other errors keep the error card and Retry action.
The window test `calendarSectionTreatsMissingEndpointAsEmptyFeed` exercises
both responses and reopens Calendar after the fixture starts serving events.
## Event detail (#907, part of #882)

The detail uses each presenter's location, start/end UTC instants, local day
and attendee display names. The live payload provides timed events and an
optional location. The local detail fixture also covers all-day events and
attendees. An absent location shows the `No location specified` placeholder.

`NativeCalendarEventDetail.qml` presents the selected meeting. Day and Month
agenda rows, Week chips and the Week event panel open it.
`calendarDetailClose` returns focus to the active calendar view. Fields: title
(`(untitled)` fallback and wrapped within the panel),
time line, location block, participants (first three + `+%1 more` via
`calendarDetailParticipantsOverflow`).

Time-zone rule: stored instants are UTC; the card converts with the JS Date
pipeline (`new Date(isoWithZ)` + `Qt.format*`, i.e. the host local zone), so
DST boundaries print correctly with no offset math. All-day events render the
local date only, no time. Window tests derive expectations from
`QDateTime::fromString(instant).toLocalTime()` - never hardcoded day/weekday
names (TZ-pinned flake rule).

Acceptance (window layer, calendar cases in `native-window-test.cpp`):
clicking a fixture row in either the day or month agenda opens the detail with the fixture title,
time range, location and participants; an all-day fixture shows the date
only; five participants render three rows + `+2 more`; the DST fixture
instant renders the locally derived day/time; `calendarDetailClose` hides
the card. New `qsTr` strings ship in `workspace_ru.ts` (context
`NativeCalendarEventDetail`) in the same PR.

## Create a sample meeting

Switch on **Sample calendar** in the toolbar and choose **Create meeting**
in the left rail.
The sample calendar starts empty and stores meetings in memory for the current
signed-in session. Leaving the section or changing the displayed date retains
the meetings. Switching off the sample calendar returns to the server feed.
Signing out or switching account/project clears the sample data. Submitting
the form sends no network request, email or invitation.

The create frame `18693:33117` shows a centered dialog approximately
768 px wide (445 screenshot pixels at 58% zoom), with a 20 px inset, 40 px
fields and primary action before Cancel. The form uses the native dialog and
window palette, caps the width and height to the available window, and scrolls
the inputs at shorter heights. It includes the meeting title, participants,
calendar, local start and end, and location. Participant names can be entered
without a directory lookup. Reminder, recurrence and link provisioning belong
to the future service integration. The mock uses explicit local date/time
fields instead of the frame's single combined picker.

Submitting requires a nonblank title and a valid increasing time range.
The sample adapter assigns a UUID, retains UTC instants and projects local
dates into the existing agenda and grids. A meeting ending exactly at midnight
occupies only the preceding day. Cancel discards the draft.
## Read personal calendars from Workspace

The server view lists the active session's calendars from
`GET /api/workspace/v1/calendar/calendars/` and reads overlapping events from
`GET /api/workspace/v1/calendar/events/`. Both collections follow
`X-Pagination-Marker` with `page_marker`. From the inclusive local date range
the reader derives the UTC start of the first day and the UTC start of the day
after the last, using `ends_after` and `starts_before` respectively. This
covers 23-hour and 25-hour local days. Range boundaries and event instants
use UTC on the wire. The grid, agenda and detail use the client's local zone.

Filters use calendar UUIDs and display the server's calendar names. Calendar
and event pages are accepted together for the current account/project and
window. An event must reference a returned calendar in that project. Changing
session retires pending pages. Imported calendars are read-only. The sample
calendar is stored locally for the active session.

## Edit and delete sample meetings

Open a sample meeting from the agenda or week grid and choose **Edit meeting**.
The form opens with the selected meeting's local start and end, title, calendar,
location and participants. Saving updates the same UUID in the sample calendar.
Cancel returns to the original meeting. The edit frame `18693:33682` measures
about 768 px wide (674 screenshot pixels at 88% zoom), with the primary action
and cancel at the left and the destructive action at the right. The native form
reuses the creation geometry, field validation, scrolling and theme palette.
The fixture has single meetings, so the recurrence-scope selector in the frame
is omitted.

**Delete meeting** is available on both the detail and edit surfaces. A modal
confirmation names the selected meeting and initially focuses Cancel. Cancel
keeps the meeting and restores the previous surface. Confirming removes the
UUID from all sample views. Server event actions follow the writable
personal-calendar rules below.

## Personal event changes

On the server view, Create meeting lists the current account's writable personal
calendars. A meeting in one of those calendars can be edited, moved to another
writable personal calendar, or deleted after confirmation. The editor hides
participants because the personal-event payload carries no invitations. Edit
preserves the description and UTC precision of existing instants. Move uses
the dedicated action and keeps the event UUID and payload.

The form stays open while the request is pending or when its result cannot be
confirmed. A new meeting keeps its generated UUID across retries of that form.
After an uncertain create the client checks the exact UUID, calendar and
payload before showing success. The accepted change reloads the visible
window from Workspace. An account change closes outstanding dialogs and
retires their responses. Imported calendars remain read-only in this slice.

## Realtime refresh

Mail and Calendar share the existing Workspace event cursor. A matching event
from the signed-in user and project invalidates its section. A reconnect
invalidates both sections so missed changes are picked up. The visible
section re-reads its canonical collections, and a hidden section waits until
the next visit. Repeated event UUIDs and bursts of related updates share a
refresh. Changes arriving during a Calendar read trigger a follow-up read
after the requested window settles.

Leaving Calendar during a create keeps the pending form and its UUID with
that session. Returning restores an unresolved attempt and its warning. If
another session changes the open meeting, the editor asks the user to close
and reopen it before saving or moving the refreshed event.
