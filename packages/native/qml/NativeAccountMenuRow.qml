pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Controls.impl as ControlsImpl
import QtQuick.Layouts

Button {
    id: row

    required property var colors
    property string glyph: ""
    property string detail: ""
    property string trailingText: ""
    property string trailingGlyph: ""
    property bool expanded: false
    property bool danger: false

    // Unified row-list divider contract (docs/NATIVE_PANEL_MENU_DIVIDERS.md,
    // workspace_ui a0f5a195 panel-menu-list.css): a 1 px border-subtle line
    // above this row, inset from both edges, hidden while this row or the
    // preceding list item is hovered or keyboard-focused (an expanded row
    // hides only its own line, mirroring the aria-expanded rule). Opt-in per
    // list; the divider is a child, so it adds no layout height.
    property bool topDivider: false
    property int topDividerInset: 16
    property bool topDividerPeerHidden: false
    readonly property bool dividerHideSelf: enabled && (hovered || visualFocus)
    readonly property bool dividerHideNext: enabled && !expanded && (hovered || visualFocus)

    Layout.fillWidth: true
    leftPadding: 10
    rightPadding: 10
    topPadding: 5
    bottomPadding: 5
    hoverEnabled: true
    focusPolicy: Qt.StrongFocus
    Accessible.name: row.text
    Accessible.description: detail.length ? detail : trailingText

    background: Rectangle {
        radius: 8
        color: row.down || row.hovered ? row.colors["sidebar-item-hover"]
            : row.expanded ? row.colors["card-bg"] : "transparent"
        opacity: row.down ? 0.8 : 1
        border.color: row.colors.accent
        border.width: row.activeFocus ? 1 : 0
    }

    contentItem: RowLayout {
        spacing: 8
        opacity: row.enabled ? 1 : 0.6

        NativeAccountGlyph {
            objectName: "accountMenuLeadingGlyph"
            visible: row.glyph.length > 0
            asset: row.glyph
            tint: row.danger ? row.colors.danger : row.colors["text-primary"]
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            Layout.minimumHeight: 32
            spacing: 2

            Text {
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignVCenter
                text: row.text
                textFormat: Text.PlainText
                color: row.danger ? row.colors.danger : row.colors["text-primary"]
                font.pixelSize: 14
                font.weight: Font.Medium
                lineHeightMode: Text.FixedHeight
                lineHeight: 20
                wrapMode: Text.Wrap
                Accessible.ignored: true
            }

            Text {
                visible: row.detail.length > 0
                Layout.fillWidth: true
                text: row.detail
                textFormat: Text.PlainText
                color: row.colors["text-secondary"]
                font.pixelSize: 13
                lineHeightMode: Text.FixedHeight
                lineHeight: 17
                wrapMode: Text.Wrap
                Accessible.ignored: true
            }
        }

        Text {
            visible: row.trailingText.length > 0
            Layout.maximumWidth: row.availableWidth / 3
            text: row.trailingText
            textFormat: Text.PlainText
            color: row.colors["text-secondary"]
            font.pixelSize: 14
            elide: Text.ElideRight
            Accessible.ignored: true
        }

        ControlsImpl.ColorImage {
            visible: row.trailingGlyph.length > 0
            Layout.preferredWidth: 16
            Layout.preferredHeight: 16
            sourceSize: Qt.size(16, row.trailingGlyph === "chevron-down" || row.trailingGlyph === "chevron-up" ? 8 : 16)
            source: row.trailingGlyph.length ? "qrc:/workspace/icons/" + row.trailingGlyph + ".svg" : ""
            fillMode: Image.PreserveAspectFit
            color: row.colors["text-primary"]
            Accessible.ignored: true
        }
    }

    NativeListDivider {
        objectName: row.objectName.length > 0 ? "rowDivider-" + row.objectName : ""
        visible: row.topDivider && !row.dividerHideSelf && !row.topDividerPeerHidden
        colors: row.colors
        inset: row.topDividerInset
    }
}
