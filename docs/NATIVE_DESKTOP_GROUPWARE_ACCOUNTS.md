# Connecting Mail and Calendar accounts

In a signed-in Workspace project, open the profile menu and expand
**External accounts**. Select **Connect service**, choose **Mail (IMAP/SMTP)**
or **Calendar (CalDAV)**, then select **Next**. Mail accepts an email
address, an optional username, a password, and the IMAP and SMTP hosts, ports,
and TLS modes. Calendar accepts
an HTTPS CalDAV URL, username, and password. Use an application password if
the provider requires one.

The native controller submits the form to the project's authenticated
`POST /api/workspace/v1/external_accounts/` endpoint with provider
`imap_smtp` or `caldav`. The client sends the password only in the registration
request and clears it from the form on close or owner change. It retains the
request identity across retries in the same form. If the registration result
cannot be established by reading the account back, the form locks the
submitted settings and offers an unchanged retry or cancellation. A successful registration
means Workspace accepted the account. The backend performs initial provider
discovery and synchronization asynchronously. Existing Mail and Calendar
refresh and realtime handling surface the imported data.

The form keeps the inputs available after a failed request and closes on
account, project, or server change. The External accounts list loads the
current project's linked accounts on expansion and reloads after registration. Mail rows show the address or account
label. Calendar rows show the account label or the username and server hostname.
The list indicates whether synchronization is pending, active, stopped or needs
attention. The next expansion fetches the latest status from Workspace.

Use the three-dot menu beside a linked account to edit its display name or
replace its password. A new password reconnects a disabled account. Workspace
keeps the original connection address and username for the linked account.

Delete asks for confirmation. Workspace deletes the configuration when it has
no imported data or pending outgoing mail. When Workspace rejects deletion of
an enabled account, the client tries to disconnect it through the account
update endpoint. A disconnected account stays in the list and keeps its
imported data. Pending mail can also prevent disconnection.

## Guarded text submission (protocol only)

The compose button does not yet invoke this protocol. The sender must capture a
verified session, project, user, sending account, address and the account's
Drafts folder before accepting a new text message. The helper confirms the
folder, creates a draft with a new UUID, and verifies the returned account,
content and exact revision. It requests send for that UUID and revision. A
server that rejects the revision field must never receive an unguarded retry.
This protocol does not update existing drafts or carry attachments, CC/BCC,
HTML, or thread references.

A 412 leaves the saved draft in place. A lost send response is reconciled by
reading the same message UUID under the originating session, not by resending.
Queued is not sent. Wire the UI so that an unresolved attempt cannot be
silently replaced with a new UUID; preserve the draft and show the actual
outcome. Do not log addresses, message bodies, or revision values.

## Verification

Run the focused registration cases in `native-controller-inbox-test`:

```sh
ctest --test-dir packages/native/build --output-on-failure -R '^native-controller-inbox$'
```

The loopback fixture checks the request bodies for both providers, read-back
after a conflict, automatic list refresh, editing, delete and disconnect,
status and identity projection, and coexistence with Zulip. In a desktop session, open both forms from the profile
menu, check their editable fields and cancel each form. A provider synchronization check requires a Workspace
project with permission to add external accounts and working test-provider
credentials.

Test the protocol without any connected mailbox:
```sh
ctest --test-dir packages/native/build --output-on-failure -R '^native-mail-text-submission$'
```
