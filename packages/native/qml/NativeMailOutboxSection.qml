pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Effects
import QtQuick.Layouts

// #1370: per-account Outbox view in the mail list column
// (docs/NATIVE_DESKTOP_MAIL_OUTBOX.md, reference workspace_ui
// ad280b0 mail/features/compose/mail-outbox.ui.tsx). The ledger is dormant:
// rows come from MailStore::outboxItems and no HTTP is issued by this view.
Item {
    id: section
    objectName: "mailOutboxRoot"

    property var mail
    property string account: ""
    property var colors
    // Reference mailboxLabel = the account's mailbox email (optional line
    // under the heading); empty hides it.
    property string mailboxLabel: ""
    // Dormant round: the wire refresh does not exist yet, so loading/error
    // are page-level state the view mirrors (the window cases drive them).
    property bool loading: false
    property bool error: false
    property bool canRetry: false
    signal retryRequested()

    readonly property color textColor: colors["text-primary"]
    readonly property color mutedColor: colors["text-secondary"]
    readonly property color borderColor: colors["border-subtle"]
    // @min-[46rem] container query on the section (mail-outbox.ui.tsx:66):
    // the three-column row grid applies from 46rem = 736 px section width.
    readonly property bool wide: width >= 736
    property bool attentionOnly: false
    // The ledger announces through mailChanged; a revision counter is the
    // only legal way to re-run the rows read from a QML binding. The rows
    // also re-issue when `wide` flips so delegates re-incubate in the other
    // shape (delegates incubated hidden never get laid out in Qt 6.10).
    property int revision: 0
    Connections {
        target: section.mail
        function onMailChanged() { section.revision += 1 }
    }
    readonly property var rows: {
        section.revision;
        section.wide;
        const all = section.mail && section.account
            ? section.mail.outboxItems(section.account) : [];
        return section.attentionOnly ? all.filter(row => row.needsAttention) : all;
    }

    ColumnLayout {
        id: body
        anchors.fill: parent
        anchors.margins: 20 // section p-5
        spacing: 12         // section gap-3

        // Header: h2 text-sm semibold + optional email line, description text-xs.
        ColumnLayout {
            id: header
            Layout.fillWidth: true
            spacing: 4 // header space-y-1
            RowLayout {
                Layout.fillWidth: true
                spacing: 8 // gap-x-2
                Text {
                    objectName: "mailOutboxHeading"
                    text: qsTr("Outbox")
                    font.pixelSize: 14
                    font.weight: Font.DemiBold
                    color: section.textColor
                }
                Text {
                    objectName: "mailOutboxMailboxLabel"
                    visible: section.mailboxLabel.length > 0
                    text: section.mailboxLabel
                    font.pixelSize: 12
                    color: section.mutedColor
                    elide: Text.ElideRight
                    Layout.maximumWidth: 320
                }
                Item { Layout.fillWidth: true }
            }
            Text {
                objectName: "mailOutboxDescription"
                Layout.fillWidth: true
                text: qsTr("Messages waiting to be sent, being checked, or needing attention.")
                font.pixelSize: 12
                wrapMode: Text.WordWrap
                color: section.mutedColor
            }
        }

        // Filter segment: grid w-80 max-w-full grid-cols-2 rounded-lg bg-card-bg.
        Rectangle {
            id: filterGroup
            objectName: "mailOutboxFilterGroup"
            Layout.alignment: Qt.AlignLeft
            implicitWidth: Math.min(320, body.width) // w-80 max-w-full
            implicitHeight: 36 // px-2 py-2 text-sm: 8+8+20 line box
            radius: 8
            color: section.colors["card-bg"]
            Accessible.role: Accessible.Grouping
            Accessible.name: qsTr("Outbox filter")
            RowLayout {
                anchors.fill: parent
                spacing: 0
                OutboxFilterSegment {
                    Layout.preferredWidth: Math.floor(filterGroup.width / 2)
                    Layout.fillHeight: true
                    objectName: "mailOutboxFilterAll"
                    label: qsTr("All")
                    selected: !section.attentionOnly
                    activeColor: section.colors["card-bg-active"]
                    activeTextColor: section.textColor
                    inactiveTextColor: section.mutedColor
                    onClicked: section.attentionOnly = false
                }
                OutboxFilterSegment {
                    Layout.preferredWidth: filterGroup.width - Math.floor(filterGroup.width / 2)
                    Layout.fillHeight: true
                    objectName: "mailOutboxFilterAttention"
                    label: qsTr("Needs attention")
                    selected: section.attentionOnly
                    activeColor: section.colors["card-bg-active"]
                    activeTextColor: section.textColor
                    inactiveTextColor: section.mutedColor
                    onClicked: section.attentionOnly = true
                }
            }
        }

        // Error state: role=alert line + sm Retry (only when refresh exists).
        RowLayout {
            objectName: "mailOutboxErrorGroup"
            Layout.fillWidth: true
            visible: section.error
            spacing: 8
            Text {
                objectName: "mailOutboxErrorLine"
                text: qsTr("Could not refresh the outbox.")
                font.pixelSize: 14
                color: section.mutedColor
                Accessible.role: Accessible.AlertMessage
                Accessible.name: text
            }
            NativeButton {
                objectName: "mailOutboxErrorRetry"
                visible: section.canRetry
                colors: section.colors
                text: qsTr("Retry")
                implicitHeight: 32
                implicitWidth: Math.max(64, implicitContentWidth + 20)
                horizontalPadding: 10
                verticalPadding: 6
                font.pixelSize: 14
                onClicked: section.retryRequested()
            }
            Item { Layout.fillWidth: true }
        }

        ListView {
            id: outboxList
            objectName: "mailOutboxList"
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: section.rows.length > 0
            model: section.rows
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            delegate: OutboxRow {
                colors: section.colors
                wide: section.wide
                cardBorderColor: section.borderColor
                mail: section.mail
            }
        }

        // Empty/loading line: role=status with the sm spinner while loading.
        RowLayout {
            objectName: "mailOutboxStatusGroup"
            Layout.topMargin: 4
            spacing: 8 // status line gap-2
            visible: section.rows.length === 0 && (section.loading || !section.error)
            Canvas {
                objectName: "mailOutboxSpinner"
                visible: section.loading
                implicitWidth: 14
                implicitHeight: 14
                Accessible.ignored: true
                property color tint: section.mutedColor
                onTintChanged: requestPaint()
                onPaint: {
                    const c = getContext("2d"); c.reset(); c.lineWidth = 2;
                    c.strokeStyle = String(tint); c.globalAlpha = 0.25;
                    c.beginPath(); c.arc(7, 7, 6, 0, Math.PI * 2); c.stroke();
                    c.globalAlpha = 1; c.beginPath(); c.arc(7, 7, 6, 0, Math.PI / 2); c.stroke();
                }
                RotationAnimator on rotation {
                    from: 0; to: 360; duration: 1000; loops: Animation.Infinite
                    running: section.loading
                }
            }
            Text {
                objectName: "mailOutboxStatusLine"
                text: section.loading ? qsTr("Loading outbox…")
                    : section.attentionOnly ? qsTr("No messages need attention")
                    : qsTr("No outgoing messages")
                font.pixelSize: 14
                color: section.mutedColor
                Accessible.ignored: true
            }
            Item { Layout.fillWidth: true }
        }
    }

    // grid-cols-2 segment: min-w-0 rounded-lg px-2 py-2 text-sm; active
    // bg-card-bg-active text-text-primary, inactive text-text-secondary.
    component OutboxFilterSegment: Rectangle {
        id: segment
        required property string label
        required property bool selected
        required property color activeColor
        required property color activeTextColor
        required property color inactiveTextColor
        signal clicked()
        radius: 8
        color: segment.selected ? segment.activeColor : "transparent"
        Text {
            anchors.centerIn: parent
            text: segment.label
            font.pixelSize: 14
            color: segment.selected ? segment.activeTextColor : segment.inactiveTextColor
        }
        MouseArea {
            anchors.fill: parent
            cursorShape: Qt.PointingHandCursor
            onClicked: segment.clicked()
        }
    }

    // Row: min-h-14 px-1 py-3 border-b border-border-subtle gap-x-4; wide
    // grid [minmax(0,1.4fr)_minmax(0,0.9fr)_12rem], stacked (gap-y-2) below
    // the 46rem container width.
    component OutboxRow: Item {
        id: row
        required property var modelData
        required property var colors
        required property bool wide
        required property color cardBorderColor
        required property var mail

        readonly property string status: String(modelData.status ?? "")
        readonly property bool attention: modelData.needsAttention === true
        readonly property bool failedRow: status === "failed"
        readonly property bool hasAction: status === "retryable" || failedRow
        readonly property color textColor: colors["text-primary"]
        readonly property color mutedColor: colors["text-secondary"]

        objectName: "mailOutboxRow-" + String(modelData.uuid ?? "")
        width: parent ? parent.width : 0
        height: Math.max(56, (wide ? wideRow.implicitHeight : stackedCol.implicitHeight) + 24)

        function subjectText() {
            const uuid = String(modelData.uuid ?? "")
            // The store keeps "no subject sent" as a null variant distinct
            // from an empty subject (reference subject == null branch).
            if (modelData.subject === undefined || modelData.subject === null)
                return qsTr("Message %1").arg(uuid.slice(0, 8))
            const subject = String(modelData.subject)
            return subject === "" ? qsTr("No subject") : subject
        }
        function statusLabel() {
            switch (status) {
            case "prepared":  return qsTr("Preparing to send…")
            case "checking":  return qsTr("Checking send status…")
            case "retryable": return qsTr("The original draft is ready to retry.")
            case "queued":    return qsTr("Queued")
            case "failed":    return qsTr("Could not confirm sending")
            }
            return ""
        }
        function runAction() {
            const uuid = String(modelData.uuid ?? "")
            if (failedRow)
                mail.copyFailedOutgoingAttempt(uuid)
            else if (status === "retryable")
                mail.retryOutgoingAttempt(uuid)
        }

        // Wide shape: three-column grid via RowLayout stretches
        // (1.4fr / 0.9fr / 12rem fixed); fills wrapped in plain Items per
        // the Qt 6.10 RowLayout fill rules.
        RowLayout {
            id: wideRow
            anchors { left: parent.left; right: parent.right; top: parent.top; bottom: parent.bottom
                      leftMargin: 4; rightMargin: 4; topMargin: 12; bottomMargin: 12 } // px-1 py-3
            visible: row.wide
            spacing: 16 // gap-x-4
            Item {
                // minmax(0,1.4fr): the leftover after the fixed 12rem column
                // and the two 16 px gaps, split 1.4 : 0.9 (this Qt kit has no
                // Layout.stretch, so the fr split is computed explicitly).
                Layout.preferredWidth: Math.max(100, (row.width - 232) * 1.4 / 2.3)
                implicitHeight: subjectCol.implicitHeight
                ColumnLayout {
                    id: subjectCol
                    anchors.fill: parent
                    spacing: 2 // space-y-0.5
                    Text {
                        objectName: "mailOutboxRowSubject"
                        Layout.fillWidth: true
                        text: row.subjectText()
                        font.pixelSize: 14
                        font.weight: Font.DemiBold // font-semibold
                        wrapMode: Text.WrapAtWordBoundaryOrAnywhere // break-words
                        color: row.textColor
                    }
                    Text {
                        objectName: "mailOutboxRowWarning"
                        Layout.fillWidth: true
                        visible: row.failedRow
                        text: qsTr("Some recipients may have received this message. Sending again can create a duplicate.")
                        font.pixelSize: 14
                        wrapMode: Text.WordWrap
                        color: row.mutedColor
                    }
                }
            }
            Item {
                Layout.preferredWidth: Math.max(60, (row.width - 232) * 0.9 / 2.3)
                implicitHeight: statusRow.implicitHeight
                RowLayout {
                    id: statusRow
                    anchors.fill: parent
                    spacing: 6 // gap-1.5
                    OutboxWarningGlyph {
                        visible: row.attention
                    }
                    Text {
                        objectName: "mailOutboxRowStatus"
                        Layout.fillWidth: true
                        text: row.statusLabel()
                        font.pixelSize: 14
                        wrapMode: Text.WordWrap
                        color: row.attention ? row.textColor : row.mutedColor
                    }
                }
            }
            Item {
                Layout.preferredWidth: 192 // 12rem
                Layout.preferredHeight: 32
                Layout.alignment: Qt.AlignVCenter
                visible: row.hasAction
                NativeButton {
                    objectName: "mailOutboxRowAction"
                    anchors { right: parent.right; verticalCenter: parent.verticalCenter } // justify-self-end
                    colors: row.colors
                    text: row.failedRow ? qsTr("Create draft copy") : qsTr("Retry original send")
                    implicitHeight: 32
                    implicitWidth: Math.max(64, implicitContentWidth + 20)
                    horizontalPadding: 10
                    verticalPadding: 6
                    font.pixelSize: 14
                    onClicked: row.runAction()
                }
            }
        }

        // Stacked shape below the container width: single column gap-y-2.
        ColumnLayout {
            id: stackedCol
            anchors { left: parent.left; right: parent.right; top: parent.top; bottom: parent.bottom
                      leftMargin: 4; rightMargin: 4; topMargin: 12; bottomMargin: 12 }
            visible: !row.wide
            spacing: 8 // gap-y-2
            Text {
                objectName: "mailOutboxRowSubject"
                Layout.fillWidth: true
                text: row.subjectText()
                font.pixelSize: 14
                font.weight: Font.DemiBold
                wrapMode: Text.WrapAtWordBoundaryOrAnywhere
                color: row.textColor
            }
            Text {
                objectName: "mailOutboxRowWarning"
                Layout.fillWidth: true
                visible: row.failedRow
                text: qsTr("Some recipients may have received this message. Sending again can create a duplicate.")
                font.pixelSize: 14
                wrapMode: Text.WordWrap
                color: row.mutedColor
            }
            RowLayout {
                spacing: 6
                OutboxWarningGlyph {
                    visible: row.attention
                }
                Text {
                    objectName: "mailOutboxRowStatus"
                    Layout.fillWidth: true
                    text: row.statusLabel()
                    font.pixelSize: 14
                    wrapMode: Text.WordWrap
                    color: row.attention ? row.textColor : row.mutedColor
                }
            }
            NativeButton {
                objectName: "mailOutboxRowAction"
                visible: row.hasAction
                Layout.alignment: Qt.AlignLeft // justify-self-start
                colors: row.colors
                text: row.failedRow ? qsTr("Create draft copy") : qsTr("Retry original send")
                implicitHeight: 32
                implicitWidth: Math.max(64, implicitContentWidth + 20)
                horizontalPadding: 10
                verticalPadding: 6
                font.pixelSize: 14
                onClicked: row.runAction()
            }
        }

        // border-b border-border-subtle
        Rectangle {
            anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
            height: 1
            color: row.cardBorderColor
        }
    }

    // Warning glyph 18 text-indicator-yellow (#ffd633), attention rows only.
    component OutboxWarningGlyph: Image {
        objectName: "mailOutboxRowGlyph"
        Layout.preferredWidth: 18
        Layout.preferredHeight: 18
        source: "qrc:/workspace/icons-masked/warning.svg"
        sourceSize.width: 18
        sourceSize.height: 18
        asynchronous: false
        // The Qt 6.10 layer-effect attached object is not introspectable
        // from tests, so the tint is mirrored on a plain property the
        // window cases read back (keep both literals in sync).
        readonly property color tint: "#ffd633"
        layer.enabled: true
        layer.effect: MultiEffect {
            colorization: 1.0
            colorizationColor: "#ffd633"
        }
        Accessible.ignored: true
    }
}
