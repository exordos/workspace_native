pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Dialog {
    id: dialog
    objectName: "groupwareAccountDialog"
    required property var controller
    required property var colors
    property string section
    property string requestUuid
    property bool pending: false
    property bool connected: false
    property bool retryUnchanged: false
    property string errorText
    property var focusReturnTarget: null
    readonly property bool mail: section === "mail"

    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(540, parent ? parent.width - 32 : 540)
    height: Math.min(implicitHeight, parent ? parent.height - 32 : implicitHeight)
    modal: true
    focus: true
    closePolicy: pending ? Popup.NoAutoClose : Popup.CloseOnEscape | Popup.CloseOnPressOutside
    title: mail ? qsTr("Add mail account") : qsTr("Add calendar account")

    function openFor(sectionName) {
        if (visible || pending)
            return
        section = sectionName
        requestUuid = controller.newGroupwareAccountUuid()
        open()
    }

    // #1136: keyboard modality via the accepted #1114 per-stop trap - Qt 6.10
    // never propagates Tab out of focused TextInputs/Controls to a Popup root,
    // so every focusable stop routes its own Tab/Backtab through this ring.
    function focusableStops() {
        const stops = []
        if (!connected) {
            stops.push(address, username, password)
            if (mail) {
                stops.push(imap.stopHost, imap.stopPort, imap.stopTls)
                stops.push(smtp.stopHost, smtp.stopPort, smtp.stopTls)
            }
        }
        stops.push(cancelButton)
        if (!connected)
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
        // Focus outside the stop set: forward enters at the first stop,
        // backward at the last, so the cycle is a ring (reauth pattern).
        const next = index < 0
            ? (offset > 0 ? stops[0] : stops[stops.length - 1])
            : stops[(index + offset + stops.length) % stops.length]
        next.forceActiveFocus()
        return true
    }

    function submit() {
        if (pending || connected)
            return
        errorText = ""
        const fields = { username: username.text, password: password.text }
        if (mail) {
            fields.email = address.text
            fields.imap = imap.settings()
            fields.smtp = smtp.settings()
        } else {
            fields.url = address.text
        }
        pending = controller.addGroupwareAccount(section, requestUuid, fields)
        if (!pending)
            errorText = qsTr("Check the address, sign-in details, and server settings.")
    }

    onOpened: address.forceActiveFocus()
    onAboutToHide: password.clear()
    onClosed: {
        address.clear()
        username.clear()
        imap.reset()
        smtp.reset()
        requestUuid = ""
        connected = false
        retryUnchanged = false
        errorText = ""
        const target = focusReturnTarget
        focusReturnTarget = null
        if (target && target.visible && target.enabled)
            target.forceActiveFocus()
    }

    Connections {
        target: dialog.controller
        function onGroupwareAccountFinished(uuid, accepted, retryUnchanged) {
            if (uuid !== dialog.requestUuid)
                return
            dialog.pending = false
            dialog.connected = accepted
            dialog.retryUnchanged = !accepted && (dialog.retryUnchanged || retryUnchanged)
            if (accepted)
                password.clear()
            else if (dialog.retryUnchanged)
                dialog.errorText = qsTr("Workspace could not confirm whether it added the account. Retry with the same settings or cancel.")
            else
                dialog.errorText = qsTr("Workspace could not confirm the connection. Check the settings and try again.")
        }
        function onGroupwareAccountContextLost() {
            dialog.pending = false
            dialog.close()
        }
    }

    background: Rectangle {
        radius: 12
        color: dialog.colors["bg-elevated"]
        border.color: dialog.colors["border-subtle"]
    }

    header: Label {
        text: dialog.title
        color: dialog.colors["text-primary"]
        padding: 16
        font.pixelSize: 18
        font.weight: Font.DemiBold
        Accessible.role: Accessible.Heading
    }

    contentItem: ScrollView {
        id: scroll
        implicitHeight: form.implicitHeight
        contentWidth: availableWidth
        clip: true

        ColumnLayout {
            id: form
            objectName: "groupwareAccountForm"
            width: scroll.availableWidth
            spacing: 8

            ColumnLayout {
                Layout.fillWidth: true
                visible: !dialog.connected
                enabled: !dialog.pending && !dialog.retryUnchanged
                spacing: 8

                Label {
                    text: dialog.mail ? qsTr("Email address") : qsTr("HTTPS CalDAV URL")
                    Accessible.labelFor: address
                    color: dialog.colors["text-primary"]
                }
                NativeField {
                    id: address
                    objectName: "groupwareAccountAddress"
                    colors: dialog.colors
                    Layout.fillWidth: true
                    Accessible.name: dialog.mail ? qsTr("Email address") : qsTr("HTTPS CalDAV URL")
                    inputMethodHints: dialog.mail ? Qt.ImhEmailCharactersOnly : Qt.ImhUrlCharactersOnly
                    maximumLength: dialog.mail ? 320 : 2048
                    Keys.onTabPressed: (event) => { if (dialog.focusNextStop(1)) event.accepted = true }
                    Keys.onBacktabPressed: (event) => { if (dialog.focusNextStop(-1)) event.accepted = true }
                }
                Label {
                    id: usernameLabel
                    text: dialog.mail ? qsTr("Username (optional)") : qsTr("Username")
                    Accessible.labelFor: username
                    color: dialog.colors["text-primary"]
                }
                NativeField {
                    id: username
                    objectName: "groupwareAccountUsername"
                    colors: dialog.colors
                    Layout.fillWidth: true
                    Accessible.name: usernameLabel.text
                    maximumLength: 512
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
                    objectName: "groupwareAccountPassword"
                    colors: dialog.colors
                    Layout.fillWidth: true
                    Accessible.name: qsTr("Password")
                    echoMode: TextInput.Password
                    inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoPredictiveText
                    maximumLength: 1024
                    Keys.onTabPressed: (event) => { if (dialog.focusNextStop(1)) event.accepted = true }
                    Keys.onBacktabPressed: (event) => { if (dialog.focusNextStop(-1)) event.accepted = true }
                }
                EndpointFields {
                    id: imap
                    objectName: "groupwareAccountImapFields"
                    visible: dialog.mail
                    Layout.fillWidth: true
                    protocol: qsTr("IMAP")
                    defaultPort: 993
                }
                EndpointFields {
                    id: smtp
                    objectName: "groupwareAccountSmtpFields"
                    visible: dialog.mail
                    Layout.fillWidth: true
                    protocol: qsTr("SMTP")
                    defaultPort: 587
                    defaultTlsIndex: 1
                }
            }

            Label {
                objectName: "groupwareAccountStatus"
                Layout.fillWidth: true
                visible: text.length > 0
                text: dialog.connected
                    ? qsTr("Account added. Workspace will import your data after it connects to the provider.")
                    : dialog.pending ? qsTr("Adding account…") : dialog.errorText
                color: dialog.errorText.length > 0 ? dialog.colors["danger"] : dialog.colors["text-primary"]
                wrapMode: Text.Wrap
                Accessible.role: Accessible.AlertMessage
            }
        }
    }

    footer: RowLayout {
        spacing: 8
        Item { Layout.fillWidth: true }
        NativeButton {
            id: cancelButton
            objectName: "groupwareAccountCancel"
            colors: dialog.colors
            text: dialog.connected ? qsTr("Done") : qsTr("Cancel")
            enabled: !dialog.pending
            Layout.bottomMargin: 12
            Layout.rightMargin: dialog.connected ? 12 : 0
            onClicked: dialog.close()
            Keys.onTabPressed: (event) => { if (dialog.focusNextStop(1)) event.accepted = true }
            Keys.onBacktabPressed: (event) => { if (dialog.focusNextStop(-1)) event.accepted = true }
        }
        NativeButton {
            id: submitButton
            objectName: "groupwareAccountSubmit"
            colors: dialog.colors
            primary: true
            text: dialog.retryUnchanged ? qsTr("Retry") : qsTr("Connect")
            visible: !dialog.connected
            enabled: !dialog.pending && address.text.trim().length > 0 && password.text.length > 0
                && (dialog.mail ? imap.complete && smtp.complete : username.text.trim().length > 0)
            Layout.bottomMargin: 12
            Layout.rightMargin: 12
            onClicked: dialog.submit()
            Keys.onTabPressed: (event) => { if (dialog.focusNextStop(1)) event.accepted = true }
            Keys.onBacktabPressed: (event) => { if (dialog.focusNextStop(-1)) event.accepted = true }
        }
    }

    component EndpointFields: ColumnLayout {
        id: endpoint
        required property string protocol
        required property int defaultPort
        property int defaultTlsIndex: 0
        readonly property bool complete: host.text.trim().length > 0 && port.acceptableInput
        readonly property Item stopHost: host
        readonly property Item stopPort: port
        readonly property Item stopTls: tls

        function settings() {
            return { host: host.text, port: Number(port.text), tls: tls.currentIndex === 0 ? "implicit" : "starttls" }
        }

        function reset() {
            host.clear()
            port.text = String(defaultPort)
            tls.currentIndex = defaultTlsIndex
        }

        Label {
            text: qsTr("%1 server").arg(endpoint.protocol)
            Accessible.labelFor: host
            color: dialog.colors["text-primary"]
        }
        RowLayout {
            Layout.fillWidth: true
            NativeField {
                id: host
                objectName: endpoint.protocol + "Host"
                colors: dialog.colors
                Layout.fillWidth: true
                Accessible.name: qsTr("%1 server").arg(endpoint.protocol)
                placeholderText: qsTr("Hostname")
                maximumLength: 253
                Keys.onTabPressed: (event) => { if (dialog.focusNextStop(1)) event.accepted = true }
                Keys.onBacktabPressed: (event) => { if (dialog.focusNextStop(-1)) event.accepted = true }
            }
            NativeField {
                id: port
                objectName: endpoint.protocol + "Port"
                colors: dialog.colors
                Layout.preferredWidth: 75
                text: String(endpoint.defaultPort)
                Accessible.name: qsTr("%1 port").arg(endpoint.protocol)
                inputMethodHints: Qt.ImhDigitsOnly
                validator: IntValidator { bottom: 1; top: 65535 }
                Keys.onTabPressed: (event) => { if (dialog.focusNextStop(1)) event.accepted = true }
                Keys.onBacktabPressed: (event) => { if (dialog.focusNextStop(-1)) event.accepted = true }
            }
            ComboBox {
                id: tls
                objectName: endpoint.protocol + "Security"
                Accessible.name: qsTr("%1 encryption").arg(endpoint.protocol)
                model: [qsTr("TLS"), qsTr("STARTTLS")]
                currentIndex: endpoint.defaultTlsIndex
                Keys.onTabPressed: (event) => { if (dialog.focusNextStop(1)) event.accepted = true }
                Keys.onBacktabPressed: (event) => { if (dialog.focusNextStop(-1)) event.accepted = true }
            }
        }
    }
}
