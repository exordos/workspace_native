# Mail connect: provider preset quick-select (#1442)

Clones the reference behaviour introduced by workspace_ui PR #472
("Improve mail connection setup and unify panel rows") as observed at
workspace_ui `a0f5a195497da65f15c66b5699f7892a8848b82a`.

## Reference contract

- `packages/web/src/applications/mail/features/mailbox/mail-connect-dialog.ui.tsx`:
  when presets exist the dialog renders a required "provider" Select as the
  FIRST form field (above email/password). Options are all presets plus a
  trailing "Custom" option; the first preset is preselected.
  `isCustom = presets.length === 0 || selected === CUSTOM`.
  When a preset is selected only email + password remain visible: the
  `imapHost`/`smtpHost` fields AND the advanced disclosure (username, ports,
  TLS selects) all live inside the custom-only `<fieldset hidden={!isCustom}>`,
  and the submitted payload omits `username` (always `undefined`) and carries
  the preset's `imap`/`smtp` objects verbatim.
  With "Custom" (or when presets are empty) the form keeps the pre-#472 shape:
  optional username + imapHost/smtpHost + advanced ports/TLS
  (defaults imap 993 / smtp 465, TLS implicit|starttls).
- `packages/web/src/applications/mail/features/mailbox/mail-presets.lib.ts`:
  `parseMailPresets(raw)` parses a JSON array from the build-time env var
  `VITE_MAIL_PRESETS` (never contains passwords). Validation per item:
  `id`/`name` non-empty (after trim) strings, `imap`/`smtp` objects with a
  non-empty (after trim) `host` string, an integer `port` in 1..65535 and
  `tls` one of `implicit`|`starttls`; invalid items are filtered out and
  malformed JSON yields `[]` (custom-only fallback).
- i18n keys `mail.connect.provider` / `.providerPlaceholder` / `.custom`:
  en "Email service" / "Choose an email service" / "Custom";
  ru "Почтовый сервис" / "Выберите почтовый сервис" / "Другая почта".

## Native design

- Preset source: the reference reads `VITE_MAIL_PRESETS` at bundle build time.
  The native equivalent is the CMake cache variable
  `WORKSPACE_NATIVE_MAIL_PRESETS` (JSON array string, empty by default),
  compiled into `workspace-native-core` as
  `WORKSPACE_NATIVE_MAIL_PRESETS_JSON` on the `native-external-accounts.cpp`
  source (same house pattern as `WORKSPACE_NATIVE_DEFAULT_LOGIN_ORGANIZATION_*`).
  Presets are therefore immutable at runtime, exactly like the reference build.
- Parsing: `NativeExternalAccounts::parseMailPresets(rawJson)` is a direct
  port of `parseMailPresets` (same validator predicates, same filtering and
  empty-result fallbacks). The parsed list is published once as the
  `mailPresets` read-only Q_PROPERTY on the account store; the dialog binds
  through it (`store.mailPresets`), so no QML-bound getter recomputation is
  involved.
- Dialog (`qml/NativeMailConnectDialog.qml`):
  - New `mailConnectProvider` row (ComboBox, house Basic template) plus its
    label `mailConnectProviderLabel`, rendered as the FIRST form field only
    when presets exist; first preset preselected; trailing option is the
    translated "Custom".
  - `imapHost`/`smtpHost` rows, the `mailConnectAdvanced` disclosure and the
    advanced grid become visible only in the custom state
    (`!hasPresets || Custom selected`), mirroring the reference
    custom-only fieldset.
  - `submit()` in the preset state sends the preset `imap`/`smtp` endpoints
    verbatim (the store re-validates them as it already does) and an empty
    `username`, which `connectMailbox` omits from the envelope - the same
    observable payload as the reference (username `undefined`).
  - The provider row joins the #1136 keyboard focus ring as the first stop.
- Deviations (recorded):
  - The reference `Select` placeholder ("Choose an email service") is never
    visible because the first preset is always preselected; the native
    Basic ComboBox has no placeholder, so the string is exposed as the
    row's `Accessible.description` (kept in both locale catalogs).
  - Qt exposes no `<fieldset disabled>` equivalent; the existing dialog-level
    `enabled: !dialog.pending` form gating already covers this contract.

## Acceptance (extended CTest group `native-mail`)

1. With presets loaded: first option preselected, provider model is the
   preset names + Custom, and the imapHost/smtpHost rows and the advanced
   disclosure are hidden until Custom is selected.
2. Submitting with a preset sends the preset imap/smtp endpoints and no
   username; submitting with Custom sends the typed hosts and the advanced
   defaults, preserving the pre-#1442 payload shape.
3. Malformed preset JSON leaves the store with an empty preset list and the
   dialog in the custom-only shape (no provider row).
4. ru + en labels: "Email service" / "Почтовый сервис",
   "Custom" / "Другая почта" resolve through the locale catalogs.
