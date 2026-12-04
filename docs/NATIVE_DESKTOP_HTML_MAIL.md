# HTML email in the native reader

The Workspace mail model preserves HTML and plain MIME alternatives. Search,
previews and the fallback reader continue to use plain text. The HTML reader
uses a separate off-the-record WebEngine profile with an opaque origin.
Sender scripts and WebEngine network access are disabled; the policy permits
inline styles and image data but not frames, plugins, media, fonts or forms.
Only an intentional link activation opens an HTTP(S) or mailto URL externally.

A MIME Content-ID can resolve only to an owner-scoped file also present in the
current message's attachments. The reader bounds the number, sizes and decoded
dimensions of inline raster images. It discards in-flight transfers on account
or message changes. Messages imported by an older backend may not have a
Content-ID mapping; their unavailable inline images never fall back to a
network URL.

External HTTPS pictures are not contacted when a message opens. Per-message
approval starts a separate credential-free image loader, not WebEngine
navigation. The loader requires public addresses, pins them before connecting,
verifies TLS against the original hostname, and repeats validation for HTTP
redirects. Limits on count, bytes, decoded dimensions and time keep work
bounded. The HTML view accepts only validated raster data returned to the
current message, and omits obviously hidden or tiny image tags. External
loading after opt-in can still reveal that the mail was viewed to an image host.

The Linux X11 mail test confirms native rendering of styled pixels and the
owner-scoped inline image, no automatic fetch of an external URL, and the
separate plain-text path. Native and backend tests should be run separately,
and Mail.ru comparison captures must not contain unrelated email headers.
