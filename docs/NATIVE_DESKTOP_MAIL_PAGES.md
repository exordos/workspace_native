# Native mail list pages

A modern Workspace server receives one folder-scoped request with
`folder_uuid` and `page_limit=50` for the first page of a normal folder. Next
uses the reported `X-Pagination-Marker`; Previous reuses a known cursor.
The cursor is not an offset or a count. No requests for later pages are needed
before the first page appears.

A bounded in-process cache can paint a recently seen page immediately. The
existing owner-scoped SQLite cache can paint saved headers after relaunch,
once the session and current folder have been resolved. It does not retain
bodies, attachments, recipients or snippets; opening a saved summary asks
the server for the full message. Network replies supersede saved views, and
permission failures remove them. Account/project switches retire the active
view and outstanding replies.

A server that rejects the folder scope can use the legacy collection path
with local pages. Drafts still combine the imported-message collection and the
Workspace-draft collection, then paginate the merged rows locally. A user
starting a search or unread filter can search across the folder via a bounded
folder-scoped traversal, rather than only the current page. That traversal
is not part of opening the folder.

The footer uses the Workspace mail-control palette, with Previous, page
number and Next. No total is inferred from a missing cursor.
