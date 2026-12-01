# Native "Sign in again" reauth form (#1072)

Part of #1067. The ledger (#1070) and the mark-on-expiry guard (#1071) ship:
expired or idle-expired remembered accounts carry `reauthRequired` and the
controller already owns the reauthorize plumbing (`setReauthTarget`,
`restoreReauthorizedSavedAccount`, the `reauthDifferentUser` login rejection
at `src/native-controller.cpp:10878-10895`). This document covers the missing
user-facing surface: the form, its entry points and its copy.

## Reference contract (workspace_ui master 9c27376eb9e1)

- Strings (`packages/web/src/i18n/locales/en.json:108-113`, ru.json same
  lines): `reauthTitle` "Sign in again" / "Войти снова"; `reauthRequired`
  "Sign-in required" / "Нужно войти снова"; `reauthSessionEnded` "Your
  session ended. Sign in again to continue." / "Сессия завершилась. Войдите
  снова, чтобы продолжить."; `reauthDifferentUser` "Use the credentials for
  this account to sign in again." / "Войдите с логином и паролем этого
  аккаунта."; `reauthProjectUnavailable` "This account no longer has access
  to this project." / "У этого аккаунта больше нет доступа к проекту.";
  `reauthFailed` "Could not sign in again. Check your credentials and try
  again." / "Не удалось войти снова. Проверьте данные для входа и попробуйте
  ещё раз."
- Switcher entry (`widgets/top-bar/top-bar-workspace-session-switcher.ui.tsx`):
  a reauth-required row carries a warning badge (12 px warning icon in a
  `bg-bg-elevated` circle at the row glyph corner) and its action opens an
  `AppDialog` titled `auth.reauthTitle` with description `auth.reauthSessionEnded`
  and a cancel button; the dialog embeds the regular `WorkspaceLoginForm`
  with `reauthAccount` set (`:414-439`).
- Login form reauth mode (`features/workspace-login/workspace-login-form.ui.tsx`):
  with `reauthAccount != null` the title becomes `auth.reauthTitle` (`:451`),
  the credentials-step description becomes `auth.reauthSessionEnded` (`:454`),
  the form renders embedded (`min-h-full` instead of `min-h-screen`, `:467`)
  and reuses the identical credentials + OTP steps; on submit failure the
  inline error carries `reauthFailed`, and the different-user outcome carries
  `reauthDifferentUser`.

Figma token unavailable (401 verified this pass) - mockups not consulted; the
reference code above is the design oracle, and the form reuses the existing
native login chrome pixel-for-pixel rather than inventing layout.

## Native design

Files: `packages/native/qml/Main.qml` (login panel), `packages/native/qml/
SessionSwitcher.qml`, `src/native-controller.cpp` (row projection only).
No new C++ contracts: the form drives the merged seams from #1070/#1071.

1. Row projection. `NativeController::sessionSwitcherSessions()`
   (`src/native-controller.cpp:14600`) adds `reauthRequired` (bool) to each
   row, read from the vault row the ledger maintains
   (`src/session-vault.h:28`). `savedAccountsChanged` already notifies on flag
   moves, so no new signal is introduced.
2. Switcher entry. `qml/SessionSwitcher.qml` renders the warning badge for
   rows with `reauthRequired` and, instead of switching, routes the row click
   to `Main.qml` (signal `reauthRequested(accountId)` on the switcher).
3. Reauth card in Main.qml. The existing login panel gains a reauth mode:
   a card reusing the login title/description handles (Main.qml `loginTitle`
   at :2306 / `loginDescription` at :2318 shape) bound to the reauth copy -
   title `reauthTitle`, description `reauthSessionEnded` - with the normal
   credentials + OTP steps and a cancel control. On open Main.qml calls
   `controller.setReauthTarget(accountId)` (already wired: a later login whose
   verified owner matches restores the session through the ledger seam; a
   different owner is rejected with the `reauthDifferentUser` result).
4. Error mapping. The login completion error `reauthDifferentUser` maps to the
   `reauthDifferentUser` copy; any other submit failure maps to `reauthFailed`;
   when the ledger restore reports the account lost project access the card
   shows `reauthProjectUnavailable` and closes the credentials steps. The
   `reauthRequired` label is the badge tooltip/accessibility name.
5. Catalog. All six strings get `tr()` entries under their QML context and
   land in `packages/native/translations/workspace_ru.ts` (the guard
   `currentPublicSourceMessagesExistInTheReviewedCatalog` extracts per-context
   and compares - add the context/source pair for every call site).

Test handles: `reauthCard`, `reauthTitleText`, `reauthDescriptionText`,
`reauthErrorText`, `reauthBadge-<accountId>` (switcher row).

## Acceptance -> tests (native-window group + native-native-locale)

1. `reauthFormSurfacesForFlaggedAccount`: a flagged remembered account shows
   the badge in the switcher; activating it opens the card titled
   "Sign in again" with the session-ended description; no session switched.
2. `reauthFormSubmitClearsFlagAndRestoresScope`: completing the credential
   flow for the flagged account's own user closes the card, the ledger flag
   clears and the conversation scope reopens (mirrors merged controller case
   `reauthTargetRestoredLoginClearsFlagAndReopensCachedScope` at the UI layer).
3. `reauthFormRejectsDifferentUser`: submitting another user's credentials
   shows the `reauthDifferentUser` text and keeps the flag.
4. `reauthProjectUnavailableStateShown`: the lost-project outcome shows the
   `reauthProjectUnavailable` copy.
5. Catalog guard green: the six en/ru pairs resolve (native-native-locale).

## Out of scope

- Session auto-restart UX beyond clearing the flag (parent integration).
- Any change to logout semantics or the ledger layout.
