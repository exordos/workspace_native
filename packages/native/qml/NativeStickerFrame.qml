import QtQuick

// Issue #1118 (docs/NATIVE_DESKTOP_STICKER_MESSAGES.md): the sticker-only
// bubble body. Reference sticker-message.ui.tsx:21-66: the frame is a
// rounded-xl overflow-hidden box sized by stickerFrameSize (DEFAULT 160,
// MIN 112, MAX 240, computed by the controller seam), and until the media
// paints the frame shows the StickerPlaceholder column - a 36 px glyph and
// a 12 px label on the card surface, muted text. While loading the role is
// "status", a confirmed miss switches it to "img" with the unavailable text.
// Failed outgoing and selected states carry the reference 2 px rings
// (ring-danger/80, ring-accent/70).
Item {
    id: frame

    property var colors
    property string rowId: ""
    // "pending" | "unknown" | "ready" | "unavailable" - catalog states from
    // NativeController::stickerPresentation.
    property string stickerState: "pending"
    property int frameWidth: 160
    property int frameHeight: 160
    property bool failedOutgoing: false
    property bool selected: false
    // #1118 media pipeline from controller.stickerPresentation: idle ->
    // the Loader asks requestStickerMedia() on incubation; downloading keeps
    // the placeholder; failed shows the reference retry control
    // (sticker-media.ui.tsx retryEnabled); ready paints the cached preview.
    property string mediaState: "idle"
    property url mediaSource: ""
    property string stickerUuid: ""
    // #1362 (docs/NATIVE_DESKTOP_PERF_BASELINES.md): `visible` stays true for every
    // delegate a Flickable keeps alive inside its cache buffer, so an animated
    // sticker far off-screen keeps decoding frames forever (measured 19.1%
    // avg CPU on a two-animated-sticker scene). When the hosting scroll view
    // is wired in, the animation pauses outside its viewport and resumes on
    // entry. The viewport window is read in contentItem coordinates, the same
    // space the mapToItem(read) below produces: the viewport top is
    // -contentItem.y and the bottom adds the view's own height (equivalent to
    // mapFromItem(view, 0, 0/-height) ground truth, verified against a
    // standalone Flickable probe with topMargin/bottomMargin/originY shifts -
    // the previous visibleArea ratio product was normalized over the margins
    // and shifted the window by ~23 px on a margined host). contentItem.y
    // changes (and notifies) on every scroll frame, so the binding
    // re-evaluates with a fresh mapToItem read, and `height` is the real
    // viewport height (visibleWidth/Height report 0 without a scene sync).
    property var scrollingView: null
    // mapToItem is not notifiable: an ancestor move that leaves contentItem.y
    // and the view height fixed (a row reflow above this one, a nested layout
    // settling inside the delegate) never re-triggers the window reads, and
    // the pause stays stale - off-screen decoding or an on-screen sticker
    // frozen. The host wires its list delegate root in as reflowAnchor, and
    // its live y and height are read as ZERO-VALUED TERMS INLINE in the single
    // binding below: a dependency change then re-evaluates the binding and
    // re-runs the mapToItem reads themselves. The terms must not be folded
    // into readonly intermediates - a value-invariant intermediate re-evaluation
    // does NOT re-notify (0*0 stays 0), which swallows the re-check (proven
    // with a standalone Flickable probe).
    property var reflowAnchor: null
    readonly property bool inViewport: !scrollingView || (
        frame.mapToItem(scrollingView.contentItem, 0, 0).y + frame.height
            >= -scrollingView.contentItem.y + (reflowAnchor ? reflowAnchor.y + reflowAnchor.height : 0) * 0.0
        && frame.mapToItem(scrollingView.contentItem, 0, 0).y
            <= -scrollingView.contentItem.y + scrollingView.height + (reflowAnchor ? reflowAnchor.y + reflowAnchor.height : 0) * 0.0)
    signal retryRequested()
    // Lazy start (reference IntersectionObserver shape): ask once when the
    // catalog state reaches ready - whether that happens before incubation
    // (catalog first, then the delegate mounts) or after it (pump resolves
    // while the bubble is already visible).
    signal mediaRequested()
    // #1168 slice 2 (reference onImageLoad -> rememberPreview): once the
    // preview actually decoded, report its pixel size upstream so the frame
    // projection can size from it even when the catalog card carried no dims.
    signal stickerDecoded(int width, int height)
    Component.onCompleted: if (stickerState === "ready") mediaRequested()
    onStickerStateChanged: if (stickerState === "ready") mediaRequested()

    readonly property bool unavailable: stickerState === "unavailable"
    readonly property bool mediaPainted: mediaState === "ready" && stickerImage.status === Image.Ready
    readonly property string placeholderLabel: unavailable
        ? qsTr("Sticker unavailable")
        : qsTr("Loading stickers...")

    objectName: "sticker-frame-" + rowId
    // #1168 slice 2 reference unavailable state (min-h-28 min-w-[min(100%,7rem)]):
    // the unavailable box never collapses below 112 px height, and its width
    // floor is 112 px unless the containing bubble is narrower (100% there).
    width: unavailable
        ? Math.max(frameWidth, Math.min(112, parent && parent.width > 0 ? parent.width : 112))
        : frameWidth
    height: unavailable ? Math.max(frameHeight, 112) : frameHeight
    Accessible.role: unavailable ? Accessible.Graphic : Accessible.StaticText
    Accessible.name: placeholderLabel

    // The placeholder surface fills the frame (bg-card-bg rounded-xl); once
    // the media pipeline lands the decoded image paints inside this same
    // clipped frame while the placeholder stays underneath.
    Rectangle {
        id: placeholder
        anchors.fill: parent
        radius: 12
        color: frame.colors["card-bg"]
        visible: !frame.mediaPainted
        Accessible.ignored: true
        Column {
            anchors.centerIn: parent
            spacing: 8
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                text: "\u{1F3A8}"
                textFormat: Text.PlainText
                font.pixelSize: 36
                Accessible.ignored: true
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                objectName: "sticker-label-" + frame.rowId
                text: frame.placeholderLabel
                textFormat: Text.PlainText
                font.pixelSize: 12
                color: frame.colors["text-muted"]
                Accessible.ignored: true
            }
            // Reference sticker-media.ui.tsx:162-176 (44e8de2): a failed download
            // keeps the placeholder column and adds the retry label below it
            // (t("sticker.retryLoad"), en "Try again") as a real
            // <button className="rounded px-2 py-1 text-accent hover:bg-card-bg-active">
            // - a native button is Tab-focusable and Enter/Space-operable with a
            // focus ring, so the hand-rolled control must carry the same
            // keyboard path and interaction states (lane contract item 4(f), #1149).
            Item {
                id: retryControl
                anchors.horizontalCenter: parent.horizontalCenter
                objectName: "sticker-retry-" + frame.rowId
                visible: frame.mediaState === "failed"
                width: retryText.implicitWidth + 16 // reference px-2
                height: retryText.implicitHeight + 8 // reference py-1
                activeFocusOnTab: true
                Accessible.role: Accessible.Button
                Accessible.name: retryText.text
                Accessible.onPressAction: frame.retryRequested()
                // HTML button parity: Space arms on the non-repeated press and
                // acts on its matching non-repeated release. X11 auto-repeat
                // fires repeated release/press pairs while the key is held, so
                // a handler that activates on any release retries mid-hold; a
                // repeated press must not re-arm either (exo-review #1199).
                property bool spaceArmed: false
                onActiveFocusChanged: if (!activeFocus) spaceArmed = false
                Keys.onReturnPressed: (event) => { event.accepted = true; frame.retryRequested() }
                Keys.onEnterPressed: (event) => { event.accepted = true; frame.retryRequested() }
                // HTML buttons arm on Space press and act on release; consuming the
                // press also stops the chat Flickable from page-scrolling on Space.
                Keys.onSpacePressed: (event) => {
                    event.accepted = true
                    if (!event.isAutoRepeat)
                        retryControl.spaceArmed = true
                }
                // Qt 6.10 Keys exposes no onSpaceReleased; the generic key-release
                // handler carries the button's space-act semantics instead.
                Keys.onReleased: (event) => {
                    if (event.key === Qt.Key_Space && !event.isAutoRepeat
                            && retryControl.spaceArmed) {
                        event.accepted = true
                        retryControl.spaceArmed = false
                        frame.retryRequested()
                    }
                }
                Rectangle {
                    id: retryBackground
                    objectName: "sticker-retry-bg-" + frame.rowId
                    anchors.fill: parent
                    radius: 4 // reference rounded
                    color: retryArea.containsMouse || retryControl.activeFocus
                        ? frame.colors["card-bg-active"] : "transparent"
                    border.width: retryControl.activeFocus ? 1 : 0
                    border.color: frame.colors.accent
                    Accessible.ignored: true
                }
                Text {
                    id: retryText
                    anchors.centerIn: parent
                    text: qsTr("Try again")
                    textFormat: Text.PlainText
                    font.pixelSize: 12
                    color: frame.colors.accent
                    // Pressed feedback must serve both pointer and keyboard:
                    // the armed Space press paints the same glyph shift as a
                    // mouse press (exo-review #1199: keyboard users had none).
                    opacity: (retryArea.containsMouse && retryArea.pressed)
                        || retryControl.spaceArmed ? 0.7 : 1.0
                    Accessible.ignored: true
                }
                MouseArea {
                    id: retryArea
                    objectName: "sticker-retry-area-" + frame.rowId
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: frame.retryRequested()
                }
            }
        }
    }

    // The decoded preview paints inside the same rounded frame once Ready
    // (reference object-contain -> PreserveAspectFit, placeholder hidden).
    AnimatedImage {
        id: stickerImage
        objectName: "sticker-image-" + frame.rowId
        anchors.fill: parent
        fillMode: Image.PreserveAspectFit
        // Keep only the current frame; the sticker media store already caches
        // the compressed bytes, and decoded animations can be much larger.
        cache: false
        playing: true
        paused: !frame.visible || !frame.inViewport
        visible: frame.mediaPainted
        source: frame.mediaState === "ready" ? frame.mediaSource : ""
        onStatusChanged: if (status === Image.Ready && sourceSize.width > 0 && sourceSize.height > 0)
            frame.stickerDecoded(sourceSize.width, sourceSize.height)
        Accessible.ignored: true
    }

    // ring-2: the reference box-shadow rides just outside the frame edge.
    Rectangle {
        objectName: "sticker-ring-" + frame.rowId
        anchors.fill: parent
        anchors.margins: -1
        radius: 13
        color: "transparent"
        border.width: 2
        visible: frame.failedOutgoing || frame.selected
        border.color: frame.failedOutgoing ? frame.colors.danger : frame.colors.accent
        opacity: frame.failedOutgoing ? 0.8 : 0.7
        Accessible.ignored: true
    }
}
