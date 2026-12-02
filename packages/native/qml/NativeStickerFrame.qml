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
    property string mediaPath: ""
    property string stickerUuid: ""
    signal retryRequested()
    // Lazy start (reference IntersectionObserver shape): ask once when the
    // catalog state reaches ready - whether that happens before incubation
    // (catalog first, then the delegate mounts) or after it (pump resolves
    // while the bubble is already visible).
    signal mediaRequested()
    Component.onCompleted: if (stickerState === "ready") mediaRequested()
    onStickerStateChanged: if (stickerState === "ready") mediaRequested()

    readonly property bool unavailable: stickerState === "unavailable"
    readonly property bool mediaPainted: mediaState === "ready" && stickerImage.status === Image.Ready
    readonly property string placeholderLabel: unavailable
        ? qsTr("Sticker unavailable")
        : qsTr("Loading stickers...")

    objectName: "sticker-frame-" + rowId
    width: frameWidth
    height: frameHeight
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
            // Reference sticker-media.ui.tsx:162-174: a failed download keeps
            // the placeholder column and adds the retry label below it
            // (t("sticker.retryLoad"), en "Try again").
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                objectName: "sticker-retry-" + frame.rowId
                visible: frame.mediaState === "failed"
                text: qsTr("Try again")
                textFormat: Text.PlainText
                font.pixelSize: 12
                color: frame.colors.accent
                Accessible.role: Accessible.Button
                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: frame.retryRequested()
                }
            }
        }
    }

    // The decoded preview paints inside the same rounded frame once Ready
    // (reference object-contain -> PreserveAspectFit, placeholder hidden).
    Image {
        id: stickerImage
        objectName: "sticker-image-" + frame.rowId
        anchors.fill: parent
        fillMode: Image.PreserveAspectFit
        asynchronous: true
        visible: frame.mediaPainted
        source: frame.mediaState === "ready" && frame.mediaPath !== ""
            ? "file://" + frame.mediaPath : ""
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
