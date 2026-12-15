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
    // (contract update 09a071d4: external-image consent is retired - external
    // images auto-load on open through the guarded fetch; the placeholder stays
    // only while a raster is still in flight or failed.)
    // Facts published by each replacement pass (document-level, measured in
    // the isolated application world): used for the two reference fallback
    // notices and the placeholder witness.
    property bool bodyOnlyImages: false
    // Review round on 2f382462 (finding 3): the fallback notices key on the
    // DTO's actual text part plus this image-presence fact, so a DOM text
    // count alone can no longer suppress them.
    property bool bodyHasImages: false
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
                view.bodyHasImages = Number(payload[3]) > 0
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
            view.replyToken, placeholderText, view.replyToken])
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
            // Review round on 7058cba2 (finding 4): the hide pass stores the
            // image's own inline display value here (application world, same
            // positional pinning as the other stashes) so the reveal pass can
            // restore it instead of clearing the author's layout intent.
            const displays = window.__workspaceMailOriginalDisplays
                = window.__workspaceMailOriginalDisplays || [];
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
            // #1603: the external-reference set is collected in the same
            // pass that performs the replacements, so resource() itself stays
            // a pure lookup. A raster-less remote img is hidden while its
            // guarded fetch is still in flight; swallowing it from the set
            // would drop the auto-load pump (the marker keeps it collected -
            // see the senderHidden gate in the img loop below).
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
            // Review round on 2f382462 (findings 1, 2, 4 and 5): a sender-hidden
            // verdict must see through ANCESTOR hiding - a child of a
            // display:none container computes its own display to inline and
            // its own visibility stays visible - so the walk climbs the parent
            // chain and fails on any hidden link.
            // Review round on cfb90472 (finding 3): invisibility also includes
            // the computed OPACITY - opacity:0 on the element itself or on an
            // ancestor hides a tracking pixel from the reader just like
            // display:none does, so it counts the same way on both.
            // An image WE hid while its raster was missing carries our marker,
            // but that marker may only exempt OUR self-hide (display:none we
            // set ourselves): it must not exempt ancestor hiding, the opacity
            // check or the tiny-size predicates, or a pixel that entered an
            // early batch before its verdict landed stays collected forever.
            function hiddenStyle(cs) {
                return cs.display === "none" || cs.visibility === "hidden"
                    || cs.visibility === "collapse" || parseFloat(cs.opacity) === 0;
            }
            // Review round on da254ef7 (findings 2 and 3): the ancestor walk
            // checked display/visibility/opacity but no clipping - an image
            // inside a fully clipped ancestor (clip-path: inset(100%)) draws
            // zero pixels while its unique URL still tracked. The provable
            // empty-clip verdict applies to every ancestor too; unknown clip
            // shapes keep the reference collectable as before.
            function ancestorHidden(tag) {
                // Review round on b74004bf (CR 4919123910): visibility is the
                // one hiding style a descendant can undo - CSS lets a subtree
                // set visibility:visible back under a hidden ancestor, and the
                // tag's own computed visibility already reflects every
                // override along the chain. display:none and opacity:0 can
                // never be undone from below, so they stay unconditional.
                let ownVisibility = "hidden";
                try { ownVisibility = getComputedStyle(tag).visibility; } catch (_) {}
                for (let node = tag.parentElement; node; node = node.parentElement) {
                    const cs = getComputedStyle(node);
                    if (cs.display === "none" || parseFloat(cs.opacity) === 0)
                        return true;
                    if ((cs.visibility === "hidden" || cs.visibility === "collapse")
                        && ownVisibility !== "visible")
                        return true;
                    if (clipHidden(cs))
                        return true;
                    // exordy finding 6 on 856d1f64: a provable overflow
                    // clip hides the subtree the same way.
                    if (overflowClipped(cs, node))
                        return true;
                }
                return false;
            }
            // Review round on 545ede27 (finding 3): a zero-area transform
            // paints no pixels no matter what box the image declares, and an
            // ancestor transform hides its subtree the same way - a fetch
            // through such a reference would still leak the reader's IP. Only
            // provable verdicts count: a computed matrix with a zero
            // determinant (scale(0), scaleX(0), any degenerate matrix) or a
            // matrix3d whose 2D projection collapses; every other shape
            // keeps the reference collectable as before.
            function transformZeroArea(cs) {
                const text = String(cs.transform || "none").trim();
                if (text !== "" && text !== "none") {
                    const flat = /^matrix\\(([^)]+)\\)$/i.exec(text);
                    if (flat) {
                        const nums = flat[1].split(",").map(parseFloat);
                        if (nums.length === 6 && nums.every(Number.isFinite)
                            && nums[0] * nums[3] - nums[1] * nums[2] === 0)
                            return true;
                    }
                    const solid = /^matrix3d\\(([^)]+)\\)$/i.exec(text);
                    if (solid) {
                        const nums = solid[1].split(",").map(parseFloat);
                        if (nums.length === 16 && nums.every(Number.isFinite)
                            && nums[0] * nums[5] - nums[1] * nums[4] === 0)
                            return true;
                    }
                }
                // exordy finding 4 on bbd81923: the individual CSS transform
                // properties compose after the transform property and never
                // surface in its computed value - scale:0 collapses the
                // painted box to zero area while the computed transform
                // still reads "none". A zero
                // factor on either axis zeroes the projected area, exactly
                // like a degenerate matrix above. exordy finding 8 on
                // a11d8ad9: the matrix verdict alone must never conclude -
                // a rotation composes WITH scale:0 into a collapsed box, so
                // the scale property is consulted on every fall-through.
                const sc = String(cs.scale || "none").trim();
                if (sc !== "" && sc !== "none") {
                    const nums = sc.split(/\\s+/).map(parseFloat);
                    if (nums.length >= 2)
                        return nums[0] === 0 || nums[1] === 0;
                    if (nums.length === 1)
                        return nums[0] === 0;
                }
                return false;
            }
            function transformHidden(tag) {
                if (transformZeroArea(getComputedStyle(tag)))
                    return true;
                for (let node = tag.parentElement; node; node = node.parentElement) {
                    if (transformZeroArea(getComputedStyle(node)))
                        return true;
                }
                return false;
            }
            // Marker-exemptable self-hide: only display/visibility - the shape
            // our own raster-pending hide uses. An opacity:0 fact is always the
            // sender's doing and is never marker-exempt.
            function selfHidden(tag) {
                const cs = getComputedStyle(tag);
                return cs.display === "none" || cs.visibility === "hidden"
                    || cs.visibility === "collapse";
            }
            function styleHidden(tag) {
                return hiddenStyle(getComputedStyle(tag)) || ancestorHidden(tag);
            }
            // Review round on cfb90472 (findings 2 and 4) + on 798b6007
            // (finding 2 and the same-seam reviewer minor): the rendered-size
            // gate shared by img and background collection. A tracking pixel
            // is a tiny laid-out box - INCLUDING a box explicitly declared
            // zero - whether sized through HTML width/height attributes or
            // through CSS, and CSS declarations override the presentational
            // attributes (a cell styled large keeps its background even if
            // an attribute claims 1x1). getComputedStyle alone cannot tell a
            // declared zero from a missing dimension: an image whose raster
            // we are still fetching lays out to a 0x0 used box, and a plain
            // computed-zero exclusion would drop every raster-pending image
            // from the pump (see the plain-img collection pins). So the
            // DECLARED sizes are parsed: attributes, inline styles and the
            // document's own <style> rules (bounded scan, simple selectors
            // only - a selector we cannot test is skipped, which only ever
            // keeps the reference collectable). A missing dimension is not
            // tiny; an explicit zero is.
            // Review round on 15c8c157 (findings 1, 2 and 4): the declared
            // size parser must judge PIXELS, not bare numbers (parseFloat
            // read "1em" as 1px and dropped a visible 1em image from the
            // pump), and it must see through at-rule nesting: the old
            // brace-parity scan skipped every rule under an "@" selector,
            // so a zero declared inside @media leaked into the automatic
            // fetch. Units that cannot be resolved against a box (percent,
            // calc, viewport units) stay unknown - unknown only ever keeps
            // the reference collectable.
            function cssLengthPx(raw, fontPx, rootPx) {
                const text = String(raw).trim()
                    .replace(/\\s*!\\s*important\\s*$/i, "");
                // exordy finding 5 on 856d1f64: a zero declared through a
                // computable calc() expression is an explicit zero, not an
                // unknown. Pure sums/differences of fixed-length terms are
                // resolved here; anything with percentages, vars, nested
                // calcs or division stays unknown (which only ever keeps
                // the reference collectable).
                if (text.slice(0, 5).toLowerCase() === 'calc('
                    && text.charAt(text.length - 1) === ')') {
                    const inner = text.slice(5, text.length - 1)
                    let total = 0
                    let sign = 1
                    let term = ''
                    let depth = 0
                    let bad = false
                    const flush = () => {
                        let body = term.trim()
                        term = ''
                        if (body === '' || bad)
                            return
                        if (body.indexOf('(') >= 0 || body.indexOf(')') >= 0
                            || body.indexOf('%') >= 0) {
                            bad = true
                            return
                        }
                        let s = sign
                        if (body.charAt(0) === '+')
                            body = body.slice(1)
                        else if (body.charAt(0) === '-') {
                            s = -s
                            body = body.slice(1)
                        }
                        const v = cssLengthPx(body, fontPx, rootPx)
                        if (!Number.isFinite(v)) {
                            bad = true
                            return
                        }
                        total += s * v
                    }
                    for (let i = 0; i < inner.length; ++i) {
                        const ch = inner.charAt(i)
                        if (ch === '(')
                            ++depth
                        else if (ch === ')')
                            --depth
                        if (depth === 0 && (ch === '+' || ch === '-')
                            && term.trim() !== '') {
                            flush()
                            sign = ch === '+' ? 1 : -1
                            continue
                        }
                        term += ch
                    }
                    flush()
                    return bad ? NaN : total
                }
                const match =
                    /^([+-]?(?:\\d+(?:\\.\\d*)?|\\.\\d+))(px|em|rem|pt|pc|in|cm|mm)?$/i
                        .exec(text);
                if (!match)
                    return NaN;
                const value = parseFloat(match[1]);
                if (!Number.isFinite(value) || value < 0)
                    return NaN;
                const unit = (match[2] || "px").toLowerCase();
                if (unit === "px")
                    return value;
                if (unit === "em")
                    return value * fontPx;
                if (unit === "rem")
                    return value * rootPx;
                if (unit === "pt")
                    return value * 96 / 72;
                if (unit === "pc")
                    return value * 16;
                if (unit === "in")
                    return value * 96;
                if (unit === "cm")
                    return value * 96 / 2.54;
                if (unit === "mm")
                    return value * 96 / 25.4;
                return NaN;
            }
            // Review round on da254ef7 (finding 1): a declared zero only hides
            // anything while its rule is ACTIVE. The walker carries an
            // applicability flag: @media conditions are judged with matchMedia
            // against the live viewport (print-scoped or width-scoped zeros
            // describe nothing the reader sees), @supports with CSS.supports,
            // and a condition that cannot be evaluated counts as NOT matching -
            // an unknown verdict only ever keeps the reference collectable.
            function mediaActive(cond) {
                const text = String(cond || "").trim();
                if (!text || text.toLowerCase() === "all")
                    return true;
                try {
                    return window.matchMedia(text).matches;
                } catch (_) {
                    return false;
                }
            }
            function supportsActive(cond) {
                const text = String(cond || "").trim();
                if (!text)
                    return false;
                try {
                    return CSS.supports(text);
                } catch (_) {
                    return false;
                }
            }
            // Nesting-aware stylesheet walk: an "@" selector introduces an
            // at-rule whose block re-enters the walk (media/supports/layer);
            // any other selector with a block is a plain rule. Comments are
            // stripped first so braces inside them cannot skew the walk.
            // Rules under an inactive condition are dropped entirely - they
            // contribute no declarations, exactly as the real cascade.
            // exordy findings 5 and 6 on a11d8ad9: @layer is a precedence
            // tier, not source order. Unlayered rules outrank every layered
            // one and later layers outrank earlier ones (the important
            // direction reverses in the cascade step below). The walk hands
            // each rule a layer ordinal: ctx.ord maps a layer name to the
            // first-seen order across the document. Exordy round 14: every
            // nameless "@layer { }" block joins ONE anonymous layer (the
            // CSS Cascade model, verified against Chromium: with
            // "@layer{#i{0}} @layer{img{100px}}" Chromium computes 0px -
            // specificity decides inside the single anonymous layer), so
            // the marker is a single fixed key registered at the first
            // nameless block and reused by all of them. The bare
            // "@layer a,b;" form only establishes the order - it owns no
            // block.
            // Styles the bounded walk cannot fully cover (rule budget, nesting
            // beyond depth, an unreadable <style> or <link> sheet) flip the
            // ctx.truncated verdict: a cascade this engine has not seen cannot
            // vouch for a hidden image, so image collection FAILS CLOSED.
            const ANON_LAYER = "@anon"
            function isAnonLayerKey(name) {
                return name === ANON_LAYER
                    || name.startsWith(ANON_LAYER + ".")
            }
            function noteLayer(name, ctx) {
                if (name.indexOf("@") === 0 && !isAnonLayerKey(name))
                    return
                if (ctx.ord[name] === undefined)
                    ctx.ord[name] = ctx.order++
            }
            function dropLayerStatements(text, from, ctx) {
                let index = from
                for (;;) {
                    const m = /^[ \\t\\r\\n]*@layer[ \\t]+([^{};@]+);/i
                        .exec(text.slice(index))
                    if (!m || m.index !== 0)
                        return index
                    for (const name of m[1].split(","))
                        noteLayer(name.trim(), ctx)
                    index += m[0].length
                }
            }
            // Exordy finding on 4cbafd58: an at-rule the walker does not
            // judge was skipped silently while the scan still reported a
            // complete cascade. A zero size inside @container (or @scope,
            // or any grouping rule a newer spec adds) is a rule Chromium
            // can apply, so skipping it let a hidden tracker read as
            // unstyled and enter the automatic fetch. Only at-rules that
            // own declarations without ever sizing an image box may be
            // ignored; anything else with a block flips the truncated
            // verdict, and the collection fails CLOSED on the document.
            const DECLARATION_ONLY_AT_RULES = [
                "@font-face", "@font-feature-values", "@font-palette-values",
                "@property", "@counter-style", "@page", "@charset",
                "@import", "@namespace", "@keyframes", "@-webkit-keyframes"]
            function isDeclarationOnlyAtRule(lowered) {
                const name = lowered.split(/[ \t(]/)[0]
                return DECLARATION_ONLY_AT_RULES.indexOf(name) >= 0
            }
            // exordy findings 3 and 4 on 856d1f64: a statement at-rule ends
            // at its top-level ';' - it owns no block. The old walk handed
            // the whole "@import url(...) ; img" prefix to the at-rule
            // classifier, saw "@import", skipped the following block, and
            // the plain rule after the statement vanished from the cascade
            // (a declared zero there leaked into the automatic pump). The
            // scanner finds the ';' that ends the statement at depth zero,
            // skipping quoted strings and parenthesised parts. The imported
            // sheet itself is inert under the reader CSP (style-src allows
            // inline styles only), so the consumed statement cannot
            // contribute rules the renderer would apply.
            function statementEnd(text, from, brace) {
                const dq = String.fromCharCode(34)
                const sq = String.fromCharCode(39)
                let quote = ''
                let depth = 0
                for (let i = from; i < brace; ++i) {
                    const ch = text.charAt(i)
                    if (quote !== '') {
                        if (ch === quote)
                            quote = ''
                        continue
                    }
                    if (ch === dq || ch === sq) {
                        quote = ch
                        continue
                    }
                    if (ch === '(') {
                        ++depth
                        continue
                    }
                    if (ch === ')') {
                        if (depth > 0)
                            --depth
                        continue
                    }
                    if (ch === ';' && depth === 0)
                        return i
                }
                return -1
            }
            // exordy finding 6 on 856d1f64: an overflow-clipped ancestor
            // whose own box is provably empty on a clipped axis paints
            // nothing - a zero-sized overflow hidden/clip container hides a
            // large child image completely while its URL still tracked.
            // clientWidth/clientHeight report the padded box; only a
            // genuine zero counts, every other clip shape keeps the
            // reference collectable.
            function overflowClipped(cs, node) {
                const clipped = (v) => v === 'hidden' || v === 'clip'
                if (clipped(String(cs.overflowX || '')) && node.clientWidth === 0)
                    return true
                if (clipped(String(cs.overflowY || '')) && node.clientHeight === 0)
                    return true
                return false
            }
            function styleRules(text, depth, out, active, ctx) {
                if (ctx.done)
                    return
                if (depth > 4 || out.length >= 512) {
                    ctx.truncated = true
                    ctx.done = true
                    return
                }
                let index = dropLayerStatements(text, 0, ctx)
                while (index < text.length && out.length < 512) {
                    const open = text.indexOf("{", index);
                    if (open < 0)
                        break;
                    const selector = text.slice(index, open).trim();
                    let openCount = 1;
                    let cursor = open + 1;
                    while (cursor < text.length && openCount > 0) {
                        const ch = text[cursor];
                        if (ch === "{")
                            ++openCount;
                        else if (ch === "}")
                            --openCount;
                        ++cursor;
                    }
                    const body = text.slice(open + 1,
                        openCount === 0 ? cursor - 1 : text.length);
                    const lowered = selector.toLowerCase();
                    if (lowered.startsWith("@")) {
                        // exordy findings 3 and 4 on 856d1f64: a top-level
                        // ';' before the block ends this at-rule STATEMENT -
                        // consume it and re-scan; the block belongs to the
                        // rule that follows the ';'.
                        const semi = statementEnd(text, index, open);
                        if (semi >= 0) {
                            index = semi + 1;
                            continue;
                        }
                        if (lowered.startsWith("@media"))
                            styleRules(body, depth + 1, out,
                                active && mediaActive(selector.slice(6).trim()), ctx);
                        else if (lowered.startsWith("@supports"))
                            styleRules(body, depth + 1, out,
                                active && supportsActive(selector.slice(9).trim()), ctx);
                        else if (lowered.startsWith("@layer")) {
                            const name = selector.slice(6).trim()
                            const key = name === ""
                                ? ANON_LAYER
                                : (name.indexOf("@") === 0
                                    ? name : ctx.prefix + name)
                            noteLayer(key, ctx)
                            const outer = ctx.prefix
                            ctx.prefix = key + "."
                            styleRules(body, depth + 1, out, active, ctx)
                            ctx.prefix = outer
                        }
                        else if (!isDeclarationOnlyAtRule(lowered))
                            ctx.truncated = true
                    } else if (selector && active) {
                        // A plain (unlayered) rule carries no ordinal: the
                        // comparator reads "undefined" as the plain tier.
                        // The lookup key is the registered layer name: the
                        // prefix carries a trailing separator, the registry
                        // stores the bare name.
                        const layerKey = ctx.prefix.slice(0, -1)
                        out.push([selector, body, ctx.prefix === ""
                            ? undefined
                            : (ctx.ord[layerKey] === undefined
                                ? ctx.order++ : ctx.ord[layerKey])]);
                    }
                    index = dropLayerStatements(text, cursor, ctx)
                }
                if (out.length >= 512 && index < text.length) {
                    ctx.truncated = true
                    ctx.done = true
                }
            }
            // exordy round 12: one style-walk cache per probe pass. The
            // document is static between passes, so every image judged in one
            // pass reads the same rule list (and the same truncation verdict)
            // instead of re-scanning the sheets per image.
            const ctx = { rules: null, truncated: false }
            function declaredSize(tag, cs) {
                let fontPx = 16;
                const own = parseFloat(cs.fontSize);
                if (Number.isFinite(own))
                    fontPx = own;
                let rootPx = fontPx;
                try {
                    const root = parseFloat(
                        getComputedStyle(document.documentElement).fontSize);
                    if (Number.isFinite(root))
                        rootPx = root;
                } catch (_) {}
                const values = { width: NaN, height: NaN,
                    maxWidth: NaN, maxHeight: NaN,
                    minWidth: NaN, minHeight: NaN };
                // Larger than any layer ordinal an email can produce; the
                // plain author tier wins normal and loses important.
                const PLAIN = 1000000
                // Review round on 545ede27 (findings 1 and 2): matched
                // declarations must win by the CSS cascade, not by source
                // order alone: !important beats normal; within one importance
                // an inline declaration beats a sheet rule; between rules the
                // higher selector specificity wins regardless of position, a
                // specificity tie falling to the later source position. A
                // source-order-only scan let a low-priority zero mask a
                // visible size, and the other way round ship a hidden pixel.
                const winners = {};
                const beats = (a, b) => {
                    if (a.imp !== b.imp)
                        return a.imp;
                    if (a.inline !== b.inline)
                        return a.inline;
                    // Cascade Layers step: among author rules, unlayered
                    // normal declarations outrank every layer and later
                    // layers outrank earlier ones - and the whole tier order
                    // REVERSES for important declarations (plain rides above
                    // the layers on normal, below them on important).
                    const la = a.layer === undefined ? PLAIN : a.layer
                    const lb = b.layer === undefined ? PLAIN : b.layer
                    if (la !== lb)
                        return a.imp ? la < lb : la > lb;
                    if (a.spec !== b.spec)
                        return a.spec > b.spec;
                    return a.order >= b.order;
                };
                const take = (name, raw, imp, inline, spec, order, layer) => {
                    if (raw === null || raw === undefined || raw === "")
                        return;
                    // Review round on b74004bf (findings 1 and 3): the cascade
                    // is resolved over ALL declarations first. A value this
                    // mini engine cannot convert (a percentage width against
                    // an unknown container) still WINS by importance, inline
                    // origin, specificity or order - it then simply reads as
                    // unknown instead of being discarded and letting a lower
                    // rule masquerade as the used size.
                    const win = { raw: String(raw), imp, inline, spec,
                        order, layer };
                    const old = winners[name];
                    if (old === undefined || beats(win, old))
                        winners[name] = win;
                };
                // Bounded specificity of the selector part that matches the
                // tag: ids / (classes, attributes, pseudo-classes) / types.
                // A comma-separated list is scored per part and the matching
                // part with the highest score wins; an untestable part is
                // skipped, which only ever keeps the reference collectable.
                // exordy findings 3 and 5 on bbd81923: a functional
                // selector's specificity is that of its MOST specific
                // argument, never the sum of all arguments - the flat
                // regex counting saw two ids in ":is(#a,#b,.x)" and let
                // such a rule outrank the real id rule CSS says wins.
                // The structural scorer below walks the compound tokens
                // and recurses into :is()/:not()/:has() with a max.
                // :where() contributes zero by definition, nested forms
                // included (round-9 finding 5: pseudo names are ASCII
                // case-insensitive, so ":WHERE(#id)" scores like lowercase).
                function findCloseParen(text, open) {
                    let depth = 0;
                    for (let i = open; i < text.length; ++i) {
                        if (text[i] === "(")
                            ++depth;
                        else if (text[i] === ")") {
                            --depth;
                            if (depth === 0)
                                return i;
                        }
                    }
                    return text.length;
                }
                function scoreSelector(text) {
                    let total = 0;
                    let i = 0;
                    const isWord = (c) => /[\\w-]/.test(c);
                    while (i < text.length) {
                        const ch = text[i];
                        if (/[\\s>+~]/.test(ch)) {
                            ++i;
                            continue;
                        }
                        if (ch === "#") {
                            let j = i + 1;
                            while (j < text.length && isWord(text[j]))
                                ++j;
                            total += 1000000;
                            i = j;
                            continue;
                        }
                        if (ch === ".") {
                            let j = i + 1;
                            while (j < text.length && isWord(text[j]))
                                ++j;
                            total += 1000;
                            i = j;
                            continue;
                        }
                        if (ch === "[") {
                            const close = text.indexOf("]", i);
                            total += 1000;
                            i = close < 0 ? text.length : close + 1;
                            continue;
                        }
                        if (ch === ":") {
                            if (text[i + 1] === ":") {
                                let j = i + 2;
                                while (j < text.length && isWord(text[j]))
                                    ++j;
                                if (text[j] === "(")
                                    j = findCloseParen(text, j) + 1;
                                total += 1;
                                i = j;
                                continue;
                            }
                            let j = i + 1;
                            while (j < text.length && isWord(text[j]))
                                ++j;
                            const name = text.slice(i + 1, j).toLowerCase();
                            if (text[j] === "(") {
                                const close = findCloseParen(text, j);
                                if (name === "where") {
                                    // zero specificity by definition
                                } else if (name === "is" || name === "not"
                                    || name === "has") {
                                    let best = 0;
                                    for (const arg of splitSelectorList(
                                        text.slice(j + 1, close))) {
                                        const scored = scoreSelector(arg);
                                        if (scored > best)
                                            best = scored;
                                    }
                                    total += best;
                                } else {
                                    // exordy finding 7 on a11d8ad9: ordinary
                                    // pseudo-classes score at CLASS level,
                                    // never type level; and the "of S" clause
                                    // of :nth-child() adds its arguments'
                                    // specificity on top of the base.
                                    let extra = 0
                                    if (name === "nth-child"
                                        || name === "nth-last-child") {
                                        const inner = text.slice(j + 1, close)
                                        const ofm = /\\sof\\s/i.exec(inner)
                                        if (ofm) {
                                            for (const arg of splitSelectorList(
                                                inner.slice(ofm.index + 4))) {
                                                const scored = scoreSelector(arg)
                                                if (scored > extra)
                                                    extra = scored
                                            }
                                        }
                                    }
                                    total += 1000 + extra;
                                }
                                i = close + 1;
                                continue;
                            }
                            total += 1000;
                            i = j;
                            continue;
                        }
                        if (ch === "*") {
                            ++i;
                            continue;
                        }
                        if (/[a-zA-Z]/.test(ch)) {
                            let j = i;
                            while (j < text.length && isWord(text[j]))
                                ++j;
                            total += 1;
                            i = j;
                            continue;
                        }
                        ++i;
                    }
                    return total;
                }
                // A selector list separates at TOP-LEVEL commas only. Round-9
                // (finding 4): a comma inside a functional pseudo-class
                // (":is(#other,.tracker)") belongs to the one compound
                // selector - splitting it produced garbage parts, the real
                // zero-size rule scored 0 and the tracker was fetched.
                function splitSelectorList(selector) {
                    const parts = [];
                    let depth = 0;
                    let start = 0;
                    const text = String(selector);
                    for (let i = 0; i < text.length; ++i) {
                        const ch = text[i];
                        if (ch === "(" || ch === "[")
                            ++depth;
                        else if (ch === "]" || ch === ")") {
                            if (depth > 0)
                                --depth;
                        } else if (ch === "," && depth === 0) {
                            parts.push(text.slice(start, i));
                            start = i + 1;
                        }
                    }
                    parts.push(text.slice(start));
                    return parts;
                }
                function specificity(node, selector) {
                    let best = -1;
                    for (const part of splitSelectorList(selector)) {
                        const raw = part.trim();
                        if (!raw)
                            continue;
                        // Round-9 (finding 2): MATCHING runs on the ORIGINAL
                        // part - ".container :where(img)" still matches the
                        // image; the scorer handles :where() natively (zero
                        // contribution) while the match itself stays true.
                        let usable = false;
                        try { usable = node.matches(raw); } catch (_) {}
                        if (!usable)
                            continue;
                        const score = scoreSelector(raw);
                        if (score > best)
                            best = score;
                    }
                    return best < 0 ? 0 : best;
                }
                // exordy findings 11 and 6 on a11d8ad9 (round 12): the sheet
                // walk stopped after 16 <style> elements while Chromium keeps
                // applying every later sheet - a zero rule past the cut
                // escaped the gate and a hidden tracker entered the fetch.
                // Chromium's real sheets are unreachable here (cross-origin),
                // so they count as uncovered. The document's style tags are
                // static between passes, so the walk runs ONCE per pass and
                // every image consumes the same rule list: coverage is total
                // and the cost stays linear in the document, no cap needed.
                // exordy companion: when the walk truncates (rule budget or
                // depth) it cannot vouch for the cascade, so the verdict
                // fails CLOSED and no image of the document is collected.
                if (ctx.rules === null) {
                    ctx.rules = []
                    ctx.sheetCtx = {
                        ord: {}, order: 0, prefix: "",
                        truncated: false, done: false
                    }
                    const ctx_ = ctx.sheetCtx
                    for (const sheet of document.querySelectorAll("style")) {
                        // Review round on b74004bf (CR 4919734635): a
                        // <style media="..."> only participates under the
                        // media it declares - a print-only zero rule must not
                        // size the screen reader. An unparseable query hides
                        // nothing and reveals nothing: the element is skipped.
                        let mediaOk = true;
                        try {
                            const mq = String(sheet.getAttribute("media") || "").trim();
                            mediaOk = mq === "" || mq.toLowerCase() === "all"
                                || matchMedia(mq).matches;
                        } catch (_) {
                            mediaOk = false;
                        }
                        if (!mediaOk)
                            continue;
                        styleRules(String(sheet.textContent || "")
                            .replace(/\\/\\*[\\s\\S]*?\\*\\//g, ""),
                            0, ctx.rules, true, ctx_)
                    }
                    for (const link of document.querySelectorAll(
                        "link[rel=stylesheet]")) {
                        const href = String(link.getAttribute("href") || "").trim()
                        if (!/^data:text\\/html/i.test(href))
                            ctx_.truncated = true
                    }
                    ctx.truncated = ctx_.truncated
                }
                const rules = ctx.rules
                for (let order = 0; order < rules.length; ++order) {
                    const rule = rules[order];
                    let hit = false;
                    try { hit = tag.matches(rule[0]); } catch (_) {}
                    if (!hit)
                        continue;
                    const spec = specificity(tag, rule[0]);
                    for (const declaration of rule[1].split(";")) {
                        const colon = declaration.indexOf(":");
                        if (colon < 0)
                            continue;
                        const name = declaration.slice(0, colon).trim().toLowerCase();
                        const raw = declaration.slice(colon + 1);
                        const imp = /\\!\\s*important\\s*$/i.test(raw);
                        if (name === "width")
                            take("width", raw, imp, false, spec, order,
                                rule[2]);
                        else if (name === "height")
                            take("height", raw, imp, false, spec, order,
                                rule[2]);
                        else if (name === "max-width")
                            take("maxWidth", raw, imp, false, spec, order,
                                rule[2]);
                        else if (name === "max-height")
                            take("maxHeight", raw, imp, false, spec, order,
                                rule[2]);
                        else if (name === "min-width")
                            take("minWidth", raw, imp, false, spec, order,
                                rule[2]);
                        else if (name === "min-height")
                            take("minHeight", raw, imp, false, spec, order,
                                rule[2]);
                    }
                }
                take("width", tag.style.width,
                    tag.style.getPropertyPriority("width") === "important",
                    true, 0, 1000000000);
                take("height", tag.style.height,
                    tag.style.getPropertyPriority("height") === "important",
                    true, 0, 1000000000);
                take("maxWidth", tag.style.getPropertyValue("max-width"),
                    tag.style.getPropertyPriority("max-width") === "important",
                    true, 0, 1000000000);
                take("maxHeight", tag.style.getPropertyValue("max-height"),
                    tag.style.getPropertyPriority("max-height") === "important",
                    true, 0, 1000000000);
                take("minWidth", tag.style.getPropertyValue("min-width"),
                    tag.style.getPropertyPriority("min-width") === "important",
                    true, 0, 1000000000);
                take("minHeight", tag.style.getPropertyValue("min-height"),
                    tag.style.getPropertyPriority("min-height") === "important",
                    true, 0, 1000000000);
                const resolve = (win) => {
                    if (win === undefined)
                        return NaN;
                    const bare = win.raw.replace(/!\\s*important\\s*$/i, "").trim();
                    // An effective zero percentage is a zero for ANY
                    // containing block, so it converts exactly even though
                    // non-zero percentages stay unknown (finding 3).
                    if (/^0+(?:\\.0+)?%$/.test(bare))
                        return 0;
                    const px = cssLengthPx(win.raw, fontPx, rootPx);
                    return Number.isFinite(px) ? px : NaN;
                };
                values.scanTruncated = ctx.truncated
                values.width = resolve(winners.width);
                values.height = resolve(winners.height);
                values.maxWidth = resolve(winners.maxWidth);
                values.maxHeight = resolve(winners.maxHeight);
                values.minWidth = resolve(winners.minWidth);
                values.minHeight = resolve(winners.minHeight);
                // exordy finding 1 on bbd81923: the HTML width/height
                // attributes are a FALLBACK only - a CSS declaration that
                // wins the cascade shadows them even when this engine
                // cannot convert the winner (a percentage width against an
                // unknown containing block reads as unknown, never as the
                // overridden attribute's zero). Record the winner axes.
                // An auto winner is NOT a shadow though: auto defers to
                // the image's attribute-sized intrinsic box, so the
                // attribute stays the sender's effective size statement
                // (the injected img height:auto rule must not resurrect a
                // height="1" tracking pixel).
                const shadowsAttr = (win) => win !== undefined
                    && !/^auto$/i.test(String(win.raw)
                        .replace(/!\\s*important\\s*$/i, "").trim());
                values.hasWidthRule = shadowsAttr(winners.width);
                values.hasHeightRule = shadowsAttr(winners.height);
                return values;
            }
            function sizeHidden(tag, cs) {
                const declared = declaredSize(tag, cs);
                // An uncached/truncated style scan cannot vouch for the
                // cascade: fail closed and keep the image out of the pump.
                if (declared.scanTruncated === true)
                    return true;
                // Number(null) is 0, so a MISSING attribute must be read as
                // NaN explicitly - otherwise every unattributed image would
                // read as a declared 0x0 box and leave the pump empty.
                const wAttr = tag.hasAttribute("width")
                    ? parseFloat(tag.getAttribute("width")) : NaN;
                const hAttr = tag.hasAttribute("height")
                    ? parseFloat(tag.getAttribute("height")) : NaN;
                const effW0 = declared.hasWidthRule
                    ? declared.width : wAttr;
                const effH0 = declared.hasHeightRule
                    ? declared.height : hAttr;
                // Review round on da254ef7 (finding 4): the used box is also
                // clamped by the effective maximum - a zero cap leaves
                // nothing painted even while the raster is still pending
                // (an auto axis is sized by its cap alone), so the caps fold
                // into the declared verdict before the tiny-box gates.
                let effW = effW0;
                let effH = effH0;
                // exordy finding 2 on bbd81923: CSS clamps the maximum UP
                // to the minimum before sizing (min wins over max), and the
                // floor also raises a smaller declared value - so a zero
                // cap under a positive floor still paints a box and must
                // not classify the image as hidden.
                if (Number.isFinite(effW) && Number.isFinite(declared.minWidth))
                    effW = Math.max(effW, declared.minWidth);
                if (Number.isFinite(effH) && Number.isFinite(declared.minHeight))
                    effH = Math.max(effH, declared.minHeight);
                if (Number.isFinite(declared.maxWidth)) {
                    let capW = declared.maxWidth;
                    if (Number.isFinite(declared.minWidth)
                        && declared.minWidth > capW)
                        capW = declared.minWidth;
                    effW = Number.isFinite(effW)
                        ? Math.min(effW, capW) : capW;
                }
                if (Number.isFinite(declared.maxHeight)) {
                    let capH = declared.maxHeight;
                    if (Number.isFinite(declared.minHeight)
                        && declared.minHeight > capH)
                        capH = declared.minHeight;
                    effH = Number.isFinite(effH)
                        ? Math.min(effH, capH) : capH;
                }
                if (effW === 0 || effH === 0)
                    return true;
                if (Number.isFinite(effW) && Number.isFinite(effH)
                    && effW <= 2 && effH <= 2)
                    return true;
                // A computed zero box only proves invisibility once a raster
                // actually occupies it: an image still waiting for its guarded
                // fetch computes 0x0 until the raster arrives.
                const cssW = parseFloat(cs.width);
                const cssH = parseFloat(cs.height);
                if (cssW === 0 && cssH === 0
                    && typeof tag.complete === "boolean" && tag.complete
                    && tag.naturalWidth > 0)
                    return true;
                // The used-value gate from the prior round: a laid-out
                // (0, 2] box from any source stays excluded.
                return cssW > 0 && cssW <= 2 && cssH > 0 && cssH <= 2;
            }
            // Review round on 15c8c157 (finding 5): a sender-shrunk clip
            // leaves no visible pixels while the load still tracks. Only
            // verdicts provable from the computed value count: percent
            // insets that consume the full box on either axis, zero-radius
            // circles/ellipses and empty clip rects. Shapes that need the
            // layout size (px insets, polygons) stay unknown, and unknown
            // keeps the reference collectable.
            function clipHidden(cs) {
                const path = String(cs.clipPath || "none");
                if (path !== "none" && path !== "") {
                    const inset = /^inset\\(([^)]+)\\)$/i.exec(path);
                    if (inset) {
                        const parts = inset[1].trim().split(/\\s+/);
                        if (parts.length >= 1 && parts.length <= 4
                            && parts.every(part => part.endsWith("%"))) {
                            const nums = parts.map(parseFloat);
                            if (nums.every(Number.isFinite)) {
                                const top = nums[0];
                                const right = nums.length > 1 ? nums[1] : top;
                                const bottom = nums.length > 2 ? nums[2] : top;
                                const left = nums.length > 3 ? nums[3] : right;
                                if (left + right >= 100 || top + bottom >= 100)
                                    return true;
                            }
                        }
                    }
                    const circle = /^circle\\(([^)]+)\\)/i.exec(path);
                    if (circle) {
                        const first = circle[1].trim().split(/\\s+/)[0];
                        if (parseFloat(first) <= 0)
                            return true;
                    }
                    const ellipse = /^ellipse\\(([^)]+)\\)/i.exec(path);
                    if (ellipse) {
                        const parts = ellipse[1].trim().split(/\\s+/);
                        if (parts.length >= 2
                            && (parseFloat(parts[0]) <= 0
                                || parseFloat(parts[1]) <= 0))
                            return true;
                    }
                }
                const clip = String(cs.clip || "auto");
                if (clip !== "auto" && clip !== "") {
                    const rect = /^rect\\(([^)]+)\\)$/i.exec(clip);
                    if (rect) {
                        const nums = rect[1].trim().split(/[\\s,]+/);
                        if (nums.length === 4 && nums.every(part => part !== "auto")) {
                            const sides = nums.map(parseFloat);
                            if (sides.every(Number.isFinite)
                                && (sides[1] - sides[3] <= 0
                                    || sides[2] - sides[0] <= 0))
                                return true;
                        }
                    }
                }
                return false;
            }
            // The data document is static between passes (only attributes are
            // rewritten), so the query order pins each element's stash slot.
            const images = Array.from(document.querySelectorAll("img[src]")).slice(0, 512);
            for (let index = 0; index < images.length; ++index) {
                const tag = images[index];
                const original = originals[index] !== undefined
                    ? originals[index] : (tag.getAttribute("src") || "");
                const style = getComputedStyle(tag);
                // #1603: register the external reference BEFORE the hidden
                // skip - a raster-less image is display:none by our own doing,
                // and its URL must stay in the set that drives the auto-load pump. The skip only protects the replacement stash slots.
                // Review round on 7058cba2 (findings 3+5): images the SENDER
                // hides are tracking pixels. Auto-loading them would leak the
                // reader's IP and open time to a unique URL, and a wall of
                // them would fill the bounded batch before any visible image
                // entered the set. So the sender-hidden verdict is computed
                // once and gates BOTH collection and replacement. Images WE
                // hid while a raster was missing carry our marker and stay in
                // both - otherwise the pass that would reveal them once the
                // raster lands would always skip them (#1603).
                // Review round on 2f382462 (findings 1 and 4): the self-only
                // check missed images hidden by an ANCESTOR (styleHidden walk)
                // and tracking pixels sized by CSS rather than the HTML
                // width/height attributes (a laid-out 1x1 box qualifies too).
                const senderHidden = !/^cid:/i.test(original)
                    && (ancestorHidden(tag)
                        || parseFloat(style.opacity) === 0
                        || (selfHidden(tag)
                            && tag.getAttribute("data-wp-blocked") !== args[6])
                        || sizeHidden(tag, style)
                        || transformHidden(tag)
                        || clipHidden(style))
                const externalKey = remoteKey(original);
                if (externalKey && !senderHidden && external.size < 40)
                    external.add(externalKey);
                if (senderHidden) {
                    // A reference that joined an early batch before its hidden
                    // verdict landed (marker set, placeholder injected) must
                    // drop the placeholder too - no guarded fetch will ever
                    // resolve it. The image itself stays as we left it
                    // (hidden), which matches what the sender renders.
                    const stale = tag.nextElementSibling
                    if (stale && stale.tagName === "SPAN" && stale.getAttribute("data-wp-ph") === args[6])
                        stale.remove()
                    continue;
                }
                const replacement = resource(original);
                // #1603: remote images without a raster yet are hidden and a
                // while the fetch is in flight: the img keeps its document
                // slot and a placeholder span is injected right after it (the
                // positional stash above stays stable); the span text is the
                // alt or the localised "Image".
                // Review round on 7058cba2 (finding 1): this check's slashes
                // were single-escaped, so the QML template literal turned the
                // trailing // into a line comment and the generated regex
                // matched EVERY non-cid source - data: images included. The
                // single canonical remote predicate is remoteKey: data: and
                // relative sources are author content, never external refs.
                const remote = externalKey !== ""
                // #1603 auto-load: a remote image shows as soon as its guarded
                // raster exists; while the fetch is in flight (or failed) it
                // keeps the placeholder below - no consent gate any more.
                const applied = !!replacement
                if (remote) {
                    if (applied) {
                        if (displays[index] !== undefined) {
                            // Review round on b74004bf (CR 4918812565): the
                            // priority is part of the author's declaration -
                            // restoring "block" without its !important lets a
                            // sheet display:none!important reclaim the image
                            // right after the reveal stripped its marker.
                            tag.style.setProperty("display", displays[index][0],
                                displays[index][1])
                            delete displays[index]
                        }
                        tag.removeAttribute("data-wp-blocked")
                        const ph = tag.nextElementSibling
                        if (ph && ph.tagName === "SPAN" && ph.getAttribute("data-wp-ph") === args[6])
                            ph.remove()
                    } else {
                        const wanted = (tag.getAttribute("alt") || "").trim() || args[5]
                        if (displays[index] === undefined)
                            displays[index] = [tag.style.getPropertyValue("display"),
                                tag.style.getPropertyPriority("display")]
                        tag.style.display = "none"
                        tag.setAttribute("data-wp-blocked", args[6])
                        const ph = tag.nextElementSibling
                        if (ph && ph.tagName === "SPAN" && ph.getAttribute("data-wp-ph") === args[6]) {
                            // Review round on b74004bf (CR 4918472282): the
                            // application retranslates in place - a pass
                            // re-run with a new placeholderText must update
                            // the existing pass-owned span too, or the DOM
                            // keeps the pre-switch locale forever.
                            if (ph.textContent !== wanted)
                                ph.textContent = wanted
                        } else {
                            const holder = document.createElement("span")
                            holder.setAttribute("data-wp-ph", args[6])
                            holder.style.cssText = "display:inline-block;padding:2px 6px;"
                                + "border:1px solid #bbb;color:#888;border-radius:4px;font:12px sans-serif"
                            holder.textContent = wanted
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
                // Review round on 7058cba2 (finding 2): a remote background
                // reference must join the collected set BEFORE its lookup -
                // otherwise the guarded pump never learns about it and the
                // replacement can never arrive.
                // Review round on 2f382462 (findings 2 and 5): the collection
                // carries the same sender-hidden gate as img - a hidden
                // element's unique background URL is a tracking pixel and
                // must never enter the automatic fetch.
                // Review round on cfb90472 (findings 2 and 4): the background
                // collection must also carry the rendered-size gate - a 1px
                // element with a unique remote background is a tracking pixel
                // too, whether it is sized via HTML attributes or via CSS.
                const bgKey = remoteKey(original);
                const bgStyle = getComputedStyle(tag);
                // Review round on e31373d6 (findings 3 and 6): the same
                // zero-area transform verdict that gates <img> collection
                // gates background collection - a remote background painted
                // on, or underneath, a box whose transform collapses it to
                // zero area paints nothing and is a tracking pixel, so its
                // URL must never enter the automatic fetch.
                if (bgKey && !styleHidden(tag) && !sizeHidden(tag, bgStyle)
                    && !clipHidden(bgStyle) && !transformHidden(tag)
                    && external.size < 40)
                    external.add(bgKey);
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
                'span[data-wp-ph="' + args[6] + '"]').length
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
    onRenderedChanged: replaceImages()
    // Review round on b74004bf (CR 4918472282): engine.retranslate() updates
    // placeholderText in place; that alone must re-run the replacement pass
    // so existing placeholders adopt the new locale.
    onPlaceholderTextChanged: replaceImages()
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
