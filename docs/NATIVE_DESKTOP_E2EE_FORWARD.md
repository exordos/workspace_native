# Native encrypted chat forwarding (issue #1100)

Status: design. Slice 1 (encrypted sources) is implemented on branch
`cassi/e2ee-forward-1100` (PR #1130); slice 2 (encrypted destinations) is
specified here and lands on the same branch.

## Reference contract (workspace_ui 9c27376eb9e15b02f8733c5174e677cc4116d8fd)

- `packages/web/src/applications/messenger/features/timeline/forward/workspace-forward-message.lib.ts`
  admits `payload.kind === "e2ee"` sources (lines 59-66). Without a decrypted
  snapshot the forwarded body is the protected snapshot
  `[Encrypted message](urn:secret:v1:<stream>:<key>:<envelope>)` built by
  `protectedForwardSnapshot` (lines 36-46); with `decryptRealChatMessage`
  results supplied, the decrypted plaintext becomes the body (lines 86-95).
- `workspace-forward-message.ui.tsx` `submitForward`: when the destination
  `stream.encryption === true`, decrypt every encrypted source, fence the
  batch with `subscribeRealChatKeyChanges` plus `sourcesCurrent()` re-checks
  (any key change or stale source aborts with `e2ee.cryptoUnavailable`),
  acquire a chat crypto session and send via `session.send` with
  `expectedKeyUuid = sendKeyUuid`. Ordinary markdown forwards to unencrypted
  destinations keep the plain send route and are validated before a new direct
  chat is created.
- Error text (en.json:1690 / ru.json:1703): "Encryption is unavailable for
  this chat or local key storage could not be opened." (`e2ee.cryptoUnavailable`).
- States: key available / key missing / key revoked mid-send (nothing posted);
  encrypted source -> unencrypted destination (protected snapshot survives);
  encrypted source -> encrypted destination (re-encrypted plaintext); plain
  source -> encrypted destination (encrypted send).

## Native state after slice 1

- `fetchForwardSources` admits `e2ee` sources; `buildForwardSnapshot` emits the
  protected-snapshot urn (`protectedForwardSnapshot`, native-controller.cpp),
  mirroring the base64url-no-pad re-encoding capped at 40000 chars.
- Plain forward to an encrypted destination is still refused
  (`forwardDestinationRefusal`, "Forwarding to encrypted chats is not
  supported.") and the forward destination picker hides encrypted streams
  (`streamPickerRows`). That refusal stays until the crypto submit route below
  exists: unproven plaintext must never reach an encrypted chat.

## Slice 2 design: encrypted destinations

1. Destination resolution. `forwardDestinationRefusal` becomes three-valued:
   unknown stream (unchanged refusal), unencrypted (admitted, unchanged),
   encrypted (admitted only when the chat crypto session is usable for the
   destination: chat key vault available on the current owner lease and
   `stream.security.currentKey` a UUID with `viewer == session user`). When
   resolution yields encrypted-but-unusable the refusal is the localized
   `cryptoUnavailable` text above - visible in the forward modal alert.
2. Submit route. `postForward` re-gates with the same resolution at dispatch
   (it already does) and, for an encrypted destination, switches to an
   encrypted dispatch instead of the plaintext POST:
   - body text: for each source - markdown/poll sources keep the snapshot
     text; e2ee sources are decrypted from the vault key of their own stream
     (the same `NativeChatKeyVault::read` + `NativeChatCrypto::decryptMessage`
     corridor as the display decrypt-retry path); a source whose key is not in
     the vault aborts the batch with `cryptoUnavailable`, nothing posted.
   - the batch is encrypted with the destination key captured at intent build
     time (`sendKeyUuid`): `m_chatKeys->read(lease, {destination, sendKeyUuid})`
     then `NativeChatCrypto::encryptMessage`, payload
     `{kind: "e2ee", key_uuid: sendKeyUuid, content: <base64>}`.
   - key-change fence: at dispatch the destination is re-resolved from the
     current catalog; `security.currentKey != sendKeyUuid` (rotation moved
     mid-flight) or the source key changed aborts the whole batch with
     `cryptoUnavailable` and posts nothing (reference `expectedKeyUuid`
     semantics, enforced pre-dispatch rather than per-message).
   - success confirmation reuses `readForwardStatus` with e2ee echo matching
     (parsed kind `e2ee`, crypto keyUuid == sendKeyUuid), mirroring
     `matchesEncryptedSend` for the composer path.
3. Picker. `streamPickerRows(true)` includes encrypted streams when the crypto
   session is usable (per row, same predicate as 1); unencrypted rows unchanged.

## Tests (native-controller-forward-test.cpp + native-window-test)

- Plain markdown source -> encrypted destination: one POST, payload kind
  `e2ee`, `key_uuid` equals the destination currentKey, read-back echo
  confirms; final stored content is not plaintext (decrypts with the vault
  key). Vault keys provisioned via `tests/support/controller-keys-fixtures.h`.
- Destination key missing from vault: `cryptoUnavailable` error, zero POSTs.
- Key rotates mid-flight (catalog refresh changes currentKey while sources are
  being fetched - use the mock `defer` on the source GET): forward aborts with
  `cryptoUnavailable`, zero POSTs.
- e2ee source -> encrypted destination with both vault keys provisioned: body
  is the re-encrypted plaintext (round-trip via vault decrypt of the POST
  envelope yields the source text inside the snapshot block).
- e2ee source without its key: abort, zero POSTs.
- Picker: encrypted destination appears when usable, absent when the vault is
  unavailable (controller case + the existing window case
  `forwardModalPickerOmitsEncryptedConversations` for the vault-absent side).
  The refusal alert text rides the shared `forwardError` channel already pinned
  in the window forward-modal cases - no new window case for this slice.
- Existing refusals stay green: unknown destination, unknown-catalog
  destination, and encrypted destination before this feature's session
  predicate (vault off) still refuse - the refusal text changes to
  `cryptoUnavailable` only for the known-encrypted row.

## Deviations

- The fence is checked once per batch at dispatch, not per message; the
  reference `session.send(expectedKeyUuid)` aborts the batch the same way.
- Native has no `key_announced` subscribe step per forward; the vault key plus
  the catalog `currentKey` re-check is the native equivalent (same invariant:
  ciphertext is wrapped for a key the destination catalog still names).
