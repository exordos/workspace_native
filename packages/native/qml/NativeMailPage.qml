pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Rectangle {
    id: page
    objectName: "mailPage"
    implicitWidth: 900
    implicitHeight: 700
    color: colors["bg"]

    required property var colors
    required property var mail
    property var accountCatalog: []
    // #1226: account catalog load state (reference mail-sidebar.ui.tsx:607-623
    // at ad280b0): the sidebar renders a centered state column while the
    // catalog has no accounts yet or failed to load, and a Retry that asks
    // Main.qml to re-open (re-fetch) NativeExternalAccounts.
    property bool accountCatalogLoading: false
    property bool accountCatalogFailed: false
    signal retryAccountCatalog()
    readonly property int imapAccountCount:
        accountCatalog.filter(row => row.provider === "imap_smtp").length
    readonly property bool sidebarStateVisible: accountCatalogFailed || imapAccountCount === 0
    property var composeDraft: null
    property bool selecting: false
    property bool unreadOnly: false
    readonly property string folderId: mail?.folderId ?? ""
    readonly property var folders: mail?.folders ?? []
    // #1224: the reference CONNECTION_STATUS map (mailbox-props.hook.ts:23-28
    // at ad280b0) turns the server statuses new/syncing into "connecting" and
    // "error" into "error"; active and unknown statuses render no line at all.
    function accountConnectionStatus(status) {
        if (status === "new" || status === "syncing")
            return "connecting";
        if (status === "error")
            return "error";
        return "";
    }
    readonly property var folderGroups: {
        const catalog = new Map(accountCatalog.filter(row => row.provider === "imap_smtp").map(row => [row.id, row]));
        const groups = new Map();
        for (const folder of folders) {
            const account = folder.account || "";
            if (!groups.has(account)) {
                const info = catalog.get(account);
                groups.set(account, {
                    account,
                    title: info?.displayName ?? "",
                    avatarTone: info?.avatarTone ?? "",
                    connectionStatus: page.accountConnectionStatus(info?.status),
                    connectionError: info?.safeError ?? "",
                    folders: [],
                    unread: 0
                });
            }
            const group = groups.get(account);
            group.folders.push(folder);
            group.unread += folder.unread;
        }
        // #1224 fix round (exordy finding 1): the reference sidebar lists
        // ACCOUNTS (mail-sidebar.ui.tsx:625 accounts.map at ad280b0), so an
        // imap_smtp catalog account that has no folders yet still owns a
        // group header and, for new/syncing/error statuses, its status line.
        for (const [account, info] of catalog) {
            if (!groups.has(account)) {
                groups.set(account, {
                    account,
                    title: info?.displayName ?? "",
                    avatarTone: info?.avatarTone ?? "",
                    connectionStatus: page.accountConnectionStatus(info?.status),
                    connectionError: info?.safeError ?? "",
                    folders: [],
                    unread: 0
                });
            }
        }
        return Array.from(groups.values());
    }
    // Reference: each AccountGroup seeds its disclosure once at mount from
    // the active account (else the first group) and never re-initialises on
    // selection changes (mail-sidebar.ui.tsx:629-632 at ad280b0).
    property var groupExpanded: ({})
    readonly property string activeMailAccount: {
        const selected = folders.find(row => row.id === folderId);
        if (selected && selected.account)
            return selected.account;
        const groups = folderGroups;
        return groups.length > 0 ? groups[0].account : "";
    }
    function seedGroupExpansion() {
        const active = activeMailAccount;
        const next = Object.assign({}, groupExpanded);
        let first = true;
        for (const group of folderGroups) {
            if (!(group.account in next))
                next[group.account] = active.length === 0 ? first : group.account === active;
            first = false;
        }
        groupExpanded = next;
    }
    Component.onCompleted: seedGroupExpansion()
    onFolderGroupsChanged: seedGroupExpansion()
    readonly property var selectedFolder: folders.find(row => row.id === folderId) ?? null
    // #1219: the reference grid column clamp uses `20vw`, the whole window
    // viewport (workspace_ui ad280b0 pages/mail-workspace.css:4), so the
    // folder column tracks the window width rather than the page width.
    readonly property real viewportWidth: Window.window ? Window.window.width : width
    readonly property var selectedMessage: (mail?.messages ?? []).find(row => row.uuid === mail.selectedMessageUuid) ?? null
    readonly property bool reading: !!selectedMessage && !selecting && mail.state !== "error"
    readonly property color borderColor: colors["border-subtle"]
    readonly property color textColor: colors["text-primary"]
    readonly property color mutedColor: colors["text-secondary"]
    readonly property color iconBaseColor: colors["icon-base"]
    readonly property color dangerColor: colors["danger"]
    readonly property string sampleNotice: !mail?.sampleFolders ? ""
        : mail.sampleMessages ? qsTr("Sample mailbox. These messages and unread counts are examples.")
        : qsTr("Sample folders. The unread counts are examples.")
    readonly property var displayedMessages: {
        const rows = mail?.messages ?? [];
        const query = searchField.text.trim().toLocaleLowerCase();
        if (!unreadOnly && !query)
            return rows;
        return rows.filter(row => (!unreadOnly || row.unread) && (!query || [row.sender, row.subject, row.snippet].some(field => (field ?? "").toLocaleLowerCase().includes(query))));
    }

    function folderIcon(row) {
        switch (row.kind || row.id) {
        case "inbox":
            return "mail.svg";
        case "starred":
            return "star.svg";
        case "sent":
            return "send.svg";
        case "drafts":
            return "pen.svg";
        case "archive":
            return "archive.svg";
        case "spam":
            return "warning.svg";
        case "trash":
            return "delete.svg";
        default:
            return "folder.svg";
        }
    }

    // Reference folderIconSizes (mail-sidebar.ui.tsx:95): the starred and
    // trash glyphs are smaller than the Icon default of 20.
    function folderGlyphSize(row) {
        switch (row.kind || row.id) {
        case "starred":
            return 24;
        case "trash":
            return 18;
        default:
            return 20;
        }
    }

    function dayGroup(sentAt) {
        if (!sentAt || Number.isNaN(sentAt.getTime()))
            return "";
        const now = new Date();
        const today = Date.UTC(now.getFullYear(), now.getMonth(), now.getDate());
        const day = Date.UTC(sentAt.getFullYear(), sentAt.getMonth(), sentAt.getDate());
        const daysAgo = (today - day) / 86400000;
        if (daysAgo === 0)
            return qsTr("Today");
        if (daysAgo === 1)
            return qsTr("Yesterday");
        if (daysAgo > 1 && daysAgo < 7)
            return qsTr("This week");
        return Qt.formatDate(sentAt, "MMMM yyyy");
    }

    function resetSelection() {
        if (page.mail && page.selecting)
            page.mail.selectMessage("");
    }

    onDisplayedMessagesChanged: {
        if (selecting && mail?.state === "ready" && mail.selectedMessageUuid
                && !displayedMessages.some(row => row.uuid === mail.selectedMessageUuid))
            resetSelection();
    }

    onFolderIdChanged: {
        selecting = false;
        unreadOnly = false;
        searchField.clear();
        if (threadScroll.contentItem)
            threadScroll.contentItem.contentY = 0;
    }

    function backToMessages() {
        const uuid = page.mail.selectedMessageUuid;
        page.mail.selectMessage("");
        const index = page.displayedMessages.findIndex(row => row.uuid === uuid);
        const row = messageList.itemAt(index);
        if (row)
            row.messageButton.forceActiveFocus();
        else
            searchField.forceActiveFocus();
    }

    Keys.onEscapePressed: event => {
        if (page.reading || page.selecting) {
            page.backToMessages();
            page.selecting = false;
            event.accepted = true;
        }
    }

    Loader {
        id: composeLoader
        active: false
        sourceComponent: NativeMailComposeDialog {
            colors: page.colors
            mail: page.mail
            draftUuid: page.composeDraft ? page.composeDraft.uuid : ""
            initialRecipients: page.composeDraft ? (page.composeDraft.recipients ?? []).join(", ") : ""
            initialSubject: page.composeDraft ? page.composeDraft.subject ?? "" : ""
            initialBody: page.composeDraft ? page.composeDraft.body ?? "" : ""
            onClosed: composeLoader.active = false
        }
        onLoaded: item.open()
    }
    onVisibleChanged: if (!visible && composeLoader.item)
        composeLoader.item.close()
    Connections {
        target: page.mail
        function onOwnerRetired() {
            if (composeLoader.item)
                composeLoader.item.close();
            composeLoader.active = false;
            page.selecting = false;
            page.groupExpanded = ({});
            page.seedGroupExpansion();
        }
    }

    RowLayout {
        objectName: "mailColumnsRow"
        anchors.fill: parent
        anchors.topMargin: 4 // workspace padding-top (mail-workspace.css:7)
        spacing: 0

        Rectangle {
            objectName: "mailFolderColumn"
            Layout.preferredWidth: Math.max(180, Math.min(317, Math.round(page.viewportWidth * 0.20)))
            Layout.fillHeight: true
            color: page.colors["sidebar-bg"]
            radius: 8

            ColumnLayout {
                anchors.fill: parent
                anchors.topMargin: 20
                anchors.bottomMargin: 8
                anchors.leftMargin: 8
                anchors.rightMargin: 8
                spacing: 12

                NativeButton {
                    id: composeButton
                    objectName: "mailComposeButton"
                    Layout.fillWidth: true
                    Layout.bottomMargin: 8
                    text: qsTr("New message")
                    colors: page.colors
                    primary: true
                    background: Rectangle {
                        radius: 8
                        color: page.colors.accent
                        opacity: composeButton.down ? 0.8 : 1
                        border.width: composeButton.visualFocus ? 2 : 0
                        border.color: page.colors["on-accent"]
                    }
                    contentItem: RowLayout {
                        spacing: 8
                        Item {
                            Layout.fillWidth: true
                        }
                        Glyph {
                            objectName: "mailComposeGlyph"
                            source: "qrc:/workspace/icons/plus.svg"
                            tint: page.colors["on-accent"]
                            Layout.preferredWidth: 14
                            Layout.preferredHeight: 14
                        }
                        Text {
                            text: composeButton.text
                            color: page.colors["on-accent"]
                            font.pixelSize: 14
                        }
                        Item {
                            Layout.fillWidth: true
                        }
                    }
                    onClicked: {
                        page.composeDraft = null;
                        composeLoader.active = true;
                    }
                }

                ScrollView {
                    id: folderScroll
                    objectName: "mailFolderScroll"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    contentWidth: availableWidth
                    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                    clip: true

                    Column {
                        objectName: "mailFolderGroups"
                        width: folderScroll.availableWidth
                        spacing: 20
                        bottomPadding: 16
                        Column {
                            // #1226 reference state block: centered column,
                            // gap-2 + p-3, text-sm text-text-secondary; spinner
                            // only while loading without error (mail-sidebar.
                            // ui.tsx:607-623 at ad280b0). The reference
                            // `grid justify-items-center` centers every child.
                            // Qt 6.10 layout engines never lay out children
                            // incubated while an ancestor is hidden (this
                            // block spawns hidden and flips visible), so the
                            // centering must not rely on a ColumnLayout:
                            // every row is a full-width wrapper Item and the
                            // content is centered with plain anchors.
                            objectName: "mailSidebarState"
                            width: parent ? parent.width : 0
                            spacing: 8 // grid gap-2
                            topPadding: 12 // p-3
                            bottomPadding: 12
                            leftPadding: 12
                            rightPadding: 12
                            visible: page.sidebarStateVisible
                            Item {
                                width: parent ? parent.width - 24 : 0
                                height: 24
                                visible: page.accountCatalogLoading && !page.accountCatalogFailed
                                BusyIndicator {
                                    objectName: "mailSidebarSpinner"
                                    width: 24
                                    height: 24
                                    anchors.centerIn: parent
                                    visible: page.accountCatalogLoading && !page.accountCatalogFailed
                                    running: visible
                                }
                            }
                            Text {
                                objectName: "mailSidebarStateText"
                                width: parent ? parent.width - 24 : 0
                                horizontalAlignment: Text.AlignHCenter
                                wrapMode: Text.Wrap
                                font.pixelSize: 14
                                color: page.mutedColor
                                text: page.accountCatalogFailed
                                    ? qsTr("Could not load mailboxes.")
                                    : (page.accountCatalogLoading
                                       ? qsTr("Loading mailboxes…")
                                       : qsTr("No mailboxes connected"))
                            }
                            Item {
                                width: parent ? parent.width - 24 : 0
                                height: failedRetryButton.implicitHeight
                                visible: page.accountCatalogFailed
                                Button {
                                    id: failedRetryButton
                                    objectName: "mailSidebarRetry"
                                    visible: page.accountCatalogFailed
                                    text: qsTr("Retry")
                                    anchors.horizontalCenter: parent.horizontalCenter
                                    onClicked: page.retryAccountCatalog()
                                }
                            }
                        }
                        Repeater {
                            model: page.folderGroups.length
                            delegate: Column {
                                id: mailbox
                                required property int index
                                readonly property var modelData: page.folderGroups[index] ?? ({account: "", title: "", avatarTone: "", connectionStatus: "", connectionError: "", folders: [], unread: 0})
                                width: parent ? parent.width : 0

                                ItemDelegate {
                                    id: accountHeader
                                    objectName: "mailAccount-" + mailbox.modelData.account
                                    width: parent.width
                                    height: 28
                                    padding: 0
                                    leftPadding: 12
                                    rightPadding: 12
                                    visible: mailbox.modelData.title.length > 0
                                    Accessible.name: mailbox.modelData.title
                                    onClicked: {
                                        const account = mailbox.modelData.account;
                                        const next = Object.assign({}, page.groupExpanded);
                                        next[account] = !(page.groupExpanded[account] ?? false);
                                        page.groupExpanded = next;
                                    }
                                    background: Rectangle {
                                        objectName: "mailAccountHeaderBg"
                                        radius: 8
                                        color: accountHeader.hovered ? page.colors["sidebar-item-hover"] : "transparent"
                                        // #1222: reference focus-visible outline is 2 px
                                        // inset by -2 px (mail-sidebar.css:2-7); Qt borders
                                        // draw inside the edge, so 2 px is the inset ring.
                                        border.width: accountHeader.visualFocus ? 2 : 0
                                        border.color: page.colors.accent
                                    }
                                    contentItem: RowLayout {
                                        objectName: "mailAccountRow-" + mailbox.modelData.account
                                        spacing: 8
                                        Glyph {
                                            objectName: "mailAccountChevron-" + mailbox.modelData.account
                                            source: (page.groupExpanded[mailbox.modelData.account] ?? false) ? "qrc:/workspace/icons/chevron-up.svg" : "qrc:/workspace/icons/chevron-down.svg"
                                            tint: page.colors["icon-base"]
                                            Layout.preferredWidth: 20
                                            Layout.preferredHeight: 20
                                            Layout.alignment: Qt.AlignVCenter
                                        }
                                        MailAvatar {
                                            objectName: "mailAccountAvatar-" + mailbox.modelData.account
                                            sender: mailbox.modelData.title
                                            tone: mailbox.modelData.avatarTone
                                            Layout.preferredWidth: 28
                                            Layout.preferredHeight: 28
                                            Layout.alignment: Qt.AlignVCenter
                                        }
                                        Text {
                                            Layout.fillWidth: true
                                            text: mailbox.modelData.title
                                            textFormat: Text.PlainText
                                            elide: Text.ElideRight
                                            color: page.textColor
                                            font.pixelSize: 14
                                        }
                                        UnreadBadge {
                                            count: mailbox.modelData.unread
                                        }
                                    }
                                }

                                // #1224: reference mail-sidebar.ui.tsx:256-264 -
                                // a 12 px (text-xs) line under the header with
                                // px-3 pt-1, connecting in text-secondary and
                                // error in notice-base; the error detail rides
                                // the tooltip (reference title attribute).
                                Text {
                                    id: accountStatus
                                    objectName: "mailAccountStatus-" + mailbox.modelData.account
                                    readonly property bool isAlert: mailbox.modelData.connectionStatus === "error"
                                    text: mailbox.modelData.connectionStatus === "connecting"
                                        ? qsTr("Connecting\u2026")
                                        : accountStatus.isAlert
                                            ? qsTr("Could not connect mailbox") : ""
                                    visible: accountHeader.visible && text.length > 0
                                    width: parent ? parent.width : 0
                                    leftPadding: 12
                                    rightPadding: 12
                                    topPadding: 4
                                    textFormat: Text.PlainText
                                    wrapMode: Text.Wrap
                                    font.pixelSize: 12
                                    color: accountStatus.isAlert
                                        ? page.colors["notice-base"] : page.colors["text-secondary"]
                                    Accessible.role: accountStatus.isAlert
                                        ? Accessible.AlertMessage : Accessible.StatusBar
                                    Accessible.name: text
                                    ToolTip.visible: statusErrorHover.hovered
                                        && mailbox.modelData.connectionError.length > 0
                                    ToolTip.text: mailbox.modelData.connectionError
                                    HoverHandler { id: statusErrorHover }
                                }

                                Column {
                                    width: parent.width
                                    visible: page.groupExpanded[mailbox.modelData.account] ?? false
                                    Repeater {
                                        objectName: "mailFolderList"
                                        model: mailbox.modelData.folders.length
                                        delegate: ItemDelegate {
                                            id: folderRow
                                            required property int index
                                            readonly property var modelData: mailbox.modelData.folders[index] ?? ({})
                                            readonly property bool selected: page.folderId === modelData.id
                                            objectName: "mailFolderRow-" + modelData.id
                                            width: parent ? parent.width : 0
                                            height: 42
                                            padding: 12
                                            hoverEnabled: true
                                            Accessible.name: modelData.title
                                            onClicked: page.mail.selectFolder(modelData.id)
                                            background: Rectangle {
                                                objectName: "mailFolderRowBg-" + folderRow.modelData.id
                                                radius: 8
                                                // #1222 (reference mail-sidebar.ui.tsx:544):
                                                // selected fills card-bg-active, hover keeps
                                                // the softer sidebar-item-hover fill.
                                                color: folderRow.selected ? page.colors["card-bg-active"]
                                                     : folderRow.hovered ? page.colors["sidebar-item-hover"]
                                                     : "transparent"
                                                border.width: folderRow.visualFocus ? 2 : 0
                                                border.color: page.colors.accent
                                                Rectangle {
                                                    objectName: "mailFolderDivider-" + folderRow.modelData.id
                                                    anchors.bottom: parent.bottom
                                                    width: parent.width
                                                    height: 1
                                                    // Reference suppresses the border-subtle/80
                                                    // divider ONLY on the selected row; hover
                                                    // keeps it (mail-sidebar.ui.tsx:544).
                                                    visible: !folderRow.selected
                                                    color: Qt.alpha(page.borderColor, 0.8)
                                                }
                                            }
                                            contentItem: RowLayout {
                                                objectName: "mailFolderRowContent-" + folderRow.modelData.id
                                                spacing: 8
                                                // Reference wraps the glyph in a 28 px
                                                // grid-center slot (ui.tsx:554-556); the
                                                // glyph keeps its own size inside it.
                                                Item {
                                                    objectName: "mailFolderIconSlot-" + folderRow.modelData.id
                                                    Layout.preferredWidth: 28
                                                    Layout.preferredHeight: 28
                                                    Glyph {
                                                        objectName: "mailFolderGlyph-" + folderRow.modelData.id
                                                        anchors.centerIn: parent
                                                        width: page.folderGlyphSize(folderRow.modelData)
                                                        height: width
                                                        source: "qrc:/workspace/icons/" + page.folderIcon(folderRow.modelData)
                                                        // ui.tsx:530-531: trash is always text-danger;
                                                        // otherwise icon-base -> hover secondary ->
                                                        // selected primary.
                                                        tint: (folderRow.modelData.kind || folderRow.modelData.id) === "trash"
                                                            ? page.dangerColor
                                                            : folderRow.selected ? page.textColor
                                                            : folderRow.hovered ? page.mutedColor
                                                            : page.iconBaseColor
                                                    }
                                                }
                                                Text {
                                                    objectName: "mailFolderTitle-" + folderRow.modelData.id
                                                    Layout.fillWidth: true
                                                    text: folderRow.modelData.title
                                                    textFormat: Text.PlainText
                                                    font.pixelSize: 14
                                                    color: page.textColor
                                                    elide: Text.ElideRight
                                                }
                                                UnreadBadge {
                                                    count: folderRow.modelData.unread
                                                    labelObjectName: "mailFolderUnread-" + folderRow.modelData.id
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        Item {
            id: mainPane
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            Layout.fillHeight: true

            ColumnLayout {
                id: mailboxPane
                anchors.fill: parent
                anchors.topMargin: 20
                anchors.leftMargin: 20
                anchors.rightMargin: 20
                spacing: 8
                visible: !page.reading

                RowLayout {
                    Layout.fillWidth: true
                    Text {
                        objectName: "mailPageTitle"
                        text: page.selectedFolder?.title || qsTr("Mail")
                        textFormat: Text.PlainText
                        // #1250: reference folder title is text-sm (14 px)
                        // semibold (mail-list.ui.tsx:439-441).
                        font.pixelSize: 14
                        font.weight: Font.DemiBold
                        color: page.textColor
                        elide: Text.ElideRight
                        Layout.maximumWidth: mainPane.width * 0.6
                    }
                    Text {
                        visible: page.selecting && !!page.selectedMessage
                        color: page.colors.accent
                        font.pixelSize: 14
                        text: qsTr("Selected messages: 1")
                    }
                    Item {
                        Layout.fillWidth: true
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8

                    RowLayout {
                        Layout.preferredWidth: Math.min(364, Math.floor((mainPane.width - 40) * 0.43))
                        Layout.maximumWidth: Layout.preferredWidth
                        Layout.minimumWidth: 0
                        spacing: 1
                        FilterButton {
                            Layout.preferredWidth: 0
                            text: qsTr("All")
                            selected: !page.unreadOnly
                            onClicked: {
                                page.unreadOnly = false;
                                page.resetSelection();
                            }
                        }
                        FilterButton {
                            objectName: "mailUnreadFilter"
                            Layout.preferredWidth: 0
                            text: qsTr("Unread")
                            selected: page.unreadOnly
                            onClicked: {
                                page.unreadOnly = true;
                                page.resetSelection();
                            }
                        }
                    }
                    FilterButton {
                        objectName: "mailSelectButton"
                        Layout.fillWidth: false
                        text: page.selecting ? qsTr("Cancel") : qsTr("Select")
                        selected: page.selecting
                        onClicked: {
                            page.resetSelection();
                            page.selecting = !page.selecting;
                        }
                    }
                    Item {
                        Layout.fillWidth: true
                    }
                    NativeField {
                        id: searchField
                        objectName: "mailSearchField"
                        Layout.preferredWidth: Math.min(360, Math.floor((mainPane.width - 40) * 0.33))
                        Layout.minimumWidth: 60
                        implicitHeight: 38
                        leftPadding: 12
                        rightPadding: 38
                        topPadding: 5
                        bottomPadding: 5
                        colors: page.colors
                        placeholderText: qsTr("Search mail")
                        Accessible.name: placeholderText
                        onTextEdited: page.resetSelection()
                        background: Rectangle {
                            radius: 8
                            color: page.colors["search-bg"]
                            border.width: searchField.activeFocus ? 1 : 0
                            border.color: page.colors.accent
                        }
                        Glyph {
                            source: "qrc:/workspace/icons/search.svg"
                            tint: page.mutedColor
                            anchors.verticalCenter: parent.verticalCenter
                            anchors.right: parent.right
                            anchors.rightMargin: 11
                            width: 18
                            height: 18
                        }
                    }
                }

                NativeMailActions {
                    Layout.fillWidth: true
                    visible: page.selecting && !!page.selectedMessage
                    mail: page.mail
                    message: page.selectedMessage
                    colors: page.colors
                    onEditDraftRequested: draft => {
                        page.composeDraft = draft;
                        composeLoader.active = true;
                    }
                }

                Text {
                    objectName: "mailSampleNotice"
                    Layout.fillWidth: true
                    visible: page.sampleNotice.length > 0
                    text: page.sampleNotice
                    font.pixelSize: 13
                    color: page.textColor
                    wrapMode: Text.WordWrap
                }

                Item {
                    Layout.fillWidth: true
                    Layout.fillHeight: true

                    ScrollView {
                        id: threadScroll
                        objectName: "mailThreadColumn"
                        anchors.fill: parent
                        contentWidth: availableWidth
                        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                        clip: true
                        ColumnLayout {
                            objectName: "mailMessageList"
                            width: threadScroll.availableWidth
                            spacing: 0
                            Item {
                                objectName: "mailListTruncatedNotice"
                                // #1036: the page budget stopped the traversal,
                                // so the visible rows are only a partial view.
                                visible: page.mail && page.mail.state === "ready" && page.mail.listTruncated
                                Layout.fillWidth: true
                                Layout.topMargin: 4
                                implicitHeight: truncatedNoticeText.implicitHeight
                                Text {
                                    id: truncatedNoticeText
                                    objectName: "mailListTruncatedNoticeText"
                                    width: parent ? parent.width : 0
                                    text: qsTr("Not all messages were loaded for this folder.")
                                    font.pixelSize: 12
                                    wrapMode: Text.WordWrap
                                    color: page.mutedColor
                                }
                            }
                            Item {
                                objectName: "mailDraftsUnavailableNotice"
                                // #1055: the drafts collection could not be
                                // loaded, so this folder's contents are known
                                // incomplete. Say so and offer a retry at the
                                // point of failure instead of an empty claim.
                                visible: page.mail && page.mail.state === "ready" && page.mail.draftsUnavailable
                                Layout.fillWidth: true
                                Layout.topMargin: 4
                                implicitHeight: draftsNoticeRow.implicitHeight
                                RowLayout {
                                    id: draftsNoticeRow
                                    objectName: "mailDraftsUnavailableNoticeRow"
                                    width: parent ? parent.width : 0
                                    spacing: 8
                                    Text {
                                        objectName: "mailDraftsUnavailableNoticeText"
                                        Layout.fillWidth: true
                                        text: qsTr("Saved drafts couldn't be loaded.")
                                        font.pixelSize: 12
                                        wrapMode: Text.WordWrap
                                        color: page.mutedColor
                                    }
                                    Button {
                                        objectName: "mailDraftsRetryButton"
                                        text: qsTr("Retry")
                                        onClicked: if (page.mail)
                                            page.mail.refresh()
                                    }
                                }
                            }
                            Item {
                                objectName: "mailRefreshFailedNotice"
                                // #1113: the background refresh of this
                                // folder failed, so the rows on screen are
                                // the saved snapshot and may be stale. Say
                                // so and offer Retry at the point of failure
                                // instead of resting as a verified view.
                                visible: page.mail && page.mail.state === "ready" && page.mail.refreshFailed
                                Layout.fillWidth: true
                                Layout.topMargin: 4
                                implicitHeight: refreshNoticeRow.implicitHeight
                                RowLayout {
                                    id: refreshNoticeRow
                                    objectName: "mailRefreshFailedNoticeRow"
                                    width: parent ? parent.width : 0
                                    spacing: 8
                                    Text {
                                        objectName: "mailRefreshFailedNoticeText"
                                        Layout.fillWidth: true
                                        text: qsTr("Couldn't refresh this folder - showing saved messages.")
                                        font.pixelSize: 12
                                        wrapMode: Text.WordWrap
                                        color: page.mutedColor
                                    }
                                    Button {
                                        objectName: "mailRefreshRetryButton"
                                        text: qsTr("Retry")
                                        onClicked: if (page.mail)
                                            page.mail.refresh()
                                    }
                                }
                            }
                            Repeater {
                                id: messageList
                                model: page.displayedMessages.length
                                delegate: Column {
                                    id: messageCell
                                    required property int index
                                    property alias messageButton: messageRow
                                    readonly property var message: page.displayedMessages[index] ?? ({})
                                    readonly property string group: page.dayGroup(message.sentAt)
                                    Layout.fillWidth: true
                                    Text {
                                        width: parent.width
                                        height: visible ? 32 : 0
                                        visible: messageCell.group.length > 0 && (messageCell.index === 0 || messageCell.group !== page.dayGroup(page.displayedMessages[messageCell.index - 1]?.sentAt))
                                        objectName: "mailDateGroup-" + messageCell.index
                                        text: messageCell.group
                                        color: page.mutedColor
                                        verticalAlignment: Text.AlignVCenter
                                        font.pixelSize: 15
                                    }
                                    ItemDelegate {
                                        id: messageRow
                                        readonly property var modelData: messageCell.message
                                        readonly property bool selected: page.selectedMessage?.uuid === modelData.uuid
                                        objectName: "mailMessageRow-" + modelData.uuid
                                        width: parent.width
                                        implicitHeight: 48
                                        padding: 12
                                        hoverEnabled: true
                                        Accessible.name: [modelData.sender, modelData.subject].join(", ")
                                        Accessible.checkable: page.selecting
                                        Accessible.checked: selected
                                        enabled: page.mail?.state === "ready"
                                        onClicked: {
                                            page.mail.selectMessage(page.selecting && selected ? "" : modelData.uuid);
                                            if (page.reading)
                                                reader.forceActiveFocus();
                                        }
                                        background: Rectangle {
                                            radius: 8
                                            color: messageRow.selected || messageRow.hovered ? page.colors["card-bg"] : "transparent"
                                            border.width: messageRow.visualFocus ? 1 : 0
                                            border.color: page.colors.accent
                                            Rectangle {
                                                anchors.bottom: parent.bottom
                                                width: parent.width
                                                height: 1
                                                objectName: "mailRowDivider-" + messageRow.modelData.uuid
                                                visible: !messageRow.selected && !messageRow.hovered
                                                // #1250: reference row divider is
                                                // border-border-subtle at 60 pct alpha
                                                // (mail-message-row.ui.tsx:55).
                                                color: Qt.rgba(page.borderColor.r,
                                                    page.borderColor.g, page.borderColor.b, 0.6)
                                            }
                                        }
                                        contentItem: RowLayout {
                                            spacing: 8
                                            Rectangle {
                                                visible: page.selecting
                                                objectName: "mailMessageCheckbox-" + messageRow.modelData.uuid
                                                Layout.preferredWidth: 16
                                                Layout.preferredHeight: 16
                                                radius: 3
                                                color: messageRow.selected ? page.colors.accent : "transparent"
                                                border.color: messageRow.selected ? page.colors.accent : page.mutedColor
                                                Glyph {
                                                    anchors.fill: parent
                                                    anchors.margins: 2
                                                    visible: messageRow.selected
                                                    source: "qrc:/workspace/icons/check.svg"
                                                    tint: page.colors["on-accent"]
                                                }
                                            }
                                            Item {
                                                Layout.preferredWidth: 8
                                                Layout.preferredHeight: 8
                                                Rectangle {
                                                    anchors.fill: parent
                                                    radius: 4
                                                    objectName: "mailRowUnreadDot-" + messageRow.modelData.uuid
                                                    visible: !!messageRow.modelData.unread
                                                    // #1250: reference unread dot is
                                                    // bg-sidebar-unread, not badge-bg
                                                    // (mail-message-row.ui.tsx:80) -
                                                    // the tokens only coincide in blue-cold.
                                                    color: page.colors["sidebar-unread"]
                                                }
                                            }
                                            MailAvatar {
                                                sender: messageRow.modelData.sender
                                                Layout.preferredWidth: 30
                                                Layout.preferredHeight: 30
                                            }
                                            MailRowText {
                                                objectName: "mailMessageSender-" + messageRow.modelData.uuid
                                                Layout.preferredWidth: Math.min(240, messageRow.width * 0.23)
                                                text: messageRow.modelData.sender
                                            }
                                            Glyph {
                                                Layout.preferredWidth: 18
                                                Layout.preferredHeight: 18
                                                visible: !!messageRow.modelData.starred
                                                source: "qrc:/workspace/icons/star.svg"
                                                tint: page.colors.accent
                                            }
                                            MailRowText {
                                                objectName: "mailMessageSubject-" + messageRow.modelData.uuid
                                                Layout.maximumWidth: messageRow.width * 0.36
                                                text: messageRow.modelData.subject
                                            }
                                            MailRowText {
                                                objectName: "mailMessageSnippet-" + messageRow.modelData.uuid
                                                Layout.fillWidth: true
                                                text: messageRow.modelData.snippet
                                                color: page.mutedColor
                                                font.weight: Font.Normal
                                            }
                                            MailRowText {
                                                objectName: "mailMessageTime-" + messageRow.modelData.uuid
                                                // #1250: reference time cell is text-sm
                                                // (14 px) text-text-muted max-content
                                                // (mail-message-row.ui.tsx:110-113),
                                                // no percentage-width cap.
                                                text: messageRow.modelData.time
                                                color: page.mutedColor
                                                font.weight: Font.Normal
                                                font.pixelSize: 14
                                            }
                                        }
                                    }
                                }
                            }

                            Item {
                                objectName: "mailEmptyState"
                                Layout.fillWidth: true
                                Layout.topMargin: 40
                                implicitHeight: emptyText.implicitHeight
                                visible: page.mail?.state === "ready" && page.displayedMessages.length === 0 && !page.mail.listTruncated && !page.mail.draftsUnavailable && !page.mail.refreshFailed
                                Text {
                                    id: emptyText
                                    objectName: "mailEmptyStateText"
                                    width: parent.width
                                    horizontalAlignment: Text.AlignHCenter
                                    wrapMode: Text.Wrap
                                    color: page.mutedColor
                                    font.pixelSize: 14
                                    text: page.unreadOnly || searchField.text.trim().length > 0 ? qsTr("No matching messages") : qsTr("No messages in this folder")
                                }
                            }
                        }
                    }
                    Rectangle {
                        objectName: "mailLoadingState"
                        anchors.fill: parent
                        visible: page.mail?.state === "loading"
                        color: page.color
                        BusyIndicator {
                            anchors.centerIn: parent
                            running: parent.visible
                        }
                    }
                    Rectangle {
                        objectName: "mailErrorState"
                        anchors.fill: parent
                        visible: page.mail?.state === "error"
                        color: page.color
                        ColumnLayout {
                            anchors.centerIn: parent
                            spacing: 10
                            Text {
                                Layout.alignment: Qt.AlignHCenter
                                text: qsTr("Couldn't load mail")
                                font.pixelSize: 14
                                color: page.textColor
                            }
                            Button {
                                objectName: "mailRetryButton"
                                Layout.alignment: Qt.AlignHCenter
                                text: qsTr("Retry")
                                onClicked: page.mail.refresh()
                            }
                        }
                    }
                }
            }

            NativeMailReader {
                id: reader
                objectName: "mailReaderPane"
                visible: page.reading
                mail: page.mail
                message: page.selectedMessage
                sampleNotice: page.sampleNotice
                colors: page.colors
                anchors.fill: parent
                anchors.margins: 20
                onBackRequested: page.backToMessages()
                onBodyLinkRequested: url => Qt.openUrlExternally(url)
                onEditDraftRequested: draft => {
                    page.composeDraft = draft;
                    composeLoader.active = true;
                }
            }
        }
    }

    component MailRowText: Text {
        textFormat: Text.PlainText
        elide: Text.ElideRight
        color: page.textColor
        font.pixelSize: 14
        font.weight: messageRow.modelData.unread ? Font.DemiBold : Font.Normal
    }

    component FilterButton: NativeButton {
        id: filterButton
        property bool selected: false
        Accessible.checkable: true
        Accessible.checked: selected
        colors: page.colors
        implicitWidth: 96
        // #1250: reference scope segment is h-10 rounded-lg card-bg with
        // card-bg-active on the selected segment (mail-list-toolbar.ui.tsx:57);
        // the focus state is a 2 px accent outline (mail-list.css:8-12) -
        // Qt borders cannot offset, so it renders as a 2 px border (deviation).
        implicitHeight: 40
        Layout.fillWidth: true
        background: Rectangle {
            radius: 8
            color: filterButton.selected ? page.colors["card-bg-active"] : page.colors["card-bg"]
            border.width: parent.visualFocus ? 2 : 0
            border.color: page.colors.accent
        }
    }

    component Glyph: ToolButton {
        id: glyph
        property alias source: glyph.icon.source
        property alias tint: glyph.icon.color
        padding: 0
        icon.width: width
        icon.height: height
        display: AbstractButton.IconOnly
        focusPolicy: Qt.NoFocus
        enabled: false
        opacity: 1
        Accessible.ignored: true
        background: null
    }

    component UnreadBadge: Rectangle {
        required property int count
        property string labelObjectName: ""
        Layout.preferredWidth: Math.max(16, countLabel.implicitWidth + 8)
        Layout.preferredHeight: 16
        radius: 8
        visible: count > 0
        color: page.colors["badge-bg"]
        Text {
            id: countLabel
            objectName: parent.labelObjectName
            anchors.centerIn: parent
            text: String(parent.count)
            // #1222: reference badge size "sm" is a 10 px label (badge.tsx:22).
            font.pixelSize: 10
            color: page.colors["badge-text"]
        }
    }

    component MailAvatar: Rectangle {
        required property string sender
        property string tone: ""
        readonly property color toneBackground: tone === "purple" ? page.colors["indicator-purple"]
            : tone === "blue" ? page.colors["indicator-blue"]
            : tone === "orange" ? page.colors["indicator-orange"]
            : tone === "green" ? page.colors["indicator-green"]
            : page.colors["accent-soft"]
        readonly property color toneInitial: tone.length > 0
            ? page.colors["on-accent"] : page.textColor
        radius: width / 2
        color: toneBackground
        Text {
            anchors.centerIn: parent
            text: parent.sender.trim().charAt(0).toUpperCase()
            textFormat: Text.PlainText
            color: parent.toneInitial
            font.pixelSize: 14
        }
    }
}
