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

    readonly property bool unavailable: stickerState === "unavailable"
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
        }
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
