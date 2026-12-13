pragma ComponentBehavior: Bound
import QtQuick
import QtQml
import QtQuick.Controls
import QtQuick.Layouts

// Issue #215: create-poll dialog cloned from the Reference
// features/workspace-message-poll/create-poll-dialog.ui.tsx at sha
// 230e02b8b0273dee556a406746d122180a68b3e7 (docs/NATIVE_DESKTOP_POLL_CREATION.md).
Popup {
    id: dialog
    objectName: "pollCreateDialog"
    required property var colors
    required property var controller
    property int sectionCount: 1
    property bool settingsOpen: false
    property bool pending: false
    property string openedOwner: ""
    property int operationSerial: 0 // Never reset when a form closes or is reopened.
    property string operation: ""
    property bool sendFailed: false
    property bool validationFailed: false
    property bool creationUnavailable: false
    property bool multipleAnswers: false
    property bool anonymous: false
    property bool allowRevote: false
    property bool allowAddingOptions: false
    property int resultsIndex: 0
    property bool deadlineEnabled: false
    // Single deadline instant (reference PollDeadline `value: Date | null`),
    // driven by the shared NativeDateTimePicker. localeName feeds the compact
    // chip's localized rendering (reference useTranslation locale).
    property var deadlineValue: null
    property bool deadlineExpanded: false
    property string localeName: "en"
    // Validity fan-in: every mutation that can change Create's enabled state
    // bumps this counter so formValid re-evaluates deterministically.
    property int revision: 0
    // Time freshness tick: bumped once per second while a deadline is in play,
    // so deadline validity (and everything fanning into it) re-evaluates when
    // a deadline crosses into the past without any further form interaction.
    property int clockTick: 0
    readonly property int questionLimit: 20
    readonly property int answerLimit: 20
    readonly property bool formLocked: pending || sendFailed
    // Fresh (binding-cache independent) deadline check used at submission time.
    function deadlineIsFuture() {
        return deadlineValue !== null && Number(deadlineValue) > Date.now()
    }
    readonly property bool deadlineFuture: {
        revision
        clockTick
        return deadlineIsFuture()
    }
    readonly property string deadlineIso: deadlineEnabled && deadlineFuture
        ? new Date(deadlineValue).toISOString() : ""
    // Reference compact chip text (create-poll-dialog passes `compact`):
    // Intl.DateTimeFormat dateStyle medium + timeStyle short. QJSEngine Intl
    // ignores those styles, so the per-locale CLDR patterns below reproduce
    // the same rendering ("Jan 1, 2099, 10:00 AM" / "1 янв. 2099 г., 10:00").
    readonly property string deadlineLabel: deadlineValue === null ? ""
        : Qt.locale(localeName).toString(deadlineValue,
            localeName === "ru" ? "d MMM yyyy 'г.,' HH:mm" : "MMM d, yyyy, h:mm AP")
    function sectionsInOrder() {
        return questionsContainer.children.filter(function (child) {
            return child.objectName === "pollQuestionSection"
        })
    }
    readonly property bool limitExceeded: {
        revision
        if (sectionCount > questionLimit) return true
        for (const section of sectionsInOrder())
            if (section.filledOptions > answerLimit) return true
        return false
    }
    // Question/answer validity alone - every non-deadline term of formValid.
    // exordy medium on #1550 (round 7): the pending-deadline-edit bypass may
    // relax ONLY the deadline check. Invalid questions or answers keep Create
    // disabled no matter what the deadline spinner shows, because submit()
    // would reject them at its content gate - an enabled button that does
    // nothing is the dead click again.
    readonly property bool contentValid: {
        revision
        if (sectionCount <= 0 || sectionCount > questionLimit) return false
        const sections = sectionsInOrder()
        if (sections.length !== sectionCount) return false
        for (const section of sections) {
            if (!section.sectionReady) return false
            if (section.filledOptions > answerLimit) return false
        }
        return true
    }
    readonly property bool formValid:
        contentValid && !(deadlineEnabled && !deadlineFuture)
    // exordy medium on #1550 (round 6): uncommitted spinner text is the
    // deadline in intent - Create must not stay disabled behind a stored
    // instant the user is visibly replacing. submit() commits the same text
    // before re-validating, so this gate can never send an unchecked
    // instant: a rejected edit still blocks and the rejection strip names it.
    readonly property bool deadlinePendingEditOpen: {
        const picker = deadlinePickerLoader.item
        return picker !== null && deadlineEnabled && !picker.pendingEditRejected
            && picker.hasUncommittedText
    }
    readonly property string alertText: sendFailed
        ? qsTr("Could not confirm the poll was sent. Retry to safely send the same poll.")
        : validationFailed
            ? qsTr("The poll was rejected. Check its questions and settings, then try again.")
            : creationUnavailable ? qsTr("Poll creation is not enabled on this server.") : ""
    function openForCreate() {
        resetAll()
        openedOwner = controller.pollCreationOwnerKey
        open()
    }
    function resetAll() {
        // Surviving section delegates hold typed drafts in their own state; a
        // count reset alone leaves the previous text visible on reopen.
        for (const section of sectionsInOrder()) section.clearDraft()
        sectionCount = 1
        settingsOpen = false
        pending = false
        operation = ""
        openedOwner = ""
        sendFailed = false
        validationFailed = false
        creationUnavailable = false
        multipleAnswers = false
        anonymous = false
        allowRevote = false
        allowAddingOptions = false
        resultsIndex = 0
        deadlineEnabled = false
        deadlineValue = null
        deadlineExpanded = false
        revision++
    }
    function addQuestion() {
        if (sectionCount >= questionLimit) return
        sectionCount++
        revision++
    }
    function removeSection(index) {
        // Reference removes one question row; the survivors shift up.
        const sections = sectionsInOrder()
        for (let walk = index; walk + 1 < sectionCount; ++walk) {
            const from = sections[walk + 1]
            const to = sections[walk]
            if (from && to) to.restore(from.snapshot())
        }
        sectionCount--
        revision++
    }
    function moveSection(index, offset) {
        const target = index + offset
        if (target < 0 || target >= sectionCount) return
        const sections = sectionsInOrder()
        const left = sections[index]
        const right = sections[target]
        if (!left || !right) return
        const carry = left.snapshot()
        left.restore(right.snapshot())
        right.restore(carry)
        revision++
    }
    function submit() {
        if (pending || creationUnavailable) return
        // Commit any uncommitted time-field text BEFORE validating: an
        // activation that never moves scene focus must not check the stored
        // instant the user has already replaced (see NativeDateTimePicker
        // .commitPendingEdits). The write-back is synchronous, so the check
        // and the payload below read the same committed instant. Round 6
        // (exordy medium): the commit also runs BEFORE the formValid gate -
        // Create may be enabled by deadlinePendingEditOpen alone, and a
        // submit that checked the stale stored instant first would reject
        // the very pending text the enable gate accounted for.
        // A rejected text edit - DST-skipped wall time, out-of-range value -
        // must stop the submission outright instead of silently posting the
        // previous deadline the user was replacing (#1550 review, exordy
        // medium). The picker latch also catches rejections that already
        // fired on the focus-loss commit before submit() ran. The block is
        // never silent: the pollDeadlineRejectedLabel notice explains it and
        // pollDeadlineKeepButton is the explicit accept-the-restored-deadline
        // gesture (round 4: a blocked Create without an explanation is the
        // dead-click half of the same finding).
        if (deadlinePickerLoader.item) {
            if (!deadlinePickerLoader.item.commitPendingEdits()
                    || deadlinePickerLoader.item.pendingEditRejected)
                return
        }
        if (!formValid) return
        // Revalidate the deadline at send time: one that expired while the
        // dialog sat open must block with the inline error rather than being
        // silently dropped from the payload (revision++ refreshes the label).
        if (deadlineEnabled && !deadlineIsFuture()) {
            revision++
            return
        }
        validationFailed = false
        sendFailed = false
        const rows = []
        const sections = sectionsInOrder()
        if (sections.length !== sectionCount) return
        for (const section of sections) {
            rows.push({text: section.questionText.trim(), options: section.answerRows()})
        }
        operation = String(++operationSerial)
        pending = true
        revision++
        controller.sendPoll(rows, multipleAnswers, anonymous, allowRevote,
            resultsIndex === 1 ? "always" : "after_vote", allowAddingOptions,
            deadlineEnabled && deadlineFuture ? deadlineIso : "", operation)
    }
    Connections {
        target: dialog.controller
        function onStateChanged() {
            if (dialog.visible && dialog.openedOwner !== dialog.controller.pollCreationOwnerKey) {
                dialog.pending = false
                dialog.close()
            }
        }
        function onPollCreationFinished(operation, detail) {
            if (!dialog.visible || !dialog.pending || operation !== dialog.operation) return
            dialog.pending = false
            if (detail.length === 0) {
                dialog.close()
                return
            }
            if (detail === "http-409")
                dialog.creationUnavailable = true
            else if (detail === "http-400" || detail === "http-422")
                dialog.validationFailed = true
            else
                dialog.sendFailed = true
            dialog.revision++
        }
    }

    Timer {
        interval: 1000
        repeat: true
        running: dialog.visible && dialog.deadlineEnabled
        onTriggered: dialog.clockTick++
    }
    width: Math.min(600, parent && parent.width > 0 ? parent.width - 48 : 600)
    // Bug #667: open centered like the other dialogs (cf. NativePollManagementDialog).
    anchors.centerIn: parent
    readonly property int formBudget: parent && parent.height > 0 ? parent.height - 48 : 760
    modal: true
    Overlay.modal: Rectangle { color: "#80000000" }
    // A pending create is an uncertain send: dismissing it would strand the
    // attempt, so close gestures are disabled while the request is in flight.
    closePolicy: dialog.pending
        ? Popup.NoAutoClose
        : Popup.CloseOnEscape | Popup.CloseOnPressOutside
    onClosed: dialog.resetAll()
    background: Rectangle {
        radius: 10
        color: dialog.colors["bg-elevated"]
        border.color: dialog.colors["border-subtle"]
    }
    padding: 24
    topPadding: 24
    bottomPadding: 0
    contentItem: ColumnLayout {
        spacing: 0
        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: 26
            spacing: 12
            Text {
                objectName: "pollFormTitle"
                Layout.fillWidth: true
                text: qsTr("Create poll")
                textFormat: Text.PlainText
                color: dialog.colors["text-primary"]
                font.pixelSize: 16
                font.weight: Font.DemiBold
                elide: Text.ElideRight
            }
        }
        Item { Layout.preferredHeight: 4 }
        Text {
            objectName: "pollFormAlert"
            Layout.fillWidth: true
            visible: dialog.alertText.length > 0
            text: dialog.alertText
            textFormat: Text.PlainText
            wrapMode: Text.WordWrap
            color: dialog.colors["danger"]
            font.pixelSize: 13
        }
        Item { Layout.preferredHeight: 8 }
        Flickable {
            objectName: "pollFormFlickable"
            Layout.fillWidth: true
            Layout.preferredHeight: Math.max(200,
                Math.min(formBody.implicitHeight, dialog.formBudget - 170))
            boundsBehavior: Flickable.StopAtBounds
            clip: true
            contentHeight: formBody.implicitHeight
            ColumnLayout {
                id: formBody
                width: parent.width
                spacing: 12
                enabled: !dialog.formLocked
                Text {
                    text: qsTr("The default server limit is 20 questions and 20 answers per question.")
                    textFormat: Text.PlainText
                    color: dialog.colors["text-secondary"]
                    font.pixelSize: 12
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                }
                Text {
                    objectName: "pollLimitErrorLabel"
                    visible: dialog.limitExceeded
                    text: qsTr("Polls allow at most 20 questions and 20 answers per question. Remove some before sending.")
                    textFormat: Text.PlainText
                    color: dialog.colors["danger"]
                    font.pixelSize: 12
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                }
                ColumnLayout {
                    id: questionsContainer
                    objectName: "pollQuestionsContainer"
                    Layout.fillWidth: true
                    spacing: 12
                }
                Instantiator {
                    id: questionRepeater
                    objectName: "pollQuestionRepeater"
                    model: dialog.sectionCount
                    delegate: PollQuestionSection {
                        required property int index
                        objectName: "pollQuestionSection"
                        Layout.fillWidth: true
                        sectionIndex: index
                        sectionTotal: questionRepeater.count
                        dialogRef: dialog
                        Component.onCompleted: parent = questionsContainer
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 16
                    NativeButton {
                        objectName: "pollAddQuestionButton"
                        colors: dialog.colors
                        text: "\uFF0B " + qsTr("Add question")
                        enabled: dialog.sectionCount < dialog.questionLimit
                        onClicked: dialog.addQuestion()
                    }
                    Item { Layout.fillWidth: true }
                    NativeButton {
                        objectName: "pollSettingsButton"
                        colors: dialog.colors
                        text: qsTr("Poll settings") + (dialog.settingsOpen ? " \u2303" : " \u203A")
                        onClicked: dialog.settingsOpen = !dialog.settingsOpen
                    }
                }
                ColumnLayout {
                    visible: dialog.settingsOpen
                    spacing: 12
                    Layout.fillWidth: true
                    Rectangle {
                        Layout.fillWidth: true
                        height: 1
                        color: dialog.colors["border-subtle"]
                    }
                    PollToggle {
                        colors: dialog.colors
                        label: qsTr("Multiple answers")
                        hint: qsTr("Participants can select more than one answer for each question")
                        checked: dialog.multipleAnswers
                        trackName: "pollMultipleToggle"
                        knobName: "pollMultipleKnob"
                        onToggled: dialog.multipleAnswers = !dialog.multipleAnswers
                    }
                    PollToggle {
                        colors: dialog.colors
                        label: qsTr("Anonymous poll")
                        hint: qsTr("Hide voters")
                        checked: dialog.anonymous
                        objectName: "pollAnonymousToggle"
                        onToggled: dialog.anonymous = !dialog.anonymous
                    }
                    PollToggle {
                        colors: dialog.colors
                        label: qsTr("Allow revoting")
                        hint: qsTr("Votes can be changed or withdrawn")
                        checked: dialog.allowRevote
                        objectName: "pollRevoteToggle"
                        onToggled: dialog.allowRevote = !dialog.allowRevote
                    }
                    PollToggle {
                        colors: dialog.colors
                        label: qsTr("Allow adding options")
                        hint: qsTr("Participants can add answer options")
                        checked: dialog.allowAddingOptions
                        objectName: "pollAddOptionsToggle"
                        onToggled: dialog.allowAddingOptions = !dialog.allowAddingOptions
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12
                        Text {
                            text: qsTr("Results")
                            textFormat: Text.PlainText
                            color: dialog.colors["text-primary"]
                            font.pixelSize: 14
                            font.weight: Font.DemiBold
                        }
                        Item { Layout.fillWidth: true }
                        NativeComboBox {
                            objectName: "pollResultsCombo"
                            colors: dialog.colors
                            Layout.preferredWidth: 220
                            model: [qsTr("After voting"), qsTr("Always")]
                            currentIndex: dialog.resultsIndex
                            onActivated: dialog.resultsIndex = currentIndex
                        }
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 8
                        Text {
                            text: qsTr("Poll closing date")
                            textFormat: Text.PlainText
                            color: dialog.colors["text-primary"]
                            font.pixelSize: 14
                            font.weight: Font.DemiBold
                        }
                        // Reference compact variant: a set deadline shows on a
                        // compact chip whose click toggles the picker surface
                        // (poll-form-controls.ui.tsx:69-95).
                        NativeButton {
                            objectName: "pollDeadlineChip"
                            colors: dialog.colors
                            visible: dialog.deadlineEnabled && dialog.deadlineValue !== null
                            text: dialog.deadlineLabel
                            onClicked: {
                                dialog.deadlineExpanded = !dialog.deadlineExpanded
                                dialog.revision++
                            }
                        }
                        NativeButton {
                            objectName: "pollDeadlineAction"
                            colors: dialog.colors
                            text: dialog.deadlineEnabled ? qsTr("Remove deadline") : qsTr("Set a deadline")
                            onClicked: {
                                dialog.deadlineEnabled = !dialog.deadlineEnabled
                                // Reference: setExpanded(!enabled) - a fresh
                                // deadline starts expanded, removing collapses.
                                dialog.deadlineExpanded = dialog.deadlineEnabled
                                if (!dialog.deadlineEnabled)
                                    dialog.deadlineValue = null
                                dialog.revision++
                            }
                        }
                        // Reference condition (compact): enabled &&
                        // (expanded || no value yet). The Loader keeps the
                        // picker unincubated until the deadline is armed:
                        // Qt 6.10 never lays out Repeater delegates that
                        // incubated while an ancestor was hidden, so a plain
                        // visible:false picker would ship a zero-sized day
                        // grid. Deactivating on remove also resets the value.
                        Loader {
                            id: deadlinePickerLoader
                            visible: dialog.deadlineEnabled
                                && (dialog.deadlineExpanded || dialog.deadlineValue === null)
                            active: dialog.deadlineEnabled
                            sourceComponent: Component {
                                NativeDateTimePicker {
                                    objectName: "pollDeadlinePicker"
                                    colors: dialog.colors
                                    localeName: dialog.localeName
                                    accessibleNameOverride: qsTr("Poll closing date")
                                    value: dialog.deadlineValue
                                    onValueChanged: {
                                        // Date values compare by reference with
                                        // !==, so two equal instants echo; compare
                                        // the instants to break the write-back loop.
                                        if (dialog.deadlineValue === null
                                                ? value !== null
                                                : Number(value) !== Number(dialog.deadlineValue))
                                            dialog.deadlineValue = value
                                        dialog.revision++
                                    }
                                }
                            }
                        }
                        Text {
                            objectName: "pollDeadlineInvalidLabel"
                            visible: dialog.deadlineEnabled && !dialog.deadlineFuture
                            text: qsTr("Choose a future date")
                            textFormat: Text.PlainText
                            color: dialog.colors["danger"]
                            font.pixelSize: 12
                        }
                        // exordy medium on #1550 (round 4): Create on a
                        // rejected pending edit must not be a silent no-op.
                        // The block itself stays (sending the retained
                        // instant under a user who just tried to replace it
                        // was the round 3 finding), but the notice names the
                        // rejection and the button is the explicit way to
                        // ACCEPT the restored deadline. Choosing another
                        // time is the other way out: any accepted edit
                        // releases the picker latch. Round 5: both controls
                        // moved to the always-visible strip above the footer -
                        // the block is a dialog-level state, so its
                        // explanation and recovery gesture must not hide when
                        // the collapsible Poll settings section closes.
                    }
                }
            }
        }
        // Always-visible rejection strip (round 5, exordy medium #1550): the
        // Create block is at dialog level while the picker lives inside the
        // collapsible section; a hidden reason is a silent dead click again.
        RowLayout {
            objectName: "pollDeadlineRejectedRow"
            Layout.fillWidth: true
            Layout.topMargin: 8
            spacing: 12
            visible: deadlinePickerLoader.item !== null
                     && deadlinePickerLoader.item.pendingEditRejected
            Text {
                objectName: "pollDeadlineRejectedLabel"
                Layout.fillWidth: true
                text: qsTr("Entered time is invalid - the previous deadline is kept.")
                textFormat: Text.PlainText
                color: dialog.colors["danger"]
                font.pixelSize: 12
                wrapMode: Text.WordWrap
            }
            NativeButton {
                objectName: "pollDeadlineKeepButton"
                colors: dialog.colors
                text: qsTr("Keep previous deadline")
                onClicked: {
                    deadlinePickerLoader.item.pendingEditRejected = false
                    dialog.revision++
                }
            }
        }
        Item { Layout.preferredHeight: 16 }
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 72
            color: dialog.colors["bg-elevated"]
            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                height: 1
                color: dialog.colors["border-subtle"]
            }
            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 0
                anchors.rightMargin: 0
                spacing: 8
                Item { Layout.fillWidth: true }
                NativeButton {
                    objectName: "pollCancelButton"
                    colors: dialog.colors
                    text: qsTr("Cancel")
                    // A pending create is an uncertain send: cancelling it
                    // would strand the attempt (and let a late result land on
                    // a reopened dialog), so the close gesture is locked too.
                    enabled: !dialog.pending
                    onClicked: dialog.close()
                }
                NativeButton {
                    objectName: "pollCreateButton"
                    colors: dialog.colors
                    text: qsTr("Create")
                    primary: true
                    enabled: (dialog.formValid
                              || (dialog.contentValid
                                  && dialog.deadlinePendingEditOpen))
                        && !dialog.pending && !dialog.creationUnavailable
                    onClicked: dialog.submit()
                }
            }
        }
    }

    // Reference PollToggle (poll-form-controls.ui.tsx): 30x18 rounded track
    // (border-subtle / accent) with a 14px white knob inset 2px, shifted 12px
    // when checked; clicking the visible label toggles the switch.
    component PollToggle: RowLayout {
        id: toggle
        required property var colors
        required property string label
        required property string hint
        property bool checked: false
        property string trackName: ""
        property string knobName: ""
        signal toggled()
        spacing: 16
        Layout.fillWidth: true
        Item {
            Layout.fillWidth: true
            implicitHeight: toggleLabel.implicitHeight
            ColumnLayout {
                id: toggleLabel
                anchors.left: parent.left
                anchors.right: parent.right
                spacing: 2
                Text {
                    text: toggle.label
                    textFormat: Text.PlainText
                    color: toggle.colors["text-primary"]
                    font.pixelSize: 14
                    font.weight: Font.DemiBold
                }
                Text {
                    text: toggle.hint
                    textFormat: Text.PlainText
                    color: toggle.colors["text-secondary"]
                    font.pixelSize: 12
                    wrapMode: Text.WordWrap
                }
            }
            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.PointingHandCursor
                onClicked: toggle.toggled()
            }
        }
        Item {
            Layout.alignment: Qt.AlignTop
            Layout.topMargin: 4
            Layout.preferredWidth: 30
            Layout.preferredHeight: 18
            Rectangle {
                objectName: toggle.trackName
                anchors.fill: parent
                radius: 9
                color: toggle.checked ? toggle.colors["accent"] : toggle.colors["border-subtle"]
            }
            Rectangle {
                objectName: toggle.knobName
                width: 14
                height: 14
                radius: 7
                color: "#ffffff"
                x: 2 + (toggle.checked ? 12 : 0)
                y: 2
            }
            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.PointingHandCursor
                onClicked: toggle.toggled()
            }
        }
    }

    // Reference QuestionEditor/OptionEditor rules: question max 1000, answer
    // max 200, a trailing empty answer row is auto-appended whenever every row
    // is filled, and move/remove affordances appear for non-empty rows only.
    component PollQuestionSection: ColumnLayout {
        id: section
        required property int sectionIndex
        required property int sectionTotal
        required property var dialogRef
        property string questionText: ""
        property int optionsVersion: 0
        readonly property int filledOptions: {
            optionsVersion
            let count = 0
            for (let walk = 0; walk < optionModel.count; ++walk)
                if (optionModel.get(walk).text.trim().length > 0) count++
            return count
        }
        readonly property bool sectionReady: questionText.trim().length > 0 && filledOptions >= 2
        spacing: 8
        function rowsArray() {
            const rows = []
            for (let walk = 0; walk < optionModel.count; ++walk)
                rows.push({text: optionModel.get(walk).text, correct: optionModel.get(walk).correct})
            return rows
        }
        function answerRows() {
            const rows = []
            for (let walk = 0; walk < optionModel.count; ++walk) {
                const row = optionModel.get(walk)
                if (row.text.trim().length > 0)
                    rows.push({text: row.text.trim(), correct: row.correct})
            }
            return rows
        }
        function rebuild(rows) {
            optionModel.clear()
            for (const row of rows) optionModel.append(row)
            section.optionsVersion++
            dialogRef.revision++
        }
        function ensureTrailingEmpty() {
            let allFilled = optionModel.count > 0
            for (let walk = 0; walk < optionModel.count; ++walk)
                if (optionModel.get(walk).text.trim().length === 0) allFilled = false
            if (allFilled) {
                optionModel.append({text: "", correct: false})
                section.optionsVersion++
            }
            dialogRef.revision++
        }
        function moveRow(index, target) {
            if (target < 0 || target >= optionModel.count) return
            const rows = section.rowsArray()
            const carry = rows[index]
            rows.splice(index, 1)
            rows.splice(target, 0, carry)
            section.rebuild(rows)
        }
        function removeRow(index) {
            const rows = section.rowsArray()
            rows.splice(index, 1)
            let allFilled = rows.length > 0
            for (const row of rows)
                if (row.text.trim().length === 0) allFilled = false
            if (allFilled) rows.push({text: "", correct: false})
            section.rebuild(rows)
        }
        function clearDraft() {
            section.questionText = ""
            questionField.text = ""
            section.rebuild([{text: "", correct: false}])
        }
        function snapshot() {
            return {text: section.questionText, rows: section.rowsArray()}
        }
        function restore(state) {
            section.questionText = state.text
            questionField.text = state.text
            section.rebuild(state.rows)
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Text {
                text: qsTr("Question") + " " + (sectionIndex + 1)
                textFormat: Text.PlainText
                color: dialogRef.colors["text-muted"]
                font.pixelSize: 12
                font.weight: Font.DemiBold
            }
            Item { Layout.fillWidth: true }
            Row {
                spacing: 4
                visible: sectionTotal > 1
                NativeButton {
                    objectName: "pollQuestionUpButton"
                    colors: dialogRef.colors
                    text: "\u2191"
                    implicitWidth: 32
                    enabled: sectionIndex > 0
                    onClicked: dialogRef.moveSection(sectionIndex, -1)
                }
                NativeButton {
                    objectName: "pollQuestionDownButton"
                    colors: dialogRef.colors
                    text: "\u2193"
                    implicitWidth: 32
                    enabled: sectionIndex < sectionTotal - 1
                    onClicked: dialogRef.moveSection(sectionIndex, 1)
                }
                NativeButton {
                    objectName: "pollQuestionRemoveButton"
                    colors: dialogRef.colors
                    text: "\u00D7"
                    implicitWidth: 32
                    onClicked: dialogRef.removeSection(sectionIndex)
                }
            }
        }
        ColumnLayout {
            spacing: 4
            Layout.fillWidth: true
            Text {
                text: qsTr("Question")
                textFormat: Text.PlainText
                color: dialogRef.colors["text-primary"]
                font.pixelSize: 14
                font.weight: Font.DemiBold
            }
            TextField {
                id: questionField
                objectName: "pollQuestionField"
                Layout.fillWidth: true
                placeholderText: qsTr("Enter a question")
                Component.onCompleted: text = section.questionText
                onTextChanged: {
                    if (text.length > 1000) { text = text.slice(0, 1000); return }
                    section.questionText = text
                    dialogRef.revision++
                }
            }
        }
        ColumnLayout {
            spacing: 2
            Text {
                text: qsTr("Answer options")
                textFormat: Text.PlainText
                color: dialogRef.colors["text-primary"]
                font.pixelSize: 14
                font.weight: Font.DemiBold
            }
            Text {
                text: qsTr("Mark correct answers if needed")
                textFormat: Text.PlainText
                color: dialogRef.colors["text-secondary"]
                font.pixelSize: 12
            }
        }
        ColumnLayout {
            id: optionsContainer
            Layout.fillWidth: true
            spacing: 2
        }
        Instantiator {
            id: optionRepeater
            model: optionModel
            delegate: RowLayout {
                required property int index
                objectName: "pollAnswerRow"
                spacing: 6
                Layout.fillWidth: true
                Component.onCompleted: parent = optionsContainer
                TextField {
                    id: answerInput
                    objectName: "pollAnswerField"
                    Layout.fillWidth: true
                    placeholderText: qsTr("Add an answer\u2026")
                    Component.onCompleted: text = optionModel.get(index).text
                    onTextChanged: {
                        if (text.length > 200) { text = text.slice(0, 200); return }
                        optionModel.set(index, {text: text, correct: optionModel.get(index).correct})
                        section.optionsVersion++
                        section.ensureTrailingEmpty()
                    }
                }
                CheckBox {
                    objectName: "pollAnswerCorrectCheck"
                    visible: answerInput.text.trim().length > 0
                    checked: section.optionsVersion, !!optionModel.get(index) && optionModel.get(index).correct
                    Accessible.name: qsTr("Mark as correct")
                    onToggled: {
                        optionModel.set(index, {text: answerInput.text, correct: checked})
                        section.optionsVersion++
                    }
                }
                Row {
                    spacing: 4
                    visible: answerInput.text.trim().length > 0
                    NativeButton {
                        objectName: "pollAnswerUpButton"
                        colors: dialogRef.colors
                        text: "\u2191"
                        implicitWidth: 32
                        enabled: index > 0
                        onClicked: section.moveRow(index, index - 1)
                    }
                    NativeButton {
                        objectName: "pollAnswerDownButton"
                        colors: dialogRef.colors
                        text: "\u2193"
                        implicitWidth: 32
                        enabled: index < optionModel.count - 1
                        onClicked: section.moveRow(index, index + 1)
                    }
                    NativeButton {
                        objectName: "pollAnswerRemoveButton"
                        colors: dialogRef.colors
                        text: "\u00D7"
                        implicitWidth: 32
                        onClicked: section.removeRow(index)
                    }
                }
            }
        }
        ListModel {
            id: optionModel
            Component.onCompleted: append({text: "", correct: false})
        }
        Rectangle {
            Layout.fillWidth: true
            height: 1
            color: dialogRef.colors["border-subtle"]
        }
    }
}
