pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Effects
import QtQuick.Layouts

// #1257: mailbox connect dialog cloning workspace_ui
// mail-connect-dialog.ui.tsx at ad280b02 (design doc
// docs/NATIVE_DESKTOP_MAIL_ACCOUNT_CONNECT.md). Field order is fixed:
// (#1442 provider row, when presets exist,) email, password, IMAP host,
// SMTP host; the <details> Advanced block maps
// to the mailConnectAdvanced disclosure and auto-opens when a submit is
// rejected (same user-visible outcome as onInvalid).
Dialog {
    id: dialog
    objectName: "mailConnectDialog"
    required property var store
    required property var colors
    property bool pending: false
    property string errorText: ""
    property bool advancedOpen: false
    property var focusReturnTarget: null
    // #1442: provider presets (workspace_ui mail-connect-dialog.ui.tsx and
    // mail-presets.lib.ts @ a0f5a195). The account store exposes the parsed,
    // validated list through store.mailPresets; an empty list keeps the
    // dialog in its pre-#1442 custom-only shape (no provider row).
    property var presetList: (store && store.mailPresets) ? store.mailPresets : []
    property bool hasPresets: presetList.length > 0
    // Reference isCustom: presets.length === 0 || selected === CUSTOM; the
    // Custom option is the last entry of the provider model.
    property bool isCustom: !hasPresets || provider.currentIndex >= presetList.length

    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(540, parent ? parent.width - 32 : 540)
    height: Math.min(implicitHeight, parent ? parent.height - 32 : implicitHeight)
    modal: true
    focus: true
    closePolicy: pending ? Popup.NoAutoClose : Popup.CloseOnEscape | Popup.CloseOnPressOutside
    title: qsTr("Connect a mailbox")

    function openDialog() {
        if (visible || pending)
            return
        errorText = ""
        advancedOpen = false
        open()
    }

    // #1136 keyboard modality: every focusable stop routes its own
    // Tab/Backtab through the ring (Qt 6.10 never propagates Tab from a
    // focused TextInput to a Popup root).
    function focusableStops() {
        const stops = []
        if (dialog.hasPresets)
            stops.push(provider)
        stops.push(email, password, imapHost, smtpHost, advancedToggle)
        if (advancedOpen)
            stops.push(username, imapPort, imapTls, smtpPort, smtpTls)
        stops.push(submitButton)
        return stops.filter(function (stop) { return stop.visible && stop.enabled })
    }
    function focusNextStop(offset) {
        const stops = focusableStops()
        if (stops.length === 0)
            return false
        let index = -1
        for (let i = 0; i < stops.length; ++i) {
            if (stops[i].activeFocus) {
                index = i
                break
            }
        }
        const next = index < 0
            ? (offset > 0 ? stops[0] : stops[stops.length - 1])
            : stops[(index + offset + stops.length) % stops.length]
        next.forceActiveFocus()
        return true
    }

    function settings(endpoint, defaultPort) {
        const port = Number(endpoint.portText)
        return {
            host: endpoint.hostText,
            port: port >= 1 && port <= 65535 ? port : defaultPort,
            tls: endpoint.tlsIndex === 1 ? "starttls" : "implicit"
        }
    }
    // #1442: the preset endpoints are submitted verbatim (already validated
    // by the store's parser); the connectMailbox seam re-checks them.
    function presetEndpoint(key) {
        const endpoint = presetList[provider.currentIndex][key]
        return {
            host: endpoint.host,
            port: endpoint.port,
            tls: endpoint.tls === "starttls" ? "starttls" : "implicit"
        }
    }
    function submit() {
        if (pending || !store)
            return
        errorText = ""
        pending = true
        const custom = dialog.isCustom
        store.connectMailbox({
            email: email.text,
            password: password.text,
            // Reference: username is only read in the custom state and an
            // empty value is sent as absent; the seam applies the same trim.
            username: custom ? username.text : "",
            imap: custom
                ? settings({hostText: imapHost.text, portText: imapPort.text, tlsIndex: imapTls.currentIndex}, 993)
                : presetEndpoint("imap"),
            smtp: custom
                ? settings({hostText: smtpHost.text, portText: smtpPort.text, tlsIndex: smtpTls.currentIndex}, 465)
                : presetEndpoint("smtp")
        })
    }

    Connections {
        target: dialog.store
        enabled: dialog.store !== null
        function onMailboxConnectFinished(result) {
            if (!dialog.pending)
                return
            dialog.pending = false
            if (result === "created") {
                dialog.close()
            } else if (result === "forbidden") {
                dialog.errorText = qsTr("You do not have permission to connect a mailbox.")
            } else {
                dialog.errorText = qsTr("Could not save this mailbox. Check the settings and try again.")
                dialog.advancedOpen = true
            }
        }
    }

    onOpened: email.forceActiveFocus()
    onClosed: {
        email.clear()
        password.clear()
        imapHost.clear()
        smtpHost.clear()
        username.clear()
        imapPort.text = "993"
        smtpPort.text = "465"
        imapTls.currentIndex = 0
        smtpTls.currentIndex = 0
        if (hasPresets)
            provider.currentIndex = 0
        pending = false
        errorText = ""
        advancedOpen = false
        const target = focusReturnTarget
        focusReturnTarget = null
        if (target && target.visible && target.enabled)
            target.forceActiveFocus()
    }

    background: Rectangle {
        radius: 12
        color: dialog.colors["bg-elevated"]
        border.color: dialog.colors["border-subtle"]
    }

    header: ColumnLayout {
        spacing: 2
        Label {
            text: dialog.title
            color: dialog.colors["text-primary"]
            topPadding: 16
            leftPadding: 16
            rightPadding: 16
            font.pixelSize: 18
            font.weight: Font.DemiBold
            Accessible.role: Accessible.Heading
        }
        Label {
            objectName: "mailConnectDescription"
            text: qsTr("Enter the details for an existing mailbox.")
            color: dialog.colors["text-secondary"]
            leftPadding: 16
            rightPadding: 16
            wrapMode: Text.Wrap
            Layout.leftMargin: 16
            Layout.rightMargin: 16
            font.pixelSize: 13
        }
    }

    contentItem: ScrollView {
        id: scroll
        implicitHeight: Math.min(contentHeight, 520)
        contentWidth: availableWidth
        clip: true

        ColumnLayout {
            id: form
            objectName: "mailConnectForm"
            width: scroll.availableWidth
            spacing: 8
            enabled: !dialog.pending

            // #1442: reference renders the provider Select as the FIRST form
            // field whenever presets exist (mail-connect-dialog.ui.tsx @
            // a0f5a195); the first preset is preselected and Custom is the
            // trailing option. The placeholder string is carried as the
            // accessible description (Qt Basic has no ComboBox placeholder
            // and the reference placeholder never renders behind the
            // preselection).
            Label {
                objectName: "mailConnectProviderLabel"
                text: qsTr("Email service")
                visible: dialog.hasPresets
                Accessible.labelFor: provider
                color: dialog.colors["text-primary"]
            }
            ComboBox {
                id: provider
                objectName: "mailConnectProvider"
                visible: dialog.hasPresets
                Layout.fillWidth: true
                Accessible.name: qsTr("Email service")
                Accessible.description: qsTr("Choose an email service")
                enabled: !dialog.pending
                model: {
                    const names = []
                    for (const preset of dialog.presetList)
                        names.push(preset.name)
                    names.push(qsTr("Custom"))
                    return names
                }
                currentIndex: 0
                Keys.onTabPressed: (event) => { if (dialog.focusNextStop(1)) event.accepted = true }
                Keys.onBacktabPressed: (event) => { if (dialog.focusNextStop(-1)) event.accepted = true }
            }
            Label {
                text: qsTr("Email address")
                Accessible.labelFor: email
                color: dialog.colors["text-primary"]
            }
            NativeField {
                id: email
                objectName: "mailConnectEmail"
                colors: dialog.colors
                Layout.fillWidth: true
                Accessible.name: qsTr("Email address")
                inputMethodHints: Qt.ImhEmailCharactersOnly
                maximumLength: 320
                Keys.onTabPressed: (event) => { if (dialog.focusNextStop(1)) event.accepted = true }
                Keys.onBacktabPressed: (event) => { if (dialog.focusNextStop(-1)) event.accepted = true }
            }
            Label {
                text: qsTr("Password")
                Accessible.labelFor: password
                color: dialog.colors["text-primary"]
            }
            NativeField {
                id: password
                objectName: "mailConnectPassword"
                colors: dialog.colors
                Layout.fillWidth: true
                Accessible.name: qsTr("Password")
                echoMode: TextInput.Password
                inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoPredictiveText
                maximumLength: 1024
                Keys.onTabPressed: (event) => { if (dialog.focusNextStop(1)) event.accepted = true }
                Keys.onBacktabPressed: (event) => { if (dialog.focusNextStop(-1)) event.accepted = true }
            }
            Label {
                objectName: "mailConnectImapHostLabel"
                text: qsTr("IMAP server")
                visible: dialog.isCustom
                Accessible.labelFor: imapHost
                color: dialog.colors["text-primary"]
            }
            NativeField {
                id: imapHost
                objectName: "mailConnectImapHost"
                colors: dialog.colors
                visible: dialog.isCustom
                Layout.fillWidth: true
                Accessible.name: qsTr("IMAP server")
                maximumLength: 253
                Keys.onTabPressed: (event) => { if (dialog.focusNextStop(1)) event.accepted = true }
                Keys.onBacktabPressed: (event) => { if (dialog.focusNextStop(-1)) event.accepted = true }
            }
            Label {
                objectName: "mailConnectSmtpHostLabel"
                text: qsTr("SMTP server")
                visible: dialog.isCustom
                Accessible.labelFor: smtpHost
                color: dialog.colors["text-primary"]
            }
            NativeField {
                id: smtpHost
                objectName: "mailConnectSmtpHost"
                colors: dialog.colors
                visible: dialog.isCustom
                Layout.fillWidth: true
                Accessible.name: qsTr("SMTP server")
                maximumLength: 253
                Keys.onTabPressed: (event) => { if (dialog.focusNextStop(1)) event.accepted = true }
                Keys.onBacktabPressed: (event) => { if (dialog.focusNextStop(-1)) event.accepted = true }
            }

            ItemDelegate {
                id: advancedToggle
                objectName: "mailConnectAdvanced"
                Layout.fillWidth: true
                height: 32
                padding: 0
                leftPadding: 2
                // #1442: the reference keeps the advanced <details> inside the
                // custom-only fieldset - with a preset selected the whole
                // disclosure is hidden, not just collapsed.
                visible: dialog.isCustom
                text: qsTr("Advanced settings")
                // Deviation: Qt 6.10 Quick has no Accessible.expanded; the
                // chevron glyph conveys the disclosure state visually.
                contentItem: RowLayout {
                    spacing: 6
                    Image {
                        source: dialog.advancedOpen
                            ? "qrc:/workspace/icons-masked/chevron-up.svg"
                            : "qrc:/workspace/icons-masked/chevron-down.svg"
                        sourceSize.width: 14
                        sourceSize.height: 14
                        Layout.alignment: Qt.AlignVCenter
                        layer.enabled: true
                        layer.effect: MultiEffect {
                            colorization: 1.0
                            colorizationColor: dialog.colors["text-secondary"]
                        }
                    }
                    Label {
                        text: advancedToggle.text
                        color: dialog.colors["text-secondary"]
                        font.pixelSize: 14
                        Layout.fillWidth: true
                    }
                }
                background: Item {}
                onClicked: dialog.advancedOpen = !dialog.advancedOpen
                Keys.onReturnPressed: (event) => { dialog.advancedOpen = !dialog.advancedOpen; event.accepted = true }
                Keys.onSpacePressed: (event) => { dialog.advancedOpen = !dialog.advancedOpen; event.accepted = true }
                Keys.onTabPressed: (event) => { if (dialog.focusNextStop(1)) event.accepted = true }
                Keys.onBacktabPressed: (event) => { if (dialog.focusNextStop(-1)) event.accepted = true }
            }

            GridLayout {
                objectName: "mailConnectAdvancedGrid"
                Layout.fillWidth: true
                columns: 2
                columnSpacing: 12
                rowSpacing: 8
                visible: dialog.advancedOpen && dialog.isCustom

                Label {
                    text: qsTr("Username")
                    Accessible.labelFor: username
                    color: dialog.colors["text-primary"]
                    Layout.columnSpan: 2
                }
                NativeField {
                    id: username
                    objectName: "mailConnectUsername"
                    colors: dialog.colors
                    Layout.columnSpan: 2
                    Layout.fillWidth: true
                    Accessible.name: qsTr("Username")
                    placeholderText: qsTr("Same as the email address")
                    maximumLength: 512
                    Keys.onTabPressed: (event) => { if (dialog.focusNextStop(1)) event.accepted = true }
                    Keys.onBacktabPressed: (event) => { if (dialog.focusNextStop(-1)) event.accepted = true }
                }
                Label {
                    text: qsTr("IMAP port")
                    Accessible.labelFor: imapPort
                    color: dialog.colors["text-primary"]
                }
                Label {
                    text: qsTr("IMAP encryption")
                    Accessible.labelFor: imapTls
                    color: dialog.colors["text-primary"]
                }
                NativeField {
                    id: imapPort
                    objectName: "mailConnectImapPort"
                    colors: dialog.colors
                    text: "993"
                    Accessible.name: qsTr("IMAP port")
                    inputMethodHints: Qt.ImhDigitsOnly
                    validator: IntValidator { bottom: 1; top: 65535 }
                    Layout.fillWidth: true
                    Keys.onTabPressed: (event) => { if (dialog.focusNextStop(1)) event.accepted = true }
                    Keys.onBacktabPressed: (event) => { if (dialog.focusNextStop(-1)) event.accepted = true }
                }
                ComboBox {
                    id: imapTls
                    objectName: "mailConnectImapTls"
                    Layout.fillWidth: true
                    Accessible.name: qsTr("IMAP encryption")
                    model: [qsTr("TLS"), qsTr("STARTTLS")]
                    currentIndex: 0
                    Keys.onTabPressed: (event) => { if (dialog.focusNextStop(1)) event.accepted = true }
                    Keys.onBacktabPressed: (event) => { if (dialog.focusNextStop(-1)) event.accepted = true }
                }
                Label {
                    text: qsTr("SMTP port")
                    Accessible.labelFor: smtpPort
                    color: dialog.colors["text-primary"]
                }
                Label {
                    text: qsTr("SMTP encryption")
                    Accessible.labelFor: smtpTls
                    color: dialog.colors["text-primary"]
                }
                NativeField {
                    id: smtpPort
                    objectName: "mailConnectSmtpPort"
                    colors: dialog.colors
                    text: "465"
                    Accessible.name: qsTr("SMTP port")
                    inputMethodHints: Qt.ImhDigitsOnly
                    validator: IntValidator { bottom: 1; top: 65535 }
                    Layout.fillWidth: true
                    Keys.onTabPressed: (event) => { if (dialog.focusNextStop(1)) event.accepted = true }
                    Keys.onBacktabPressed: (event) => { if (dialog.focusNextStop(-1)) event.accepted = true }
                }
                ComboBox {
                    id: smtpTls
                    objectName: "mailConnectSmtpTls"
                    Layout.fillWidth: true
                    Accessible.name: qsTr("SMTP encryption")
                    model: [qsTr("TLS"), qsTr("STARTTLS")]
                    currentIndex: 0
                    Keys.onTabPressed: (event) => { if (dialog.focusNextStop(1)) event.accepted = true }
                    Keys.onBacktabPressed: (event) => { if (dialog.focusNextStop(-1)) event.accepted = true }
                }
            }

            Label {
                objectName: "mailConnectAlert"
                Layout.fillWidth: true
                visible: text.length > 0
                text: dialog.errorText
                color: dialog.colors["notice-base"]
                wrapMode: Text.Wrap
                Accessible.role: Accessible.AlertMessage
            }
        }
    }

    footer: RowLayout {
        spacing: 8
        Layout.margins: 12
        NativeButton {
            id: submitButton
            objectName: "mailConnectSubmit"
            colors: dialog.colors
            primary: true
            text: dialog.pending ? qsTr("Connecting…") : qsTr("Connect")
            enabled: !dialog.pending
            Layout.fillWidth: true
            onClicked: dialog.submit()
            Keys.onTabPressed: (event) => { if (dialog.focusNextStop(1)) event.accepted = true }
            Keys.onBacktabPressed: (event) => { if (dialog.focusNextStop(-1)) event.accepted = true }
        }
    }
}
