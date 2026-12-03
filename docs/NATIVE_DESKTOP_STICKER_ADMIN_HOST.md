# Sticker catalog administration: dialog host and permission-gated launcher

Status: draft (subtask #1180 of #1120). Import (#1181), editor (#1182) and
delete (#1183) get their own design sections when those lanes start; this
document reserves their seams.

Reference oracle: `workspace_ui` sha `593a1206e5ee4dd31dbf5648b7ea7761a7c60e66`.

- `packages/web/src/applications/messenger/features/manage-stickers/sticker-admin.ui.tsx`
- i18n keys `sticker.manage*`, `sticker.importTask`, `sticker.editTask`,
  `sticker.discard*`, `sticker.keepEditing`, `sticker.forbidden`,
  `sticker.operationError` (en and ru values quoted below from that sha)

## Scope of this document

1. The launcher row in the sticker picker footer, visible only when the
   owner's IAM permissions include `workspace.sticker_catalog.manage`.
2. The admin dialog shell: geometry, scrollable body, busy rule, Escape
   handling, focus restore to the trigger.
3. The two-task switch (import / edit) with the dirty guard, the pending
   edit id, and the discard confirm footer.

The import panel, the metadata editor and the delete flow are separate
subtasks (#1181, #1182, #1183). This lane ships their placeholder bodies and
the shared state the reference exposes: `busy`, `dirty`, `pendingEdit`,
`editId`, `editVersion`.

## Permission seam

`Session` already parses the identity reply's `permissions` array and caches
manage flags with the `workspace.topic_summary_settings.manage` precedent
(`src/session.cpp`, `m_summaryGatesAllowed` block). Mirror that shape:

- `Session`: parse `workspace.sticker_catalog.manage` into
  `m_stickerCatalogManage` on every successful identity (renewed or fresh),
  expose `bool canManageStickerCatalog() const`.
- `NativeController`: `Q_PROPERTY(bool canManageStickerCatalog READ ...
  NOTIFY sessionStateChanged)` so the launcher row re-binds after renewal.
  The reference re-checks the permission before every mutation
  (`sticker-admin-request.hook.ts`); the mutation-side re-check belongs to
  #1181-#1183 because no mutation exists in this lane.

## Launcher row

Reference trigger row (`sticker-admin.ui.tsx`):
`w-full border-t border-border-subtle p-3 text-sm text-text-muted hover:bg-card-bg`,
label `sticker.manage`.

Native: a footer `Button` (flat, full width) at the bottom of
`qml/NativeComposerStickerPicker.qml`, `objectName:
"composerStickerManageRow"`, `visible: controller.canManageStickerCatalog`
threaded through from `Main.qml` (`NativeComposerStickerPicker` instantiation
near `composerStickerPanel`). It emits `manageRequested()`; the shared media
panel host in `Main.qml` opens the dialog and restores focus on close.

## Dialog shell

New `qml/NativeStickerAdminDialog.qml`, a `Popup` in the existing
`Native*Dialog` family (precedent: `NativePollManagementDialog.qml`).

Reference geometry (`AppDialog` props at the sha): `max-w-2xl
w-[calc(100%-2rem)]` positioned `top-[4vh]`, `scrollBody`. Native mapping:
width `min(672, window.width - 32)`, top margin `0.04 * window.height`,
`Flickable` body with the header title `sticker.manage` plus description
`sticker.manageHelp` and the task switch above the content.

- Close button hidden while `busy` (`showCloseButton={!busy}`).
- Closing while `dirty` replaces the footer with the discard confirm instead
  of closing (`onOpenChange` guard in the reference).
- Escape: the reference stops Escape propagation
  (`onEscapeKeyDown: stopPropagation`), so Escape closes neither the dialog
  nor the media panel behind it. Native: exclude `CloseOnEscape` from the
  close policy and swallow the key so the picker behind keeps its state.
- Focus restore: on close, `forceActiveFocus()` returns focus to the
  launcher row (`onCloseAutoFocus` preventDefault + `onRestoreFocus`).

## Task switch and dirty guard

Reference: two-button grid (`bg-card-bg p-1`, active cell `bg-bg-elevated
text-text-primary`), labels `sticker.importTask` / `sticker.editTask`,
aria label `sticker.manageTasks`; both cells disabled while `busy`.
Switching tasks (or closing) while `dirty` sets `pendingEdit` (the id being
left) and shows the discard confirm footer:

- text `sticker.discardHelp`, buttons `sticker.keepEditing` (cancel) and
  `sticker.discard` (accent).
- Discard with a pending edit id re-enters the editor for that id
  (`edit(pendingEdit)` bumps `editVersion` and switches to the edit task);
  discard without one closes the dialog.
- Closing (no pending id) resets `pendingEdit` and shows the same footer.

State lives on the dialog root as plain properties: `task` (0 = import,
1 = edit), `busy`, `dirty`, `editId`, `pendingEdit`, `editVersion` (the
editor remount key in #1182). Placeholder bodies keep objectNames
`stickerAdminImportBody` and `stickerAdminEditBody` for the sibling subtasks.

## i18n contract (en / ru quoted at the sha)

| key | en | ru |
| --- | --- | --- |
| `sticker.manage` | Manage sticker catalog | Управление каталогом стикеров |
| `sticker.manageHelp` | Shared sticker catalog. Choose a task: import an archive or edit/delete an existing sticker. | Общий каталог стикеров. Выберите задачу: добавить архив или изменить/удалить существующий стикер. |
| `sticker.manageTasks` | Catalog management tasks | Задачи управления каталогом |
| `sticker.importTask` | Import ZIP | Импорт ZIP |
| `sticker.editTask` | Edit stickers | Редактирование |
| `sticker.discardHelp` | You have unsaved changes. Discard them? | Есть несохранённые изменения. Отменить их? |
| `sticker.keepEditing` | Keep editing | Продолжить редактирование |
| `sticker.discard` | Discard changes | Отменить изменения |
| `sticker.forbidden` | You do not have permission to manage stickers. | Нет права на управление стикерами. |
| `sticker.operationError` | Operation failed. Check the input and try again. | Операция не выполнена. Проверьте данные и попробуйте снова. |

Every new user-visible string also lands in
`packages/native/translations/workspace_ru.ts` (catalog guard; keep the
lrelease vanished-entry rule from the process docs in mind when merging).

## Test seams (`native-window` group)

- `composerStickerManageRow` absent when the mocked identity lacks
  `workspace.sticker_catalog.manage`, present with it (a lookalike
  `...catalog.read` permission must not unlock it).
- Opening via the row shows `stickerAdminDialog`; focus is on the
  `stickerAdminTaskImport` cell; after close focus returns to the launcher
  row. Geometry: `min(672, W-32)` centered, `y = 4%` of the overlay height.
- Escape while the dialog is open closes neither the dialog nor the sticker
  panel (deviation-pinned: reference stopPropagation).
- Closing while `dirty` shows `stickerAdminFooterConfirm`;
  `stickerAdminKeepEditing` keeps the dialog open with the current task; an
  edit request (`requestEdit` seam) while dirty sets `pendingEdit`, and
  `stickerAdminDiscard` then enters the edit task carrying that id
  (`stickerAdminEditId` witness, `editVersion` bump). Discard without a
  pending id closes and restores focus. The task cells themselves switch
  freely while dirty - the reference guards only the close path and the body
  edit requests (`setTask` is ungarded in `sticker-admin.ui.tsx`).

## Deviations

- AppDialog is a Radix shell; the native Popup reproduces only the observed
  contract (geometry, busy, Escape stop, focus restore). No backdrop-click
  contract is asserted until a reference test pins one.
- Tab-order: this Qt build has no per-item tab chain; the dialog exposes the
  documented focus contract through explicit stops (task buttons, footer
  buttons), same as existing dialogs.
