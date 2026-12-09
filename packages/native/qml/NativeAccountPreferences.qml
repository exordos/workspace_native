pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Controls.impl as ControlsImpl

ScrollView {
    id: panel
    required property var preferences
    required property var colors
    signal shortcutsRequested()
    required property bool appearance
    // Issue #637: the background section talks to the ChatBackground store and
    // the conversation the user has open (chatKey = stream:<uuid>|topic:<uuid>,
    // empty with no conversation - then "Only this chat" stays disabled).
    // Name note: NOT "background" - Controls declare background as FINAL on
    // ScrollView, so overriding it kills the whole QML type.
    property var chatBackground: null
    property string chatKey: ""
    readonly property int sectionInset: 8
    clip: true
    contentWidth: availableWidth
    readonly property var sections: appearance ? [
        {key:"theme", title:qsTr("Theme settings"), choices:[]},
        {key:"sidebarSortMode", title:qsTr("Stream and topic order"), choices:[
            ["last_message",qsTr("Last message")], ["unread_first",qsTr("Unread first")], ["alphabetical",qsTr("By name")]]},
        {key:"folderRailLayout", title:qsTr("Folder layout"), choices:[
            ["vertical",qsTr("Vertical rail")], ["horizontal",qsTr("Horizontal tabs")]]},
        {key:"chatListDensity", title:qsTr("Chat list density"), choices:[
            ["general",qsTr("Standard")], ["compact",qsTr("Compact")]]},
        {key:"chatAnimations", title:qsTr("Message animations"), choices:[
            [true,qsTr("Enabled")], [false,qsTr("Disabled")]]},
        {key:"background", title:qsTr("Chat background"), choices:[]}
    ] : [
        {key:"chatClickAction",title:qsTr("Chat click"),hint:qsTr("What to open when clicking a chat"),choices:[
            ["stream",qsTr("General chat and topics")],["latestTopic",qsTr("Latest topic"),qsTr("Click the avatar to open the general chat")]]},
        {key:"notificationSound",title:qsTr("Notification sound"),choices:[
            ["default",qsTr("Default")],["subtle",qsTr("Subtle")],["digital",qsTr("Digital")],["glass",qsTr("Glass")],["pulse",qsTr("Pulse")],["none",qsTr("Off")]]},
        {key:"locale",title:qsTr("Language"),choices:[["en","English"],["ru","Русский"]]},
        {key:"authIdleTimeout",title:qsTr("Auto sign-out"),hint:qsTr("After inactivity"),choices:[
            ["6h",qsTr("6 hours")],["12h",qsTr("12 hours")],["24h",qsTr("24 hours")],["3d",qsTr("3 days")],["7d",qsTr("7 days")],["never",qsTr("Never")]]}
    ]
    readonly property var modes: [["light",qsTr("Light")],["dark",qsTr("Dark")],["system",qsTr("System")]]
    readonly property var palettes: [["orange-warm",qsTr("Warm orange")],["blue-cold",qsTr("Cold blue")],
        ["blue-mist",qsTr("Blue mist")],["emerald-chat",qsTr("Emerald chat")]]

    function setChoice(key, value) {
        preferences[key] = value
        if (key === "notificationSound") preferences.previewNotificationSound()
    }
    NativeTheme { id: previewTheme }
    component Option: Button {
        id: option
        required property string key
        required property var choice
        required property int index
        // Unified row-list divider (docs/NATIVE_PANEL_MENU_DIVIDERS.md):
        // 1 px border-subtle line above the row, inset none for these panes,
        // hidden while this row or the previous option is hovered/focused.
        property bool topDivider: false
        property Item prevOption: null
        readonly property bool dividerHideSelf: enabled && (hovered || visualFocus)
        readonly property bool dividerHideNext: enabled && (hovered || visualFocus)
        objectName: "accountOption-" + key + "-" + choice[0]
        checked: panel.preferences[key] === choice[0]
        hoverEnabled: true
        Accessible.checkable: true
        Accessible.checked: checked
        Accessible.name: choice[1]
        onClicked: panel.setChoice(key, choice[0])
        horizontalPadding: 8
        verticalPadding: 4
        implicitHeight: Math.max(40, implicitContentHeight + topPadding + bottomPadding)
        contentItem: RowLayout {
            spacing: 8
            Item {
                visible: option.key === "paletteId"
                Layout.preferredWidth: 32
                Layout.preferredHeight: 32
                Accessible.ignored: true
                Rectangle {
                    anchors.centerIn: parent
                    width: 18
                    height: 18
                    radius: width / 2
                    color: parent.visible
                        ? previewTheme.palettes[option.choice[0]][panel.preferences.dark ? "dark" : "light"].accent
                        : "transparent"
                }
            }
            NativeAccountGlyph {
                visible: option.key === "mode"
                objectName: "accountPreferenceModeGlyph"
                asset: visible ? ({light:"wb_sunny",dark:"bedtime",system:"desktop_windows"})[option.choice[0]] : ""
                tint: panel.colors["text-primary"]
            }
            ColumnLayout {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                spacing: 2
                Label {
                    Layout.fillWidth: true
                    text: option.choice[1]
                    font.pixelSize: 13
                    font.weight: option.checked ? Font.Medium : Font.Normal
                    wrapMode: Text.Wrap
                    color: panel.colors["text-primary"]
                }
                Label {
                    Layout.fillWidth: true
                    visible: text.length > 0
                    text: option.choice[2] || ""
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                    color: panel.colors["text-secondary"]
                }
            }
            Item {
                Layout.preferredWidth: 20
                Layout.preferredHeight: 20
                Accessible.ignored: true
                ControlsImpl.ColorImage {
                    anchors.centerIn: parent
                    width: 16
                    height: 16
                    visible: option.checked
                    source: "qrc:/workspace/icons/check.svg"
                    sourceSize.width: 16
                    fillMode: Image.PreserveAspectFit
                    color: panel.colors["text-primary"]
                }
            }
        }
        background: Rectangle {
            radius: 7
            color: option.checked || option.down ? panel.colors["card-bg-active"]
                : option.hovered ? panel.colors["card-bg"] : "transparent"
            border.width: option.visualFocus ? 1 : 0
            border.color: panel.colors.accent
        }
        NativeListDivider {
            objectName: "rowDivider-" + option.objectName
            visible: option.topDivider && !option.dividerHideSelf
                && !(option.prevOption && option.prevOption.dividerHideNext)
            colors: panel.colors
            inset: 0
        }
    }

    component OptionsPane: Pane {
        x: 4
        width: parent.width - 8
        padding: 6
        background: Rectangle {
            radius: 10
            color: panel.colors["bg-elevated"]
            border.color: panel.colors["border-subtle"]
        }
    }

    Column {
        x: panel.sectionInset
        width: Math.max(0, panel.availableWidth - 2 * panel.sectionInset)
        spacing: 4
        Repeater {
            model: panel.sections
            Column {
                id: section
                required property var modelData
                width: Math.max(0, panel.availableWidth - 2 * panel.sectionInset)
                spacing: 6
                property bool expanded: false
                Button {
                    id: toggle
                    objectName: "accountSetting-" + section.modelData.key
                    // Issue #726: localized titles (e.g. the stream/topic order
                    // label) were elided at the drawer's width although vertical
                    // space was free - let the title wrap and let the row grow
                    // instead of clipping the text.
                    width: section.width
                    height: Math.max(section.modelData.hint ? 54 : 42,
                        implicitContentHeight + topPadding + bottomPadding)
                    horizontalPadding: 10
                    verticalPadding: 8
                    hoverEnabled: true
                    Accessible.name: section.modelData.title
                    Accessible.checkable: true; Accessible.checked: section.expanded
                    onClicked: section.expanded = !section.expanded
                    contentItem: RowLayout {
                        spacing: 8
                        ColumnLayout {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            spacing: 2
                            Label { Layout.fillWidth: true; text: section.modelData.title; font.pixelSize: 14; font.weight: Font.Medium; wrapMode: Text.Wrap; color: panel.colors["text-primary"] }
                            Label { Layout.fillWidth: true; visible: text.length > 0; text: section.modelData.hint || ""; font.pixelSize: 12; wrapMode: Text.Wrap; color: panel.colors["text-secondary"] }
                        }
                        Label {
                            objectName: "accountSettingValue-" + section.modelData.key
                            readonly property var selected: section.modelData.key === "theme"
                                ? panel.modes.find(mode => mode[0] === panel.preferences.mode)
                                : section.modelData.choices.find(choice => choice[0] === panel.preferences[section.modelData.key])
                            visible: text.length > 0
                            Layout.minimumWidth: 0
                            Layout.maximumWidth: toggle.availableWidth * 0.35
                            text: selected ? selected[1] : ""
                            font.pixelSize: 12
                            wrapMode: Text.Wrap
                            horizontalAlignment: Text.AlignRight
                            color: panel.colors["text-secondary"]
                        }
                        // Issue #725 (workspace_ui e0194ff, right-panel-user-settings.ui.tsx:253):
                        // inline disclosure uses the shared 16 px SVG chevron family with a
                        // right (collapsed) -> up (expanded) direction change, tinted like the
                        // row (panel-menu-row.ui.tsx button is text-text-primary). Literal
                        // "›"/"⌃" glyphs are not part of that family.
                        NativeDisclosureChevron {
                            objectName: "accountSettingChevron-" + section.modelData.key
                            Layout.preferredWidth: 16
                            Layout.preferredHeight: 16
                            sourceSize: Qt.size(16, section.expanded ? 8 : 16)
                            source: "qrc:/workspace/icons/" + (section.expanded ? "chevron-up" : "chevron-right") + ".svg"
                            color: panel.colors["text-primary"]
                        }
                    }
                    background: Rectangle {
                        radius: 8
                        color: toggle.hovered || toggle.down ? panel.colors["sidebar-item-hover"]
                            : section.expanded ? panel.colors["card-bg"] : "transparent"
                        border.width: toggle.visualFocus ? 1 : 0
                        border.color: panel.colors.accent
                    }
                }
                OptionsPane {
                    visible: section.expanded && section.modelData.choices.length > 0
                    contentItem: ColumnLayout {
                        spacing: 2
                        Repeater {
                            id: choicesRepeater
                            model: section.modelData.choices
                            Option { required property var modelData; key: section.modelData.key; choice: modelData;
                                topDivider: index > 0; prevOption: choicesRepeater.itemAt(index - 1)
                                Layout.fillWidth: true }
                        }
                    }
                }
                OptionsPane {
                    objectName: "accountThemeOptions"
                    visible: section.expanded && section.modelData.key === "theme"
                    contentItem: ColumnLayout {
                        spacing: 2
                        Repeater {
                            id: modesRepeater
                            model: panel.modes
                            Option { required property var modelData; key: "mode"; choice: modelData;
                                topDivider: index > 0; prevOption: modesRepeater.itemAt(index - 1)
                                Layout.fillWidth: true }
                        }
                        // Unified divider (inset none) at the mode/palette
                        // junction, see docs/NATIVE_PANEL_MENU_DIVIDERS.md.
                        Rectangle {
                            objectName: "accountThemeModePaletteDivider"
                            Layout.fillWidth: true
                            Layout.leftMargin: 0
                            Layout.rightMargin: 0
                            Layout.topMargin: 5
                            Layout.bottomMargin: 5
                            implicitHeight: 1
                            color: panel.colors["border-subtle"]
                        }
                        Repeater {
                            id: palettesRepeater
                            model: panel.palettes
                            Option { required property var modelData; key: "paletteId"; choice: modelData;
                                topDivider: index > 0; prevOption: palettesRepeater.itemAt(index - 1)
                                Layout.fillWidth: true }
                        }
                    }
                }
                // Issue #637: the background section's own options surface
                // (reference ChatBackgroundSettings inside the appearance
                // accordion). Loaded only while expanded to keep the pinned
                // binding budgets untouched.
                Loader {
                    id: backgroundLoader
                    active: section.expanded && section.modelData.key === "background"
                    width: parent.width - 16
                    x: 8
                    sourceComponent: backgroundPanelComponent
                }
                Component {
                    id: backgroundPanelComponent
                    NativeChatBackgroundPanel {
                        colors: panel.colors
                        chatBackground: panel.chatBackground
                        chatKey: panel.chatKey
                    }
                }
            }
        }
        NativeButton {
            objectName: "accountKeyboardShortcuts"
            visible: !panel.appearance
            width: parent.width
            colors: panel.colors
            text: qsTr("Keyboard shortcuts")
            onClicked: panel.shortcutsRequested()
        }
    }
}
