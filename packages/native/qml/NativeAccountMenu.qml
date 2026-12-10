pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Controls.impl as ControlsImpl
import QtQuick.Layouts

// The scroll rail and the fixed footer share the drawer's horizontal grid.
Item {
    id: menu
    anchors.fill: parent
    onVisibleChanged: if (visible) menu.forceActiveFocus()

    required property var colors
    required property var controller
    required property var preferences
    required property string statusLabel
    required property string version
    required property bool menuOpen
    readonly property int rowInset: 8
    readonly property int rowPadding: 10
    readonly property int continuationIndent: rowPadding + 32 + 8
    readonly property int fadeHeight: 20

    signal statusRequested()
    signal personalInfoRequested()
    signal settingsRequested()
    signal appearanceRequested()
    signal aboutRequested()
    signal diagnosticsRequested()
    signal clearCacheRequested()
    signal refreshRequested()
    signal signOutRequested()

    component SectionLabel: Text {
        Layout.fillWidth: true
        Layout.leftMargin: menu.rowPadding
        Layout.rightMargin: menu.rowPadding
        Layout.bottomMargin: 6
        textFormat: Text.PlainText
        color: menu.colors["text-muted"]
        font.pixelSize: 12
        Accessible.role: Accessible.Heading
    }

    component SectionDivider: Rectangle {
        Layout.fillWidth: true
        Layout.leftMargin: menu.rowPadding
        Layout.rightMargin: menu.rowPadding
        Layout.topMargin: 6
        Layout.bottomMargin: 6
        implicitHeight: 1
        color: menu.colors["border-subtle"]
        Accessible.ignored: true
    }

    component ScrollFade: Rectangle {
        id: fade
        property bool atTop: false
        height: menu.fadeHeight
        anchors.left: accountScroll.left
        anchors.right: accountScroll.right
        anchors.leftMargin: menu.rowInset
        anchors.rightMargin: menu.rowInset
        gradient: Gradient {
            GradientStop {
                position: 0
                color: Qt.alpha(menu.colors["bg-elevated"], fade.atTop ? 1 : 0)
            }
            GradientStop {
                position: 1
                color: Qt.alpha(menu.colors["bg-elevated"], fade.atTop ? 0 : 1)
            }
        }
        Accessible.ignored: true
    }

    component CacheDetail: Text {
        Layout.fillWidth: true
        textFormat: Text.PlainText
        color: menu.colors["text-secondary"]
        wrapMode: Text.Wrap
        font.pixelSize: 12
    }

    Flickable {
        id: accountScroll
        objectName: "accountMenuScroll"
        anchors.top: parent.top
        anchors.bottom: footer.top
        anchors.bottomMargin: 4
        anchors.left: parent.left
        anchors.right: parent.right
        clip: true
        contentWidth: width
        contentHeight: accountActions.implicitHeight + 8
        boundsBehavior: Flickable.StopAtBounds
        flickableDirection: Flickable.VerticalFlick
        ScrollBar.vertical: ScrollBar {
            id: accountScrollbar
            policy: ScrollBar.AsNeeded
            padding: 1
            contentItem: Rectangle {
                implicitWidth: 3
                radius: width / 2
                visible: accountScrollbar.size < 1
                color: Qt.alpha(menu.colors["text-secondary"],
                               accountScrollbar.pressed || accountScrollbar.hovered ? 0.85 : 0.45)
            }
        }
    }

    ScrollFade {
        atTop: true
        anchors.top: accountScroll.top
        visible: !accountScroll.atYBeginning
    }

    ScrollFade {
        anchors.bottom: accountScroll.bottom
        visible: !accountScroll.atYEnd
    }

    Connections {
        target: menu.Window.window
        function onActiveFocusItemChanged() {
            const focused = menu.Window.window.activeFocusItem;
            if (!menu.visible || !focused)
                return;
            let ancestor = focused;
            while (ancestor && ancestor !== accountActions)
                ancestor = ancestor.parent;
            if (!ancestor)
                return;

            const rowTop = focused.mapToItem(accountActions, 0, 0).y;
            const rowBottom = rowTop + focused.height;
            const top = accountScroll.contentY;
            const bottom = top + accountScroll.height;
            const padding = menu.fadeHeight;
            if (rowTop < top + padding)
                accountScroll.contentY = Math.max(0, rowTop - padding);
            else if (rowBottom > bottom - padding)
                accountScroll.contentY = Math.min(rowBottom + padding - accountScroll.height,
                    Math.max(0, accountScroll.contentHeight - accountScroll.height));
        }
    }

    ColumnLayout {
        id: footer
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.leftMargin: menu.rowInset
        anchors.rightMargin: menu.rowInset
        anchors.bottom: parent.bottom
        spacing: 0

        SectionDivider {
            objectName: "accountMenuFooterDivider"
            Layout.topMargin: 0
            Layout.bottomMargin: 6
        }
        NativeAccountMenuRow {
            objectName: "signOutButton"
            colors: menu.colors
            text: qsTr("Sign out")
            glyph: "logout_compact"
            danger: true
            onClicked: menu.signOutRequested()
        }
    }

    ColumnLayout {
        id: accountActions
        parent: accountScroll.contentItem
        x: menu.rowInset
        width: accountScroll.width - 2 * menu.rowInset
        spacing: 1

        SectionLabel {
            text: qsTr("Description")
            Layout.topMargin: 8
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: menu.rowPadding
            Layout.rightMargin: menu.rowPadding
            Layout.topMargin: 6
            Layout.bottomMargin: 6
            spacing: 8

            NativeAccountGlyph {
                asset: "dashboard_customize"
                tint: menu.colors["text-primary"]
            }

            ColumnLayout {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                spacing: 1

                Text {
                    Layout.fillWidth: true
                    text: qsTr("Current server")
                    textFormat: Text.PlainText
                    font.pixelSize: 14
                    font.weight: Font.Medium
                    color: menu.colors["text-primary"]
                }

                Text {
                    objectName: "currentServerLabel"
                    Layout.fillWidth: true
                    text: menu.controller.account.serverLabel || ""
                    textFormat: Text.PlainText
                    font.pixelSize: 14
                    elide: Text.ElideRight
                    color: menu.colors["text-secondary"]
                }

                Text {
                    objectName: "currentServerLogin"
                    Layout.fillWidth: true
                    text: menu.controller.account.login || ""
                    textFormat: Text.PlainText
                    font.pixelSize: 14
                    elide: Text.ElideRight
                    color: menu.colors["text-secondary"]
                }
            }
        }

        NativeExternalAccountBlock {
            id: externalBlock
            Layout.fillWidth: true
            visible: menu.controller.authenticated
            controller: menu.controller
            directory: menu.controller.externalAccounts
            admin: menu.controller.externalProviderAdmin
            colors: menu.colors
            menuOpen: menu.menuOpen
        }

        NativeExternalProviderDialog {
            admin: menu.controller.externalProviderAdmin
            colors: menu.colors
        }

        NativeAccountMenuRow {
            id: personalInfoRow
            objectName: "personalInfoAction"
            topDivider: true
            topDividerInset: 16 - menu.rowInset
            topDividerPeerHidden: externalBlock.dividerHideNext
            colors: menu.colors
            text: qsTr("Personal info")
            glyph: "account_circle"
            trailingGlyph: "chevron-right"
            enabled: menu.controller.authenticated
            onClicked: menu.personalInfoRequested()
        }

        NativeAccountMenuRow {
            id: statusRow
            objectName: "ownStatusAction"
            topDivider: true
            topDividerInset: 16 - menu.rowInset
            topDividerPeerHidden: personalInfoRow.dividerHideNext
            colors: menu.colors
            text: qsTr("Status")
            glyph: "sentiment_satisfied"
            detail: menu.statusLabel
            enabled: menu.controller.authenticated
                && String(menu.controller.ownStatusContextKey || "").length > 0
            onClicked: menu.statusRequested()
        }

        SectionDivider {}
        SectionLabel { text: qsTr("Settings") }

        NativeAccountMenuRow {
            id: settingsRow
            objectName: "accountSettingsAction"
            colors: menu.colors
            text: qsTr("Settings")
            glyph: "settings"
            detail: qsTr("Notification sound, Language, Auto sign-out")
            trailingGlyph: "chevron-right"
            onClicked: menu.settingsRequested()
        }

        NativeAccountMenuRow {
            id: appearanceRow
            objectName: "accountAppearanceAction"
            topDivider: true
            topDividerInset: 16 - menu.rowInset
            topDividerPeerHidden: settingsRow.dividerHideNext
            colors: menu.colors
            text: qsTr("Appearance")
            glyph: "draw"
            detail: qsTr("Theme settings")
            trailingGlyph: "chevron-right"
            onClicked: menu.appearanceRequested()
        }

        SectionDivider {}
        SectionLabel { text: qsTr("App version") }

        NativeAccountMenuRow {
            id: aboutRow
            objectName: "aboutAction"
            colors: menu.colors
            text: qsTr("App version")
            glyph: "info"
            trailingText: menu.version
            trailingGlyph: "chevron-right"
            onClicked: menu.aboutRequested()
        }

        NativeAccountMenuRow {
            id: diagnosticsRow
            objectName: "diagnosticsAction"
            topDivider: true
            topDividerInset: 16 - menu.rowInset
            topDividerPeerHidden: aboutRow.dividerHideNext
            colors: menu.colors
            text: qsTr("Diagnostics")
            glyph: "lab_profile"
            trailingGlyph: "chevron-right"
            enabled: menu.controller.authenticated
            onClicked: menu.diagnosticsRequested()
        }

        NativeAccountMenuRow {
            id: clearCacheRow
            objectName: "clearLocalCacheAction"
            topDivider: true
            topDividerInset: 16 - menu.rowInset
            topDividerPeerHidden: diagnosticsRow.dividerHideNext
            colors: menu.colors
            text: qsTr("Clear cache")
            glyph: "delete"
            detail: qsTr("Message cache, local settings, then reload")
            trailingGlyph: "chevron-right"
            enabled: menu.controller.authenticated && !menu.controller.busy
            onClicked: menu.clearCacheRequested()
        }

        SectionDivider {}
        SectionLabel { text: qsTr("On this device") }

        NativeAccountMenuRow {
            id: languageSetting
            objectName: "languageSetting"
            colors: menu.colors
            text: qsTr("Language")
            glyph: "language"
            trailingText: menu.preferences.locale === "ru" ? qsTr("Русский") : qsTr("English")
            trailingGlyph: expanded ? "chevron-up" : "chevron-down"
            Accessible.checkable: true
            Accessible.checked: expanded
            onClicked: expanded = !expanded
        }

        NativeAccountMenuRow {
            id: languageEnRow
            objectName: "language-en"
            topDivider: true
            topDividerInset: 16 - menu.rowInset
            topDividerPeerHidden: languageSetting.dividerHideNext
            colors: menu.colors
            visible: languageSetting.expanded
            leftPadding: menu.continuationIndent
            text: qsTr("English")
            trailingGlyph: menu.preferences.locale === "en" ? "check" : ""
            Accessible.checkable: true
            Accessible.checked: menu.preferences.locale === "en"
            onClicked: menu.preferences.locale = "en"
        }

        NativeAccountMenuRow {
            id: languageRuRow
            objectName: "language-ru"
            topDivider: true
            topDividerInset: 16 - menu.rowInset
            topDividerPeerHidden: languageEnRow.dividerHideNext
            colors: menu.colors
            visible: languageSetting.expanded
            leftPadding: menu.continuationIndent
            text: qsTr("Русский")
            trailingGlyph: menu.preferences.locale === "ru" ? "check" : ""
            Accessible.checkable: true
            Accessible.checked: menu.preferences.locale === "ru"
            onClicked: menu.preferences.locale = "ru"
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: menu.rowPadding
            Layout.rightMargin: menu.rowPadding
            Layout.topMargin: 6
            Layout.bottomMargin: 4
            spacing: 8

            NativeAccountGlyph {
                asset: "folder"
                tint: menu.colors["text-primary"]
            }

            Text {
                Layout.fillWidth: true
                text: qsTr("Disk cache (GB)")
                textFormat: Text.PlainText
                color: menu.colors["text-primary"]
                font.pixelSize: 14
                font.weight: Font.Medium
                wrapMode: Text.Wrap
            }

            SpinBox {
                id: cacheLimit
                objectName: "cacheLimitGb"
                from: 1
                to: 1000
                value: menu.preferences.cacheLimitGb
                locale: Qt.locale(menu.preferences.locale)
                editable: true
                implicitWidth: 96
                implicitHeight: 32
                leftPadding: down.indicator.width
                rightPadding: up.indicator.width
                topPadding: 0
                bottomPadding: 0
                hoverEnabled: true
                font.pixelSize: 14
                Accessible.name: qsTr("Disk cache limit in GB")
                onValueModified: menu.preferences.cacheLimitGb = value

                contentItem: TextInput {
                    text: cacheLimit.displayText
                    clip: true
                    color: menu.colors["text-primary"]
                    selectionColor: menu.colors.accent
                    selectedTextColor: menu.colors["on-accent"]
                    font: cacheLimit.font
                    validator: cacheLimit.validator
                    inputMethodHints: cacheLimit.inputMethodHints
                    horizontalAlignment: Qt.AlignHCenter
                    verticalAlignment: Qt.AlignVCenter
                    selectByMouse: true
                    readOnly: !cacheLimit.editable
                }

                background: Rectangle {
                    radius: 6
                    color: menu.colors["bg-elevated"]
                    border.color: cacheLimit.activeFocus ? menu.colors.accent : menu.colors["border-subtle"]
                }

                down.indicator: Rectangle {
                    objectName: "cacheLimitDecrease"
                    x: 1
                    y: 1
                    width: 29
                    height: cacheLimit.height - 2
                    radius: 5
                    color: cacheLimit.value > cacheLimit.from && (cacheLimit.down.pressed || cacheLimit.down.hovered)
                        ? menu.colors["sidebar-item-hover"] : "transparent"

                    Rectangle {
                        anchors.centerIn: parent
                        width: 14
                        height: 1
                        color: menu.colors[cacheLimit.value > cacheLimit.from ? "text-primary" : "text-muted"]
                    }
                }

                up.indicator: Rectangle {
                    objectName: "cacheLimitIncrease"
                    x: cacheLimit.width - width - 1
                    y: 1
                    width: 29
                    height: cacheLimit.height - 2
                    radius: 5
                    color: cacheLimit.value < cacheLimit.to && (cacheLimit.up.pressed || cacheLimit.up.hovered)
                        ? menu.colors["sidebar-item-hover"] : "transparent"

                    ControlsImpl.ColorImage {
                        anchors.centerIn: parent
                        width: 14
                        height: 14
                        source: "qrc:/workspace/icons/plus.svg"
                        color: menu.colors[cacheLimit.value < cacheLimit.to ? "text-primary" : "text-muted"]
                    }
                }
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.leftMargin: menu.continuationIndent
            Layout.rightMargin: menu.rowPadding
            Layout.bottomMargin: 8
            spacing: 2

            CacheDetail {
                objectName: "cacheSettingsBusy"
                visible: menu.controller.authenticated && menu.preferences.cacheBusy
                text: qsTr("Updating disk cache…")
                Accessible.role: Accessible.AlertMessage
            }

            CacheDetail {
                objectName: "cacheSettingsLimits"
                visible: menu.controller.authenticated
                    && (menu.preferences.cacheBusy || menu.preferences.cacheAppliedLimitBytes > 0)
                text: menu.preferences.cacheAppliedLimitBytes > 0
                    ? qsTr("Requested: %1 GB · Applied: %2 GB").arg(menu.preferences.cacheLimitGb).arg(menu.preferences.cacheAppliedLimitBytes / 1000000000)
                    : qsTr("Requested: %1 GB").arg(menu.preferences.cacheLimitGb)
            }

            CacheDetail {
                objectName: "cacheSettingsUsage"
                visible: menu.controller.authenticated && menu.preferences.cacheAppliedLimitBytes > 0
                text: qsTr("Used: %1").arg(Qt.locale(menu.preferences.locale).formattedDataSize(menu.preferences.cacheUsageBytes, 1, Locale.DataSizeSIFormat))
            }

            CacheDetail {
                objectName: "cacheSettingsUnavailable"
                visible: menu.controller.authenticated && !menu.preferences.cacheBusy && !menu.preferences.cacheAvailable
                text: qsTr("Disk cache is unavailable.")
            }

            CacheDetail {
                objectName: "cacheSettingsError"
                visible: menu.preferences.cacheError.length > 0
                text: menu.preferences.cacheError
                color: menu.colors.danger
                Accessible.role: Accessible.AlertMessage
            }

            CacheDetail {
                visible: menu.preferences.error.length > 0
                text: menu.preferences.error
                color: menu.colors.danger
                Accessible.role: Accessible.AlertMessage
            }
        }

        NativeAccountMenuRow {
            id: refreshRow
            objectName: "refreshButton"
            topDivider: true
            topDividerInset: 16 - menu.rowInset
            colors: menu.colors
            text: qsTr("Refresh")
            glyph: "cached"
            enabled: !menu.controller.busy
            onClicked: menu.refreshRequested()
        }
    }
}
