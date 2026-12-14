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
    // #1569 fix round (exordy finding 4903406466): the opening trigger can be
    // destroyed while the dialog is open (the mail rail's connect row moves to
    // another delegate when the account count grows). A resolver, when set,
    // re-looks-up the live object at close time and wins over the stored one.
    property var focusReturnResolver: null
    // #1442: provider presets (workspace_ui mail-connect-dialog.ui.tsx and
    // mail-presets.lib.ts @ a0f5a195). The account store exposes the parsed,
    // validated list through store.mailPresets; an empty list keeps the
    // dialog in its pre-#1442 custom-only shape (no provider row).
    property var presetList: (store && store.mailPresets) ? store.mailPresets : []
    property bool hasPresets: presetList.length > 0
    // Reference isCustom: presets.length === 0 || selected === CUSTOM; the
    // Custom option is the last entry of the provider model.
    property bool isCustom: !hasPresets || provider.currentIndex >= presetList.length
    // #1474 (upstream workspace_ui PR #474): a preset may omit an endpoint
    // host; the organization serverHost is then asked in one field.
    // Reference needsServerHost at mail-connect-dialog.ui.tsx:54-55:
    // preset != null && (!imap.host || !smtp.host) && !serverHost?.trim().
    property var selectedPreset: (hasPresets && !isCustom) ? presetList[provider.currentIndex] : null
    property bool needsServerHost: {
        const preset = dialog.selectedPreset
        if (preset === null || preset === undefined)
            return false
        if (Boolean(preset.imap.host) && Boolean(preset.smtp.host))
            return false
        return !(preset.serverHost && String(preset.serverHost).trim().length > 0)
    }

    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(540, parent ? parent.width - 32 : 540)
    height: Math.min(implicitHeight, parent ? parent.height - 32 : implicitHeight)
    modal: true
    focus: true
    // #1569 round 9 (exordy finding 4909444384): NoAutoClose exists so a click
    // cannot strand an IN-FLIGHT submit without feedback. It must NOT outlive
    // the submit: once the store only waits for catalog VERIFICATION evidence
    // (verificationRetryVisible), an unreachable outcome would wedge the modal
    // forever. Dismissal in that state is safe - the reconciliation lives in
    // the store, not in the dialog, and the page keeps the status visible via
    // mailConnectUnresolvedNotice after the close.
    // #1569 round 12 (finding 4909967123): verificationRetryVisible now also
    // requires store idle, so a resubmitted POST (pending again, controls
    // silent) re-arms this lock for its whole life - Escape cannot strand it.
    closePolicy: (pending && !verificationRetryVisible)
        ? Popup.NoAutoClose : Popup.CloseOnEscape | Popup.CloseOnPressOutside
    title: qsTr("Connect a mailbox")
    // #1569 round 6 (exordy medium): an interrupted connect whose catalog
    // verification read failed must not wedge this modal. While the store
    // reports the verdict pending and is idle, the dialog offers its own
    // catalog-retry action - and never shows a failure alert for that state,
    // because no evidence proved one.
    // #1569 round 11 (exordy finding 4909767810): the unresolved attempt lives
    // in the STORE, and dismissing DESTROYS this dialog (the page's Loader is
    // active:false when closed). A reopened dialog is a fresh instance whose
    // own pending flag is false - gating the affordance on it hid the retry
    // for an attempt the store is still reconciling. The visibility therefore
    // derives from store state alone; dialog.pending plays no part.
    // #1569 round 12 (exordy finding 4909967123): while a store request is
    // IN FLIGHT the controls must be silent - the recheck's open() would
    // cancel a resubmitted POST, and this property also gates closePolicy,
    // so a true value here unlocked Escape mid-flight. "Idle with the verdict
    // pending" is exactly when the affordance and safe dismissal belong.
    readonly property bool verificationRetryVisible: store !== null
        && store.connectVerificationPending && !store.loading && !store.busy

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
        stops.push(email, password, serverHostInput, imapHost, smtpHost, advancedToggle)
        if (advancedOpen)
            stops.push(username, imapPort, imapTls, smtpPort, smtpTls)
        if (dialog.verificationRetryVisible)
            stops.push(retryButton)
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
        dialog.revealStopInViewport(next)
        return true
    }

    // #1388: at the minimum window size the expanded form overflows the
    // dialog's clipped ScrollView, so the ring could focus a control the
    // user never sees. Reveal the stop after every ring move (nearest-edge
    // scroll): keep the offset when the stop is already inside the viewport,
    // otherwise scroll only far enough to show the stop - and, when moving
    // upward, the label band above it (label line ~16 px + form spacing 8).
    // A Flickable maps content descendants in VIEWPORT coordinates (no
    // content offset baked in), so the stop box compares directly against
    // the viewport height; the offset itself lives on the Flickable, the
    // ScrollView control has no contentY (#1423). The footer submit stop is
    // not scroll content and must never move it.
    function revealStopInViewport(stop) {
        const flick = scroll.contentItem
        if (!flick)
            return
        // isAncestorOf is C++-only in QML; walk the visual parents instead.
        let node = stop
        while (node && node !== flick)
            node = node.parent
        if (node !== flick)
            return
        const top = flick.mapFromItem(stop, 0, 0).y
        const bottom = top + stop.height
        const view = scroll.availableHeight
        if (bottom > view)
            flick.contentY = flick.contentY + (bottom - view)
        else if (top - 24 < 0)
            flick.contentY = Math.max(0, flick.contentY + top - 24)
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
    // #1474 (reference submit(), mail-connect-dialog.ui.tsx:75-88): an
    // endpoint without a fixed host takes the resolved organization
    // serverHost (preset value first, then the typed field).
    function presetEndpoint(key, serverHost) {
        const endpoint = presetList[provider.currentIndex][key]
        return {
            host: endpoint.host ? String(endpoint.host) : serverHost,
            port: endpoint.port,
            tls: endpoint.tls === "starttls" ? "starttls" : "implicit"
        }
    }
    function submit() {
        if (pending || !store)
            return
        errorText = ""
        const custom = dialog.isCustom
        // Reference: serverHost = preset.serverHost?.trim() || typed value;
        // the visible field is required with pattern \S+, so the form never
        // submits while a needed organization host is still blank.
        const preset = custom ? null : presetList[provider.currentIndex]
        let serverHost = ""
        if (preset) {
            serverHost = preset.serverHost ? String(preset.serverHost).trim() : ""
            if (!serverHost)
                serverHost = serverHostInput.text.trim()
            // The reference field is required with pattern \S+, so neither
            // a blank nor a whitespace-carrying host may submit; the alert
            // names the field so the rejection is observable (#1477 review,
            // finding 4875802801).
            if (dialog.needsServerHost && !/^\S+$/.test(serverHost)) {
                dialog.errorText = qsTr("Enter the organization mail server address without spaces.")
                serverHostInput.forceActiveFocus()
                return
            }
        }
        pending = true
        store.connectMailbox({
            email: email.text,
            password: password.text,
            // Reference: username is only read in the custom state and an
            // empty value is sent as absent; the seam applies the same trim.
            username: custom ? username.text : "",
            imap: custom
                ? settings({hostText: imapHost.text, portText: imapPort.text, tlsIndex: imapTls.currentIndex}, 993)
                : presetEndpoint("imap", serverHost),
            smtp: custom
                ? settings({hostText: smtpHost.text, portText: smtpPort.text, tlsIndex: smtpTls.currentIndex}, 465)
                : presetEndpoint("smtp", serverHost)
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
            } else if (result === "unresolved") {
                // #1569 round 9 (exordy finding 4909444394): the store retired
                // the attempt without proof either way (e.g. the folders
                // disappeared while the verdict waited). The outcome is
                // UNKNOWN: state that, with NO retry advice - the mailbox may
                // still commit server-side, so "check the settings and try
                // again" could duplicate it. pending is false again, so the
                // dialog is dismissable; nothing is force-opened.
                dialog.errorText = qsTr("Workspace could not confirm whether it added the mailbox.")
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
        serverHostInput.clear()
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
        let target = focusReturnTarget
        if (focusReturnResolver) {
            const live = focusReturnResolver()
            if (live)
                target = live
        }
        focusReturnTarget = null
        focusReturnResolver = null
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
        objectName: "mailConnectScroll"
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
            // #1474: reference renders the organization-host field between
            // password and the custom-only fieldset, only while the selected
            // preset needs it (mail-connect-dialog.ui.tsx:148-161). The
            // placeholder is a reference literal, not an i18n string.
            Label {
                objectName: "mailConnectServerHostLabel"
                text: qsTr("Organization mail server address")
                visible: dialog.needsServerHost
                Accessible.labelFor: serverHostInput
                color: dialog.colors["text-primary"]
            }
            NativeField {
                id: serverHostInput
                objectName: "mailConnectServerHost"
                colors: dialog.colors
                visible: dialog.needsServerHost
                Layout.fillWidth: true
                Accessible.name: qsTr("Organization mail server address")
                placeholderText: "mail.example.com"
                maximumLength: 253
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

            Label {
                objectName: "mailConnectVerificationNotice"
                Layout.fillWidth: true
                visible: dialog.verificationRetryVisible
                text: qsTr("Workspace could not confirm whether it added the mailbox.")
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
            id: retryButton
            objectName: "mailConnectRetryVerification"
            colors: dialog.colors
            visible: dialog.verificationRetryVisible
            text: qsTr("Retry")
            onClicked: dialog.store.retryCatalogVerification()
            Keys.onTabPressed: (event) => { if (dialog.focusNextStop(1)) event.accepted = true }
            Keys.onBacktabPressed: (event) => { if (dialog.focusNextStop(-1)) event.accepted = true }
        }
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
