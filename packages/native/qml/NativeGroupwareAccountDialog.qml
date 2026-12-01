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
    readonly property bool mail: section === "mail"

    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(540, parent ? parent.width - 32 : 540)
    height: Math.min(implicitHeight, parent ? parent.height - 32 : implicitHeight)
    modal: true
    focus: true
    closePolicy: pending ? Popup.NoAutoClose : Popup.CloseOnEscape
    title: mail ? qsTr("Add mail account") : qsTr("Add calendar account")

    function openFor(sectionName) {
        if (visible || pending)
            return
        section = sectionName
        requestUuid = controller.newGroupwareAccountUuid()
        open()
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
                }
                EndpointFields {
                    id: imap
                    visible: dialog.mail
                    Layout.fillWidth: true
                    protocol: qsTr("IMAP")
                    defaultPort: 993
                }
                EndpointFields {
                    id: smtp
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
            colors: dialog.colors
            text: dialog.connected ? qsTr("Done") : qsTr("Cancel")
            enabled: !dialog.pending
            Layout.bottomMargin: 12
            Layout.rightMargin: dialog.connected ? 12 : 0
            onClicked: dialog.close()
        }
        NativeButton {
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
        }
    }

    component EndpointFields: ColumnLayout {
        id: endpoint
        required property string protocol
        required property int defaultPort
        property int defaultTlsIndex: 0
        readonly property bool complete: host.text.trim().length > 0 && port.acceptableInput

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
                colors: dialog.colors
                Layout.fillWidth: true
                Accessible.name: qsTr("%1 server").arg(endpoint.protocol)
                placeholderText: qsTr("Hostname")
                maximumLength: 253
            }
            NativeField {
                id: port
                colors: dialog.colors
                Layout.preferredWidth: 75
                text: String(endpoint.defaultPort)
                Accessible.name: qsTr("%1 port").arg(endpoint.protocol)
                inputMethodHints: Qt.ImhDigitsOnly
                validator: IntValidator { bottom: 1; top: 65535 }
            }
            ComboBox {
                id: tls
                Accessible.name: qsTr("%1 encryption").arg(endpoint.protocol)
                model: [qsTr("TLS"), qsTr("STARTTLS")]
                currentIndex: endpoint.defaultTlsIndex
            }
        }
    }
}
