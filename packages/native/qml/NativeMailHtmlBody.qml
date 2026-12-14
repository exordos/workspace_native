pragma ComponentBehavior: Bound
import QtQuick
import QtWebEngine

// Browser layout is intentionally limited to the body of this one message.
// Keep this profile separate from both Workspace sessions and embedded calls.
WebEngineView {
    id: view
    objectName: "mailReaderHtmlBody"
    property string markup: ""
    property var inlineImages: ({})
    property var remoteImages: ({})
    property var externalUrls: []
    property bool externalRequested: false
    // #1603: reversible external-image consent. False renders blocked remote
    // images as the localised placeholder span (sibling-injection scheme: the
    // img element itself is only hidden, so the positional stash slots of the
    // replacement pass stay stable). Flipping back re-renders from the same
    // loaded document - no network request either way beyond the one fetch.
    property bool externalAllowed: false
    // Facts published by each replacement pass (document-level, measured in
    // the isolated application world): used for the two reference fallback
    // notices and the placeholder witness.
    property bool bodyOnlyImages: false
    property int bodyPlaceholderCount: 0
    property string placeholderText: "Image"
    property int revision: 0
    // A data URL has an opaque origin rather than the app/server origin.
    readonly property string documentPrefix: "data:text/html;charset=utf-8,"
        + "%3C%21--workspace-mail-" + revision + "--%3E"
    property bool rendered: false
    signal linkRequested(string url)
    // #1431: the bounded surface consumes wheel events even when the open
    // document cannot scroll at all (#1423 measurement). Measured on the
    // window harness: NEITHER a MouseArea child of this view NOR the view's
    // own Item.wheel signal ever fires over the web surface - Chromium's
    // render delegate consumes wheel before any in-view QML item can see
    // it. The READER therefore forwards wheel from a band that lies OUTSIDE
    // the view (NativeMailReader bodyWheelBand), covering only the
    // document-empty strip below the content bottom published here. Both
    // values come from the application-world probe and are reset with every
    // document, so a long HTML document keeps its native internal
    // scrolling untouched.
    property bool bodyFitsSurface: false
    property int bodyContentBottomPx: -1

    profile: WebEngineProfile {
        offTheRecord: true
        onDownloadRequested: download => download.cancel()
    }
    settings.javascriptEnabled: false
    settings.javascriptCanOpenWindows: false
    settings.javascriptCanAccessClipboard: false
    settings.localStorageEnabled: false
    settings.localContentCanAccessFileUrls: false
    settings.localContentCanAccessRemoteUrls: false
    settings.hyperlinkAuditingEnabled: false
    settings.autoLoadIconsForPage: false
    settings.navigateOnDropEnabled: false
    settings.pdfViewerEnabled: false
    settings.pluginsEnabled: false
    settings.focusOnNavigationEnabled: false
    settings.unknownUrlSchemePolicy: WebEngineSettings.DisallowUnknownUrlSchemes

    function reloadBody() {
        rendered = false
        bodyFitsSurface = false
        bodyContentBottomPx = -1
        probeAttempts = 0
        externalUrls = []
        externalRequested = false
        // Fresh document, fresh reply token (see replyToken above). The
        // sender composes the email before anyone opens it, and nothing
        // inside the document can read runtime state back (page scripts are
        // disabled, the CSP forbids them), so the open-time millisecond
        // stamp plus this view's monotonic counter are unknowable to
        // anything the author controls. Qt.createUuid does not exist in
        // the QML global object; Date.now/Math.floor do (Math.random does
        // not - do not "simplify" toward it).
        replyToken = Date.now().toString(36) + "-" +
            (view.replyNonce + 1).toString(36)
        if (!markup.length)
            return
        // This is the first head parsed, before any sender-controlled data.
        // Lock down all active content. Permit author CSS and embedded
        // image data; loading remote resources is not part of this view.
        const policy = "default-src 'none'; script-src 'none'; style-src 'unsafe-inline'; "
            + "img-src data:; connect-src 'none'; form-action 'none'; base-uri 'none'; "
            + "frame-src 'none'; object-src 'none'; media-src 'none'; font-src 'none'"
        const document = "<!doctype html><html><head><meta charset=\"utf-8\">"
            + "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">"
            + "<meta http-equiv=\"Content-Security-Policy\" content=\"" + policy + "\">"
            + "<meta name=\"referrer\" content=\"no-referrer\">"
            + "<style>body{font:14px sans-serif;margin:0;overflow-wrap:break-word}"
            + "img{max-width:100%;height:auto}</style></head>" + markup + "</html>"
        url = documentPrefix + encodeURIComponent(document)
    }

    function sameDocument(candidate) {
        return candidate.slice(0, documentPrefix.length).toLowerCase()
            === documentPrefix.toLowerCase()
    }

    function measureBodyScroll() {
        // #1466: Back flips this view's visibility one batch before the
        // reader tears the Loader down, so a measurement dispatched from
        // onVisibleChanged(false) has its reply delivered into a view that
        // is already gone (SIGSEGV under didRunJavaScript). A hidden
        // document has no viewport to measure anyway; the visible-change
        // pass re-measures once the surface is on screen again.
        if (!rendered || !view.visible)
            return
        // Same application-world isolation and origin guard as replaceImages:
        // only the application-authored measurement runs, and only against
        // our own document; a stale reply is dropped by the prefix check.
        // NOTE: this build marshals injected replies badly (Array.isArray
        // is false on arrays), so the page returns "innerHeight;bodyBottom"
        // as a string and the fit verdict is computed here against the
        // surface height published by the reader.
        const prefix = documentPrefix.toLowerCase()
        const nonce = ++view.replyNonce
        runJavaScript(`((args) => {
            let reply = "0;0";
            if (location.href.toLowerCase().startsWith(args[0])) {
                const bottom = document.body
                    ? Math.round(document.body.getBoundingClientRect().bottom) : -1;
                // innerHeight 0 means the compositor has not handed the
                // document its final viewport yet (LoadSucceeded can precede
                // it). Publish both numbers through the title channel.
                reply = Math.round(window.innerHeight) + ";" + bottom;
            }
            document.title = "wp:m|" + args[1] + "|" + args[2] + "|" + reply;
        })(${JSON.stringify([prefix, nonce, view.replyToken])})`, WebEngineScript.ApplicationWorld)
        view.dispatchedM = nonce
        replyRetryTimer.restart()
    }
    property int probeAttempts: 0
    // #1498: runJavaScript callback replies are marshalled through the
    // view's QJSEngine inside didRunJavaScript; a reply that lands after the
    // reader torn the view down (Back flips visibility one batch before the
    // Loader goes away, #1466) dereferences a dead JS context - SIGSEGV at
    // QJSEngine::create under merge-group load. Replies are routed through
    // document.title instead: titleChanged is a signal on the view itself,
    // so a destroyed view simply never delivers, and no QJSEngine marshalling
    // is ever registered. The monotonic nonce drops stale or replayed titles.
    property int replyNonce: 0
    // The nonce alone is not authentication: the sender controls a <title>
    // element in its own markup (scripts stay disabled, the element itself
    // does not) and could forge "wp:m|999999|..." to poison the watermarks.
    // Each dispatch embeds this per-document token, unpredictable to
    // anything the sender authored, and a reply that does not echo it
    // verbatim is not a reply.
    property string replyToken: ""
    // Blink derives a title-less data document's title from its URL and
    // publishes that late write just after load commit, overwriting reply
    // titles dispatched during the load before the view ever sees them.
    // The measurement pass already survived this because its inner-height
    // retry re-dispatches; the image pass had no re-dispatch and lost the
    // reply deterministically (the external-images button then never
    // surfaces). Track the newest dispatched nonce per kind and re-dispatch,
    // bounded, until a reply of that kind is actually applied; equal or
    // lower nonces of the same kind are duplicate deliveries and drop.
    property int lastAppliedM: 0
    property int lastAppliedI: 0
    property int dispatchedM: 0
    property int dispatchedI: 0
    property int pendingAttemptsM: 0
    property int pendingAttemptsI: 0
    function handleReplyTitle(title) {
        const text = String(title)
        if (!text.startsWith("wp:"))
            return
        const parts = text.slice(3).split("|")
        if (parts.length !== 4)
            return
        const nonce = Number(parts[1])
        if (!Number.isFinite(nonce))
            return
        // Authentication first: only the application-world dispatch of THIS
        // document can echo its token, so a sender-authored <title> can
        // never acknowledge a pass; the watermark advances only for
        // authenticated replies.
        if (parts[2] !== view.replyToken)
            return
        if (parts[0] !== "m" && parts[0] !== "i")
            return
        if (nonce <= (parts[0] === "m" ? view.lastAppliedM : view.lastAppliedI))
            return
        if (!view.rendered)
            return
        if (parts[0] === "m") {
            // Validate the payload BEFORE acknowledging, then acknowledge.
            const numbers = parts[3].split(";")
            if (numbers.length !== 2)
                return
            const innerH = Number(numbers[0])
            const bottom = Number(numbers[1])
            if (!Number.isFinite(innerH) || !Number.isFinite(bottom))
                return
            view.lastAppliedM = nonce
            view.pendingAttemptsM = 0
            if (innerH <= 0) {
                if (view.probeAttempts < 60) {
                    ++view.probeAttempts
                    viewportRetryTimer.restart()
                }
                return
            }
            const surfaceH = Math.round(view.height)
            view.bodyFitsSurface = innerH - bottom > 1 && bottom < surfaceH
            view.bodyContentBottomPx = Math.max(0, Math.min(bottom, surfaceH))
        } else {
            // Validate the payload BEFORE acknowledging.
            let payload
            try {
                payload = JSON.parse(decodeURIComponent(parts[3]))
            } catch (_) {
                // A malformed title is not a reply; drop it unacknowledged.
                return
            }
            // #1603: the payload is [externalUrls, textCount, placeholderCount,
            // imgCount] - the first entry is the pre-#1603 array itself, so a
            // short array still parses and only loses the facts.
            if (!Array.isArray(payload) || payload.length < 1 || !Array.isArray(payload[0]))
                return
            const urls = payload[0]
            if (!Array.isArray(urls))
                return
            view.lastAppliedI = nonce
            view.pendingAttemptsI = 0
            if (!view.externalRequested)
                view.externalUrls = urls
            if (payload.length >= 4) {
                view.bodyOnlyImages = Number(payload[1]) === 0 && Number(payload[3]) > 0
                view.bodyPlaceholderCount = Number(payload[2])
            }
            // #1431: the replacement passes change the laid-out height
            // (data-URL images swapped in), so re-measure after every pass.
            view.measureBodyScroll()
        }
    }
    Timer {
        id: replyRetryTimer
        interval: 150
        repeat: false
        onTriggered: {
            if (!view.rendered)
                return
            if (view.pendingAttemptsM < 60 && view.dispatchedM > view.lastAppliedM) {
                ++view.pendingAttemptsM
                view.measureBodyScroll()
            }
            if (view.pendingAttemptsI < 60 && view.dispatchedI > view.lastAppliedI) {
                ++view.pendingAttemptsI
                view.replaceImages()
            }
        }
    }
    Timer {
        id: viewportRetryTimer
        interval: 50
        onTriggered: view.measureBodyScroll()
    }

    function requestExternalLink(destination) {
        if (/^(https?:\/\/[^/]|mailto:[^\s])/i.test(destination))
            linkRequested(destination)
    }

    function replaceImages() {
        if (!rendered)
            return
        // Only this application-authored script runs, in the isolated
        // application world. All replacements are validated image data.
        const prefix = documentPrefix
        const nonce = ++view.replyNonce
        const inputs = JSON.stringify([prefix.toLowerCase(), inlineImages, remoteImages, nonce,
            view.replyToken, placeholderText, externalAllowed, view.replyToken])
        runJavaScript(`((args) => {
            if (!location.href.toLowerCase().startsWith(args[0]))
                return null;
            const cidImages = args[1], externalImages = args[2], external = new Set();
            // The "original source" stash each replacement keeps is
            // application-owned state: it must not live in an HTML attribute,
            // because sender markup can prepopulate one and steer which
            // reference resolves. A plain global of this injected world
            // survives the refresh passes for as long as the document lives;
            // the message cannot reach it (page scripts are disabled and the
            // document CSP forbids them), and it resets with the document.
            const originals = window.__workspaceMailOriginals = window.__workspaceMailOriginals || [];
            const backgrounds = window.__workspaceMailOriginalBackgrounds
                = window.__workspaceMailOriginalBackgrounds || [];
            function resource(source) {
                if (/^cid:/i.test(source)) {
                    let id = source.slice(4);
                    try { id = decodeURIComponent(id); } catch (_) {}
                    return Object.hasOwn(cidImages, id) ? cidImages[id] : "";
                }
                const key = remoteKey(source);
                if (!key)
                    return "";
                return Object.hasOwn(externalImages, key) ? externalImages[key] : "";
            }
            // #1603: the external-reference set is collected BEFORE the
            // hidden-image skip below, so resource() itself stays a pure
            // lookup. A blocked remote img is hidden exactly while consent
            // is off; swallowing it from the set would drop the toggle that
            // grants that consent (the pass that hides it re-reports every
            // later pass with an empty set).
            function remoteKey(source) {
                if (/^cid:/i.test(source) || !/^(https:)?\\/\\//i.test(source))
                    return "";
                let url;
                try { url = new URL(source.startsWith("//") ? "https:" + source : source); }
                catch (_) { return ""; }
                url.hash = "";
                if (url.username || url.password)
                    return "";
                return url.href;
            }
            // The data document is static between passes (only attributes are
            // rewritten), so the query order pins each element's stash slot.
            const images = Array.from(document.querySelectorAll("img[src]")).slice(0, 512);
            for (let index = 0; index < images.length; ++index) {
                const tag = images[index];
                const original = originals[index] !== undefined
                    ? originals[index] : (tag.getAttribute("src") || "");
                const width = Number(tag.getAttribute("width"));
                const height = Number(tag.getAttribute("height"));
                const style = getComputedStyle(tag);
                // #1603: register the external reference BEFORE the hidden
                // skip - a blocked image is display:none by our own doing,
                // and its URL must stay in the set that gates the consent
                // toggle. The skip only protects the replacement stash slots.
                const externalKey = remoteKey(original);
                if (externalKey && external.size < 40)
                    external.add(externalKey);
                // The skip protects the positional stash slots of images the
                // email itself hides (tracking pixels). Images WE hid while
                // consent was off carry our marker and must NOT be skipped -
                // otherwise the consent pass that would restore them always
                // skips them, and consent becomes a one-way door (#1603).
                if (!/^cid:/i.test(original) && (style.display === "none"
                    || style.visibility === "hidden"
                    || (width > 0 && width <= 2 && height > 0 && height <= 2))
                    && tag.getAttribute("data-wp-blocked") !== args[7])
                    continue;
                const replacement = resource(original);
                // #1603: remote images honour the reversible consent flag.
                // While blocked the img is hidden and a placeholder span is
                // injected right after it (the img keeps its document slot,
                // so the positional stash above stays stable); the span text
                // is the alt or the localised "Image".
                const remote = !/^cid:/i.test(original) && /^(https:)?\/\//i.test(original)
                const applied = remote ? (args[6] && !!replacement) : !!replacement
                if (remote) {
                    if (applied) {
                        tag.style.display = ""
                        tag.removeAttribute("data-wp-blocked")
                        const ph = tag.nextElementSibling
                        if (ph && ph.tagName === "SPAN" && ph.getAttribute("data-wp-ph") === args[7])
                            ph.remove()
                    } else {
                        tag.style.display = "none"
                        tag.setAttribute("data-wp-blocked", args[7])
                        const ph = tag.nextElementSibling
                        if (!(ph && ph.tagName === "SPAN" && ph.getAttribute("data-wp-ph") === args[7])) {
                            const holder = document.createElement("span")
                            holder.setAttribute("data-wp-ph", args[7])
                            holder.style.cssText = "display:inline-block;padding:2px 6px;"
                                + "border:1px solid #bbb;color:#888;border-radius:4px;font:12px sans-serif"
                            holder.textContent = (tag.getAttribute("alt") || "").trim() || args[5]
                            tag.parentNode.insertBefore(holder, tag.nextSibling)
                        }
                    }
                }
                if (applied) {
                    originals[index] = original;
                    tag.removeAttribute("srcset");
                    tag.setAttribute("src", replacement);
                } else if (originals[index] !== undefined) {
                    // #1191: a metadata refresh can change or revoke a
                    // reference after it was already replaced. The reader
                    // keeps the document (and the reading position) alive in
                    // that case, so an obsolete data URL must be pulled back
                    // to its original source instead of surviving the update.
                    tag.setAttribute("src", originals[index]);
                    delete originals[index];
                }
            }
            const striped = Array.from(document.querySelectorAll("[background]")).slice(0, 256);
            for (let index = 0; index < striped.length; ++index) {
                const tag = striped[index];
                const original = backgrounds[index] !== undefined
                    ? backgrounds[index] : (tag.getAttribute("background") || "");
                const replacement = resource(original);
                if (replacement) {
                    backgrounds[index] = original;
                    tag.setAttribute("background", replacement);
                } else if (backgrounds[index] !== undefined) {
                    tag.setAttribute("background", backgrounds[index]);
                    delete backgrounds[index];
                }
            }
            // #1603: document-level facts for the fallback notices and the
            // placeholder witness, measured on a clone so author CSS/script
            // text never counts as body text.
            let textCount = 0
            let imgCount = 0
            if (document.body) {
                const probe = document.body.cloneNode(true)
                // Our own placeholder spans are injected UI chrome, not
                // body text - stripping them keeps the images-only verdict
                // reachable while blocked images still show placeholders.
                for (const victim of probe.querySelectorAll(
                        "style,script,noscript,img,br,span[data-wp-ph]"))
                    victim.remove()
                textCount = (probe.textContent || "").trim().length
                imgCount = document.querySelectorAll("img").length
            }
            const phCount = document.querySelectorAll(
                'span[data-wp-ph="' + args[7] + '"]').length
            document.title = "wp:i|" + args[3] + "|" + args[4] + "|"
                + encodeURIComponent(JSON.stringify(
                    [Array.from(external), textCount, phCount, imgCount]));
        })(${inputs})`, WebEngineScript.ApplicationWorld)
        view.dispatchedI = nonce
        replyRetryTimer.restart()
    }

    onInlineImagesChanged: replaceImages()
    onTitleChanged: view.handleReplyTitle(view.title)
    onRemoteImagesChanged: replaceImages()
    onExternalAllowedChanged: replaceImages()
    onRenderedChanged: replaceImages()
    // #1431: the first measure can land while Chromium's viewport is still
    // 0-height (document already loaded, surface not settled), which reads as
    // an enormous internal range. Re-measure whenever the surface geometry or
    // visibility settles; the fit verdict is idempotent.
    onWidthChanged: measureBodyScroll()
    onHeightChanged: measureBodyScroll()
    onVisibleChanged: measureBodyScroll()
    onMarkupChanged: { rendered = false; Qt.callLater(reloadBody) }
    onRevisionChanged: { rendered = false; Qt.callLater(reloadBody) }
    Component.onCompleted: Qt.callLater(reloadBody)
    onRenderProcessTerminated: rendered = false
    onLoadingChanged: info => {
        if (sameDocument(String(info.url)))
            rendered = info.status === WebEngineView.LoadSucceededStatus
    }
    onNavigationRequested: request => {
        const destination = String(request.url)
        if (request.isMainFrame && sameDocument(destination)
                && request.navigationType === WebEngineView.TypedNavigation)
            return
        request.reject()
        if (request.isMainFrame && request.navigationType === WebEngineView.LinkClickedNavigation)
            requestExternalLink(destination)
    }
    onNewWindowRequested: request => {
        if (request.userInitiated)
            requestExternalLink(String(request.requestedUrl))
    }
    // Chromium's default console includes blocked image URLs; some
    // newsletter URLs carry recipient-specific tracking tokens.
    onJavaScriptConsoleMessage: function() {}
    onPermissionRequested: request => request.deny()
}
