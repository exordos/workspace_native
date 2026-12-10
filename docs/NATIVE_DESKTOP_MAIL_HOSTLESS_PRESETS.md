# Mail connect dialog: hostless presets via serverHost (issue #1474)

Status: implemented (store parser + dialog field + merge-on-submit +
witnesses land in this PR). Parity-preserving mirror of upstream
workspace_ui PR #474 at `48e49874aeffeae3d16960e0f7e05aea81e0bb44`. No
deviation from the reference design is proposed.

## Reference contract

Source of truth: `packages/web/src/applications/mail/features/mailbox/`:

- `mail-connect-dialog.ui.tsx:26-30` - `MailPreset` gains
  `serverHost?: string`; `imap`/`smtp` become `Omit<..., "host"> &
  { host?: string }` (host optional).
- `mail-connect-dialog.ui.tsx:54-55` -
  `needsServerHost = preset != null && (!preset.imap.host ||
  !preset.smtp.host) && !preset.serverHost?.trim()`.
- `mail-connect-dialog.ui.tsx:75-88` - submit resolves
  `serverHost = preset.serverHost?.trim() || typed value`, then merges into
  both endpoints: `{ imap: { ...preset.imap, host: preset.imap.host || serverHost },
  smtp: { ...preset.smtp, host: preset.smtp.host || serverHost } }`. No
  preset match in non-custom mode aborts submit (`servers == null`).
- `mail-connect-dialog.ui.tsx:148-161` - the serverHost field renders only
  when `needsServerHost`: label `t("mail.connect.serverHost")`, type text,
  required, pattern `\S+`, placeholder `mail.example.com`, autoComplete off.
- `mail-presets.lib.ts:9-13,27` - `isEndpoint` accepts an absent host (host
  must be absent or a non-blank string); `isPreset` accepts `serverHost` only
  when absent or a string.
- i18n key `mail.connect.serverHost`: en `"Organization mail server address"`
  (`en.json:2114`); ru value taken verbatim from `ru.json:2131` at the same
  sha.
- `packages/web/.env.example:34-35` - `VITE_MAIL_PRESETS` documents a
  hostless mailcow preset `{ "imap": { "port": 993, "tls": "implicit" },
  "smtp": { "port": 465, "tls": "implicit" } }` and the optional
  `serverHost` note.

## Native seams (current shape, #1442)

- `packages/native/src/native-external-accounts.cpp`
  - `:35` presets parse from the compiled-in build channel JSON.
  - `:649+` `parseMailPresets` - direct port of `mail-presets.lib.ts`;
    endpoint validation currently REQUIRES a host string.
  - `:537-545` `connectMailbox` re-checks endpoints and rejects empty
    `host` per endpoint - the hard blocker for hostless presets.
- `packages/native/qml/NativeMailConnectDialog.qml`
  - `:27` `presetList` from `store.mailPresets`.
  - `:89-95` `presetEndpoint()` submits preset endpoints verbatim.

## Design

Mirror the reference exactly:

1. Store validation (`parseMailPresets`): endpoint valid when `host` key is
   absent OR a non-blank trimmed string; preset accepts optional
   `serverHost` when absent or a string. Endpoints keep an explicit `host`
   key only when the JSON carried one (absent host => no key, not empty
   string, mirroring `Omit & { host?: string }`).
2. Dialog: add `serverHostInput` (single-line text field) rendered only when
   the selected preset has at least one endpoint without `host` AND the
   preset carries no non-blank `serverHost`. Placeholder
   `mail.example.com`, required (`\S+`), autocomplete off - same geometry
   and ordering as the reference field (after the preset rows, before the
   advanced section).
3. Submit: `host = endpoint.host (preset-fixed) || (preset.serverHost?.trim()
   || typed serverHost)`. Preset with a fixed host keeps it verbatim;
   presets with fixed hosts show no extra field and submit exactly as in
   #1442. Custom mode is unchanged.
4. i18n: add `mail.connect.serverHost` to `workspace_ru.ts` (catalog guard)
   with the reference ru text; en text from the reference `en.json`.
5. connectMailbox seam: accept endpoints whose host arrives merged (no
   behavioral change needed beyond accepting non-empty merged hosts); blank
   hosts still rejected.

## Acceptance (map to issue #1474)

(a) `native-mail` store cases: hostless endpoints + optional string
    `serverHost` validate; blank/malformed present hosts still rejected.
(b) Window case: select hostless preset => serverHost field appears; submit
    sends the typed (or preset `serverHost`) host merged into BOTH imap and
    smtp endpoints (assert the request DTO).
(c) Window case: preset with fixed hosts shows no serverHost field and
    submits unchanged (extend the existing #1442 pin).
(d) Label sourced from `mail.connect.serverHost` in both locales (locale
    catalog guard + window text check).

Window case lands in the mail window buckets (gen-test-buckets regen if a new
case name is added).
