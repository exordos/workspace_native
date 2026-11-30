# Keyboard composer focus on sidebar navigation (issue #1069)

Reference oracle: `workspace_ui` `ffac91ae1ed3d8776e8ff20ebe459706744fe09d`.

## Reference contract

- `packages/web/src/applications/messenger/features/sidebar/sidebar-workspace.ui.tsx`
  - `:75` `isNonPointerActivation(event)`: `event.detail === 0`, no modifiers, not default-prevented.
  - `:236` topic row: keyboard activation navigates `topic.route` with
    `{ state: { focusComposer: true } }`; pointer clicks keep plain navigation.
  - `:613-620` search-card stream row: keyboard activation navigates the stream's
    default topic (`notificationTopics.find(t => t.isDefault)`) for non-encrypted
    streams when the link target is the bare stream route, also with the
    `focusComposer` state.
- `pages/messenger/chat-page-workspace.ui.tsx:600-606`: `navigationFocusKey` =
  `location.key` when the navigation was a Push carrying `focusComposer === true`,
  else null.
- `features/composer/message-composer.ui.tsx:752-766`: a layout effect focuses the
  textarea once per `navigationFocusKey` (dedupe by key ref) and never while
  `inputDisabled`, `isEditing` or `mode !== "write"`.

Figma: behavioural focus contract only, no new visual surface; mockups not
re-consulted (no geometry delta).

## Native design

One-shot handoff mirroring the #782 send-focus handoff (`sendFocusHandoff`
precedent, `Main.qml`):

- `composerFocusNavigation` string property on the root scene (`Main.qml`).
- `Keys.onReturnPressed`/`Keys.onEnterPressed` on the sidebar topic row and
  stream row accept the event (no-modifier keys only) and drive activation
  explicitly, because Qt 6.10 Buttons do not self-activate on Return: the
  topic row arms the handoff and calls `clicked()` on the row button, so its
  navigation runs through exactly the pointer path; the stream row does the
  same when there is no default-topic substitution, and otherwise skips
  `clicked()` and calls `controller.openTopic(defaultTopic, stream)` directly
  after the reference's substitution (`sidebar-workspace.ui.tsx:613-620`).
- Topic rows arm with the exact `stream/topic` scope; a stream row arms with
  the substituted `stream/default-topic` scope on the substitution branch,
  and with a stream-scope prefix (`stream/`) otherwise, applied as soon as
  the opened conversation of that stream presents a writable composer.
- `settleComposerFocusNavigation()` runs from `onMessagesChanged` and
  `onStateChanged` (comparison-only; no traffic) and focuses `composerText`
  once when the scope matches and the composer is enabled and not in an edit
  session - the deferred-apply semantics match the reference layout effect
  re-running when `inputDisabled` flips.
- An explicit focus move elsewhere outranks and clears the armed handoff
  (same guard as the send handoff), and the handoff clears itself on apply
  (once per activation).

A resolved (is_done) topic disables the composer, so the armed handoff can
never focus it - the reference "never while inputDisabled" state.

## Acceptance (native-window group)

- `sidebarKeyboardTopicActivationFocusesComposerOnce`: Enter on a topic row
  focuses the composer once; moving focus away is not reverted; a resolved
  topic keeps focus out of the disabled composer.
- `sidebarKeyboardStreamActivationOpensDefaultTopicAndFocusesComposer`:
  pointer activation does not touch composer focus (regression pin); Enter on
  the stream row lands on the default topic and focuses the composer once.
