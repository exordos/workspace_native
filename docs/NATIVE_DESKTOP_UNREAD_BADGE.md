# Desktop unread badge: personal DM + mentions predicate

Issue: #1068. Reference oracle: workspace_ui `ffac91ae1ed3d8776e8ff20ebe459706744fe09d`.

## Reference contract

- `packages/web/src/applications/messenger/model/chats/chats.ts:172-186`
  `selectHasUnreadPersonalDm(catalog)`: true when some stream has
  `unreadCount > 0` and
  `selectWorkspaceStreamConversationUiKind(stream) === "directPrivate"` and
  `!isWorkspaceSelfChat(stream, stream.userUuid)`. The comment states the app
  icon tracks any unread personal message, including muted traffic.
- `messenger-conversation-ui-kind.lib.ts:15-22`: a stream is `directPrivate`
  iff `isPrivate === true` AND `directUserUuid != null`; otherwise it stays a
  channel. Native equivalent: `Stream::privateStream` (DTO `private`) plus a
  UUID-shaped `direct_user_uuid`.
- `messenger-self-chat.lib.ts:13-22`: self-chat iff `isPrivate` and
  `directUserUuid === currentUserUuid`. Native: `stream.directUser ==
  m_session->user()`.
- `packages/web/src/widgets/layout/layout.ui.tsx:173-177` feeds
  `{ personalDmUnread: hasUnreadPersonalDm ? 1 : 0, mentionsUnread:
  unreadMentionsCount }` into `layout-app-icon-badge.hook.ts:16-26`, which
  calls `os:setBadgeCount(hasPersonalUnread(...) ? 1 : 0)`. The badge is a 0/1
  flag, never a sum.

## Native design

`NativeController::desktopUnreadCount()` (sum of unread over non-archived
streams, lit the badge on channel traffic) is replaced by
`desktopUnreadBadgeOn()`:

1. Not authenticated -> false.
2. DM branch: any stream with `unread > 0 && privateStream &&
   isUuid(directUser) && directUser != session user` -> true. Muted DMs count
   (the reference never consults `notification_mode`); the self-chat is
   excluded. Following the reference selector, the `archived` flag does not
   gate the predicate (the legacy sum filtered archived streams; the badge
   semantics change with this issue).
3. Mentions branch: otherwise the flag mirrors the unread-mentions index,
   `activityMentionsCount() > 0` (`-1`, not loaded yet, reads as off - the
   reference passes the count through with the same not-ready -> off
   treatment).

`main.cpp` keeps the wiring (`streamsChanged` re-publishes; the mention index
walk emits `streamsChanged` at :8226-8234) and passes `1`/`0` to the
unchanged `NativeDesktop::setUnreadCount(qint64)` transport, which keeps
publishing the `launcherEntry` count/count-visible pair (native-desktop.cpp
already 0/1-ifies at `publishUnreadBadge`).

## Acceptance -> test mapping

`native-controller-sidebar-test.cpp` (group: sidebar/controller), data rows
`desktopUnreadBadgePredicate`:

- channel-only unread -> flag false (acceptance 1);
- unread DM -> true; muted DM with unread -> true (acceptance 2);
- self-chat with unread only -> false (acceptance 3);
- unread mentions only -> true (acceptance 4); every-unread-cleared scene ->
  false (acceptance 4 reset half);
- `native-controller-history-test.cpp` keeps its live-epoch counter witness:
  a channel with live unread keeps the launcher flag off through
  topic/stream counter updates and after they zero out.

Acceptance 5 (`native-desktop` publishes 1/0 on flag transitions) is held by
the unchanged `NativeDesktop::setUnreadCount` -> `publishUnreadBadge(count >
0)` path plus the 0/1 hand-off at `main.cpp`.
