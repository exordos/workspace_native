pragma ComponentBehavior: Bound
import QtQuick

// Shared row-list divider for the unified divider scheme
// (docs/NATIVE_PANEL_MENU_DIVIDERS.md, workspace_ui a0f5a195
// shared/ui/panel-menu-row/panel-menu-list.css): a 1 px line in the
// border-subtle token drawn above every row except the first, inset by
// `inset` on both sides (16 regular / 8 compact / 0 none). The owning row
// or the preceding row hides it (opacity/visible), mirroring the CSS
// hover/focus-visible suppression; the visibility wiring lives with each
// row/list, the component only paints the line.
Rectangle {
    id: divider

    required property var colors
    property int inset: 16

    y: 0
    x: inset
    width: Math.max(0, parent ? parent.width - 2 * inset : 0)
    height: 1
    color: colors["border-subtle"]
    Accessible.ignored: true
}
