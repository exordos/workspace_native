pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ColumnLayout {
    id: block
    required property var controller
    required property var directory
    required property var admin
    required property var colors
    required property bool menuOpen
    property bool expanded: false
    property string formMode: ""
    property string nextService: ""
    property var selected: ({})
    readonly property bool formOpen: form.visible || confirmation.visible || groupwareForm.visible
    // Forwards the toggle row's suppression so the following row (personal
    // info) can hide its own divider while this block's trigger is hovered
    // (docs/NATIVE_PANEL_MENU_DIVIDERS.md).
    readonly property bool dividerHideNext: toggleRow.dividerHideNext
    spacing: 6

    component AccountAction: MenuItem {
        id: action
        property bool danger: false
        implicitHeight: 36
        icon.width: 18
        icon.height: 18
        icon.color: danger ? block.colors.danger : block.colors["text-primary"]
        palette.windowText: icon.color
        palette.highlightedText: icon.color
        background: Rectangle {
            radius: 5
            color: action.highlighted || action.hovered ? block.colors["sidebar-item-hover"] : "transparent"
        }
    }

    function begin(mode, row) {
        directory.cancelForm()
        formMode = mode
        provider.currentIndex = 0
        selected = row || ({})
        host.text = selected.server || ""
        email.text = selected.email || ""
        accountLabel.text = selected.label || ""
        secret.clear()
        if (mode === "delete") confirmation.open()
        else form.open()
    }
    function finish() {
        secret.clear()
        form.close()
        confirmation.close()
        selected = ({})
        formMode = ""
    }
    onExpandedChanged: {
        if (expanded) { directory.open(); admin.probe() }
        else { finish(); directory.close() }
    }
    onMenuOpenChanged: if (!menuOpen) expanded = false
    Connections {
        target: block.directory
        function onSaved() { block.finish() }
        function onContextLost() { block.expanded = false }
    }
    NativeAccountMenuRow {
        id: toggleRow
        objectName: "externalAccountsToggle"
        // The block sits on the account menu's row grid (x = 8 from the
        // drawer edge), so the regular 16 px absolute inset is 8 here.
        topDivider: true
        topDividerInset: 8
        colors: block.colors
        text: qsTr("External accounts")
        glyph: "links_compact"
        expanded: block.expanded
        trailingGlyph: block.expanded ? "chevron-up" : "chevron-down"
        Accessible.checkable: true
        Accessible.checked: block.expanded
        onClicked: block.expanded = !block.expanded
    }
    Pane {
        objectName: "externalAccountPanel"
        visible: block.expanded
        Layout.fillWidth: true
        Layout.leftMargin: 4
        Layout.rightMargin: 4
        Layout.bottomMargin: 6
        padding: 10
        background: Rectangle {
            radius: 10
            color: block.colors["bg-elevated"]
            border.color: block.colors["border-subtle"]
        }
        contentItem: ColumnLayout {
            spacing: 10
            Label {
                objectName: "externalAccountsError"; Layout.fillWidth: true
                visible: block.directory.loadFailed; wrapMode: Text.Wrap
                text: qsTr("Could not load external accounts. Check access and try again.")
                color: block.colors["notice-base"]; Accessible.role: Accessible.AlertMessage
            }
            Label {
                visible: block.directory.loading; Layout.fillWidth: true
                text: qsTr("Checking…"); color: block.colors["text-secondary"]
            }
            Label {
                objectName: "externalAccountsEmpty"; Layout.fillWidth: true
                visible: !block.directory.loading && !block.directory.loadFailed && block.directory.rows.length === 0
                text: qsTr("No external accounts connected yet."); wrapMode: Text.Wrap; color: block.colors["text-secondary"]
            }
            Label {
                visible: block.directory.rows.length > 0
                text: qsTr("Connected")
                font.pixelSize: 12
                color: block.colors["text-secondary"]
            }
            Repeater {
                model: block.directory.rows
                ColumnLayout {
                    id: entry; required property var modelData
                    readonly property bool zulip: modelData.provider === "zulip"
                    readonly property bool calendar: modelData.provider === "caldav"
                    readonly property string providerLabel: zulip ? "Zulip"
                        : calendar ? qsTr("Calendar (CalDAV)") : qsTr("Mail (IMAP/SMTP)")
                    Layout.fillWidth: true
                    RowLayout {
                        Layout.fillWidth: true
                        Layout.minimumHeight: 36
                        spacing: 8
                        Item {
                            Layout.preferredWidth: 32
                            Layout.preferredHeight: 32
                            Accessible.ignored: true
                            Image {
                                visible: entry.zulip
                                anchors.centerIn: parent
                                width: 24
                                height: 24
                                source: "qrc:/workspace/icons/zulip-external-account.svg"
                                sourceSize.width: 24
                                fillMode: Image.PreserveAspectFit
                            }
                            NativeAccountGlyph {
                                visible: !entry.zulip
                                anchors.centerIn: parent
                                asset: entry.calendar ? "calendar" : "mail"
                                tint: block.colors["text-primary"]
                            }
                        }
                        ColumnLayout {
                            Layout.fillWidth: true; Layout.minimumWidth: 0; spacing: 1
                            Label {
                                objectName: "externalAccountName-" + entry.modelData.id; Layout.fillWidth: true; Layout.minimumWidth: 0
                                text: entry.modelData.displayName || entry.modelData.email || entry.modelData.server || entry.providerLabel
                                textFormat: Text.PlainText
                                wrapMode: Text.Wrap
                                font.pixelSize: 13
                                font.weight: Font.Medium
                                color: block.colors["text-primary"]
                            }
                            Label {
                                Layout.fillWidth: true; Layout.minimumWidth: 0
                                objectName: "externalAccountStatus-" + entry.modelData.id
                                text: entry.providerLabel + " · " + block.statusLabel(entry.modelData)
                                textFormat: Text.PlainText
                                wrapMode: Text.Wrap
                                font.pixelSize: 12
                                color: block.colors["text-secondary"]
                            }
                        }
                        NativeIconButton {
                            id: actions
                            objectName: "externalAccountActions-" + entry.modelData.id
                            asset: "more.svg"
                            colors: block.colors
                            iconColor: block.colors["text-primary"]
                            glyphSize: 16
                            enabled: !block.directory.busy
                            Accessible.name: qsTr("External account actions")
                            implicitWidth: 32
                            implicitHeight: 32
                            onClicked: menu.popup(actions, actions.width - menu.width, actions.height + 4)
                            Menu {
                                id: menu
                                objectName: "externalAccountActionMenu"
                                padding: 5
                                background: Rectangle {
                                    implicitWidth: 188
                                    radius: 9
                                    color: block.colors["bg-elevated"]
                                    border.color: block.colors["border-subtle"]
                                }
                                AccountAction { objectName: "externalAccountEdit"; text: qsTr("Edit"); icon.source: "qrc:/workspace/icons/pen.svg"; onTriggered: block.begin("edit",entry.modelData) }
                                AccountAction {
                                    objectName: "externalAccountReconnect"; text: qsTr("Reconnect"); icon.source: "qrc:/workspace/icons/build.svg"
                                    visible: entry.zulip && ["auth_required","degraded"].includes(entry.modelData.status)
                                    height: visible ? implicitHeight : 0
                                    onTriggered: block.begin("reconnect",entry.modelData)
                                }
                                AccountAction { objectName: "externalAccountDelete"; text: qsTr("Delete"); icon.source: "qrc:/workspace/icons/delete.svg"; danger: true; onTriggered: block.begin("delete",entry.modelData) }
                            }
                        }
                    }
                    Label { Layout.fillWidth: true; Layout.leftMargin: 40; visible: text.length > 0; text: entry.modelData.safeError || ""; textFormat: Text.PlainText; wrapMode: Text.Wrap; color: block.colors["notice-base"] }
                }
            }
            Label { Layout.fillWidth: true; wrapMode: Text.Wrap; text: qsTr("Linked services let you sign in to the same profile from different messengers without setting it up again"); font.pixelSize: 12; color: block.colors["text-secondary"] }
            NativeAccountMenuRow {
                id: connectRow
                objectName: "externalAccountConnect"
                colors: block.colors
                text: qsTr("Connect service")
                glyph: "add"
                expanded: true
                enabled: !block.directory.busy
                onClicked: block.begin("create", {})
            }
            Rectangle {
                objectName: "externalProviderSeparator"
                visible: providerEntry.visible
                Layout.fillWidth: true
                Layout.leftMargin: 8
                Layout.rightMargin: 8
                Layout.preferredHeight: 1
                color: block.colors["border-subtle"]
            }
            NativeAccountMenuRow {
                id: providerEntry
                objectName: "externalProviderEntry"
                visible: block.admin.accessStatus === "granted"
                colors: block.colors
                text: qsTr("Integration settings")
                detail: qsTr("Organization-wide external service settings")
                glyph: "business_center"
                trailingGlyph: "chevron-right"
                onClicked: block.admin.openDialog()
            }
        }
    }
    function statusLabel(row) {
        if (row.disabled) return qsTr("Synchronization is stopped")
        if (row.live) return qsTr("Connected")
        if (row.status === "syncing") return qsTr("Synchronizing…")
        const labels = {new:qsTr("Checking…"),connecting:qsTr("Checking connection…"),backfill:qsTr("Loading history…"),
            fast_backfill:qsTr("Loading history…"),active:qsTr("Connection is active"),live:qsTr("Connection is active"),
            degraded:qsTr("Connection needs attention"),error:qsTr("Connection needs attention"),
            auth_required:qsTr("Zulip credentials need to be updated"),disconnected:qsTr("Synchronization is stopped"),
            suspended:qsTr("The integration was suspended by an administrator")}
        return labels[row.status] || qsTr("Checking…")
    }
    Dialog {
        id: form; parent: Overlay.overlay; anchors.centerIn: parent
        modal: true; focus: true; width: Math.min(440, parent.width - 32)
        title: block.formMode === "edit" ? qsTr("Edit external account") : block.formMode === "reconnect" ? qsTr("Reconnect") : qsTr("Connect external account")
        readonly property bool choosingProvider: block.formMode === "create"
        readonly property bool editingGroupware: block.formMode === "edit" &&
            ["imap_smtp", "caldav"].includes(block.selected.provider)
        readonly property bool zulip: !editingGroupware && (!choosingProvider || provider.currentIndex === 0)
        readonly property bool canSaveGroupware: editingGroupware &&
            (secret.text.length > 0 || accountLabel.text.trim() !== (block.selected.label || "")) &&
            (accountLabel.text.trim().length > 0 || !block.selected.label)
        readonly property bool duplicate: choosingProvider && zulip && block.directory.hasZulip
        onClosed: {
            secret.clear()
            block.directory.cancelForm()
            const service = block.nextService
            block.nextService = ""
            if (service && block.expanded && block.controller.authenticated) {
                groupwareForm.focusReturnTarget = connectRow
                groupwareForm.openFor(service)
            }
        }
        contentItem: ColumnLayout {
            Label { visible: !form.editingGroupware; text: qsTr("Provider"); color: block.colors["text-secondary"] }
            NativeComboBox {
                id: provider
                objectName: "externalAccountProvider"
                visible: !form.editingGroupware
                Layout.fillWidth: true
                colors: block.colors
                model: form.choosingProvider
                    ? ["Zulip", qsTr("Mail (IMAP/SMTP)"), qsTr("Calendar (CalDAV)")]
                    : ["Zulip"]
                Accessible.name: qsTr("Provider")
            }
            Label { Layout.fillWidth: true; visible: form.duplicate; text: qsTr("Zulip is already connected."); color: block.colors["text-secondary"] }
            NativeField { id: host; objectName: "externalAccountServer"; visible: form.zulip && !form.duplicate; Layout.fillWidth: true; colors: block.colors; placeholderText: qsTr("Server URL"); Accessible.name: placeholderText }
            NativeField { id: email; objectName: "externalAccountEmail"; visible: form.zulip && !form.duplicate; Layout.fillWidth: true; colors: block.colors; placeholderText: qsTr("Email"); Accessible.name: placeholderText }
            Label {
                visible: form.editingGroupware
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                text: block.selected.displayName || ""
                textFormat: Text.PlainText
                color: block.colors["text-primary"]
            }
            NativeField {
                id: accountLabel
                objectName: "externalAccountLabel"
                visible: form.editingGroupware
                Layout.fillWidth: true
                colors: block.colors
                placeholderText: qsTr("Account name")
                Accessible.name: placeholderText
                maximumLength: 256
            }
            NativeField {
                id: secret
                objectName: "externalAccountCredential"
                visible: form.editingGroupware || (form.zulip && !form.duplicate)
                Layout.fillWidth: true
                colors: block.colors
                placeholderText: form.editingGroupware ? qsTr("New password (optional)") : qsTr("API key")
                Accessible.name: placeholderText
                echoMode: TextInput.Password
                inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoPredictiveText
            }
            Label { visible: block.directory.saveFailed; Layout.fillWidth: true; wrapMode: Text.Wrap; text: qsTr("Could not update the external account. Check the details and try again."); color: block.colors["notice-base"]; Accessible.role: Accessible.AlertMessage }
            RowLayout {
                Layout.fillWidth: true; Item { Layout.fillWidth: true }
                NativeButton { objectName: "externalAccountCancel"; text: qsTr("Cancel"); colors: block.colors; onClicked: form.close() }
                NativeButton {
                    objectName: "externalAccountSubmit"; colors: block.colors; primary: true
                    visible: form.editingGroupware || (form.zulip && !form.duplicate)
                    enabled: !block.directory.busy && !block.directory.loading && !block.directory.loadFailed
                        && (form.editingGroupware ? form.canSaveGroupware
                            : /^https:\/\/[^\s/]+/.test(host.text.trim()) && email.text.trim().length > 0
                              && (block.formMode === "edit" || secret.text.trim().length > 0))
                    text: block.formMode === "edit" ? qsTr("Save") : qsTr("Connect")
                    onClicked: {
                        if (form.editingGroupware)
                            block.directory.saveGroupware(block.selected.id, accountLabel.text, secret.text)
                        else
                            block.directory.save(block.formMode, block.selected.id || "", host.text, email.text, secret.text)
                        secret.clear()
                    }
                }
                NativeButton {
                    objectName: "externalAccountProviderNext"
                    colors: block.colors
                    primary: true
                    visible: form.choosingProvider && !form.zulip
                    text: qsTr("Next")
                    onClicked: {
                        block.nextService = provider.currentIndex === 1 ? "mail" : "calendar"
                        form.close()
                    }
                }
            }
        }
    }
    NativeGroupwareAccountDialog {
        id: groupwareForm
        controller: block.controller
        colors: block.colors
    }
    Dialog {
        id: confirmation; parent: Overlay.overlay; anchors.centerIn: parent; modal: true; focus: true
        width: Math.min(400,parent.width - 32); title: qsTr("Delete external account?")
        onClosed: block.directory.cancelForm()
        contentItem: ColumnLayout {
            Label { Layout.fillWidth: true; text: block.selected.displayName || block.selected.email || block.selected.server || "Zulip"; textFormat: Text.PlainText; wrapMode: Text.Wrap }
            Label {
                visible: ["imap_smtp", "caldav"].includes(block.selected.provider)
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                text: block.selected.disabled
                    ? qsTr("Workspace can delete this account after its imported data is removed.")
                    : qsTr("If this account has imported data, Workspace will disconnect it and keep that data.")
            }
            Label { visible: block.directory.saveFailed; text: qsTr("Could not delete the external account."); Accessible.role: Accessible.AlertMessage }
            RowLayout {
                NativeButton { colors: block.colors; text: qsTr("Cancel"); onClicked: confirmation.close() }
                NativeButton { objectName: "externalAccountDeleteConfirm"; colors: block.colors; text: qsTr("Delete"); enabled: !block.directory.busy; onClicked: block.directory.remove(block.selected.id) }
            }
        }
    }
}
