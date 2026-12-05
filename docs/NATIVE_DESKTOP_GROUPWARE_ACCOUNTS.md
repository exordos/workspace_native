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

## Sending a new text message

Open a folder in an active IMAP/SMTP account and choose **Compose**. The sender
shown in the new composer is taken from that account. The same sender remains
selected if the composer is minimized and another folder or account is opened.
Sending requires an unambiguous Drafts folder for that account and a server
that supports guarded submission. The initial text-only path does not send
existing drafts, attachments, CC/BCC, HTML or threaded responses.

**Send** creates a draft under the current session, verifies its account,
content and revision, and asks the server to queue that exact revision. An
unsupported server never receives an unguarded retry. A revision conflict
leaves the draft in Drafts. If a send response is lost, the app reads the same
message UUID rather than sending again. A queued status is not a delivery
confirmation. If the result cannot be confirmed, check Drafts and Sent before
writing another message. The same composer does not offer a second submit.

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
