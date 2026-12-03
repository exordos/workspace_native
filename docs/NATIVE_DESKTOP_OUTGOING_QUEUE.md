# Durable outgoing messages

Issue #9 adds restart recovery for composer text sends, including serialized
quotes, mentions and attachment references. Poll creation and realtime cursors
retain their separate workflows. The pinned React outbox is not persistent.

## Storage and admission

Reuse the owner-scoped `NativeDraftStore` SQLite database and the bounded
`NativeDraftService` worker. A separate outgoing table contains immutable client
UUID, exact stream/topic, payload, captured draft identity and creation time.
There is at most one unresolved send per conversation, with explicit record/count
and aggregate byte limits. Writes commit with the existing FULL/WAL transaction
before any POST. A storage failure leaves the input and sends no request.
The queue is independent of evictable history cache settings.

Ordinary bodies and captured public draft text have the same private filesystem
boundary as durable drafts. Encrypted entries contain the already encrypted wire
payload and public key-generation identifiers only: no plaintext, group keys or
private key material. The existing key vault pending-request table concerns key
requests, not message sends; it is not an outgoing-message store.

## Identity and recovery

The current backend `V2Store.create_message` derives the visible placement UUID
with UUIDv5(topic UUID, client UUID) and deduplicates the immutable client UUID
under the authenticated owner. Message GET accepts the placement ID and legacy
public aliases; a new client UUID is not a GET address.
Keep both the client ID and confirmed visible ID. Transport failures, timeouts,
rate limits and server errors schedule a retry after 3 seconds, doubling up to
60 seconds and respecting longer `Retry-After` values. Each retry starts with
canonical GET. A matching message completes the send. An authoritative 404
allows replay of the original request body and client UUID. A create conflict
or an unusable success response schedules GET-only reconciliation. A mismatched
canonical message or a permanent rejection leaves the entry available for
explicit recovery.

Automatic replay uses a durably admitted entry in the open, authorized
conversation. Changing account, project or conversation suspends the timer.
The owner's pending retry resumes when that conversation is authorized again
in the same session. At startup and after logout, the client restores the
owning queue and checks canonical status. A restored entry requires an explicit
Retry to POST.

The pending message uses a red outline after an error, including while a retry
is in progress. The recovery status stays visible while Check or Retry runs.
Check, Retry and Discard remain available between attempts.
One unresolved entry blocks a new send to that conversation while leaving
draft editing usable.
Sending the unchanged ordinary draft again performs the same checked Retry.
Other conversations can send independently. Queue state is published only after
owner, transport, catalog, destination and cache lifecycle checks. An encrypted
entry can be checked while keys bootstrap, but Retry requires the original key
and its unchanged deletion revision in the current vault lease. It never
re-encrypts under a replacement key or silently converts to plaintext.

A confirmed server message is distinct from external-provider delivery. Canonical
readback retires the client queue and never creates a new message to retry an
external provider. The backend worker's one-hour new-send expiry does not expire
a client's UUID. This client queue does not infer provider delivery from elapsed
time or transport errors; provider-delivery presentation is separate work.

### Other Native create requests

Client UUIDs identify new channels, topics, polls and their options, forwarded
messages, Messenger drafts, calendar events, external accounts and summary
endpoints. Direct and self-chat creates send the client-computed UUID of the
project and participant pair, matching the backend's canonical identity.
Reaction creates carry the mutation's UUID. Folder and Mail draft creates
retain their UUID while the same request remains unresolved and verify a
failed or conflicting response using the corresponding GET.

The multipart file endpoint allocates its own attachment UUID. It needs a
server contract for client-selected upload identities. Message retries keep
the original attachment references in the immutable request body.

## Completion and lifecycle

Only exact own canonical message verification completes an entry. Consume only
the captured draft snapshot: edits made during a send or after restart survive,
including editing away and back to the same text. Persist queue retirement;
if retirement fails, retain an unresolved entry and reconcile again, never POST
blindly. Deletion observation and the final retirement commit share a short
cancellation guard: deletion before commit rolls back both changes, preserving
the draft and recoverable queue entry. SQL statements and their busy waits are
outside the guard. Deletion after the durable commit completes the send without
putting the deleted message back into the visible history or cache.
Logout/account switch stop publication and preserve the owning queue;
explicitly forgetting a saved account discards that owner's queued sends before
removing its credentials. Access loss prevents both replay and body publication.
Discard stays busy until its owner-scoped deletion commits, including during
cache replacement or key deletion; a failed delete keeps the entry available for
an explicit retry. The modal discard confirmation pauses visible-message read
acknowledgements until it closes; cancelling it preserves the pending send.

Schema migration is additive and transactional. Older versions must fail closed
on the newer schema rather than replaying or rewriting queue records. Returning
to an older build does not remove data; upgrading reopens it. No server schema or
API change is required.

## Required validation

Before product changes, reproduce a committed send with a lost acknowledgement,
process restart and duplicate retry on the unmodified controller. Then cover
pre-POST durable admission, original UUID/body recovery, placement identity mapping,
malformed/conflicting readback, 404-only replay, storage failure/capacity,
owner switching, destination revocation, edited drafts, account forgetting,
encrypted cold-start bootstrap and original-key deletion. Run storage/controller
regressions and actual visible Qt Quick status/retry scenarios in both locales
and themes. Linux fixtures establish client behavior; live provider delivery,
real OS credential-store restart, Windows and macOS remain separate acceptance.
