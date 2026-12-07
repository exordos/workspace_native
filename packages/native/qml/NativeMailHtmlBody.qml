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
    property int revision: 0
    // A data URL has an opaque origin rather than the app/server origin.
    readonly property string documentPrefix: "data:text/html;charset=utf-8,"
        + "%3C%21--workspace-mail-" + revision + "--%3E"
    property bool rendered: false
    signal linkRequested(string url)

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
        externalUrls = []
        externalRequested = false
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
        const inputs = JSON.stringify([prefix.toLowerCase(), inlineImages, remoteImages])
        runJavaScript(`((args) => {
            if (!location.href.toLowerCase().startsWith(args[0]))
                return null;
            const cidImages = args[1], externalImages = args[2], external = new Set();
            function resource(source) {
                if (/^cid:/i.test(source)) {
                    let id = source.slice(4);
                    try { id = decodeURIComponent(id); } catch (_) {}
                    return Object.hasOwn(cidImages, id) ? cidImages[id] : "";
                }
                if (!/^(https:)?\\/\\//i.test(source))
                    return "";
                let url;
                try { url = new URL(source.startsWith("//") ? "https:" + source : source); }
                catch (_) { return ""; }
                url.hash = "";
                if (url.username || url.password)
                    return "";
                const key = url.href;
                if (external.size < 40)
                    external.add(key);
                return Object.hasOwn(externalImages, key) ? externalImages[key] : "";
            }
            for (const tag of Array.from(document.querySelectorAll("img[src]")).slice(0, 512)) {
                const original = tag.getAttribute("data-mail-src") || tag.getAttribute("src") || "";
                const width = Number(tag.getAttribute("width"));
                const height = Number(tag.getAttribute("height"));
                const style = getComputedStyle(tag);
                if (!/^cid:/i.test(original) && (style.display === "none"
                    || style.visibility === "hidden"
                    || (width > 0 && width <= 2 && height > 0 && height <= 2)))
                    continue;
                const replacement = resource(original);
                if (replacement) {
                    tag.setAttribute("data-mail-src", original);
                    tag.removeAttribute("srcset");
                    tag.setAttribute("src", replacement);
                } else if (tag.hasAttribute("data-mail-src")) {
                    // #1191: a metadata refresh can change or revoke a
                    // reference after it was already replaced. The reader
                    // keeps the document (and the reading position) alive in
                    // that case, so an obsolete data URL must be pulled back
                    // to its original source instead of surviving the update.
                    tag.setAttribute("src", tag.getAttribute("data-mail-src"));
                    tag.removeAttribute("data-mail-src");
                }
            }
            for (const tag of Array.from(document.querySelectorAll("[background]")).slice(0, 256)) {
                const original = tag.getAttribute("data-mail-bg") || tag.getAttribute("background") || "";
                const replacement = resource(original);
                if (replacement) {
                    tag.setAttribute("data-mail-bg", original);
                    tag.setAttribute("background", replacement);
                } else if (tag.hasAttribute("data-mail-bg")) {
                    tag.setAttribute("background", tag.getAttribute("data-mail-bg"));
                    tag.removeAttribute("data-mail-bg");
                }
            }
            return Array.from(external);
        })(${inputs})`, WebEngineScript.ApplicationWorld, urls => {
            if (view.rendered && view.documentPrefix === prefix && urls && !externalRequested)
                externalUrls = urls
        })
    }

    onInlineImagesChanged: replaceImages()
    onRemoteImagesChanged: replaceImages()
    onRenderedChanged: replaceImages()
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
