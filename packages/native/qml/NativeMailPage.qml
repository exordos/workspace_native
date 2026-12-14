pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Effects
import QtQuick.Layouts

Rectangle {
    id: page
    objectName: "mailPage"
    implicitWidth: 900
    implicitHeight: 700
    color: colors["bg"]

    required property var colors
    required property var mail
    // #1402: the section's initial keyboard anchor. Main.qml re-focuses this
    // when the window's active focus drops to null (fresh view or a click on
    // a non-focusable row). The anchor is deliberately NOT an input: focusing
    // a TextInput on entry would trip the #849 input-focus gate and mute the
    // navigation hotkeys after every section switch (the reference keeps a
    // body-level anchor, so hotkeys stay alive); the anchor is an
    // activeFocusOnTab stop, so the first Tab still walks into the controls.
    readonly property var defaultFocusStop: mailFocusAnchor
    property var accountCatalog: []
    // #1226: account catalog load state (reference mail-sidebar.ui.tsx:607-623
    // at ad280b0): the sidebar renders a centered state column while the
    // catalog has no accounts yet or failed to load, and a Retry that asks
    // Main.qml to re-open (re-fetch) NativeExternalAccounts.
    property bool accountCatalogLoading: false
    property bool accountCatalogFailed: false
    signal retryAccountCatalog()
    // The delivery toast stays actionable after the user leaves the mail
    // section, so its action asks the shell to navigate back to mail
    // (Main.qml wires this signal to controller.showSection).
    signal openMailSectionRequested()
    // #1257: the NativeExternalAccounts instance (Main.qml owns it); the
    // connect dialog posts through its connectMailbox seam. Null in fixtures
    // that only render the page.
    property var accountStore: null
    // #1569 round 2 (exordy finding 4903692071): Main.qml closes the account
    // store when every page folder is local (needsMailAccounts), and a closed
    // store cannot accept a connect - so the rail Connect action waits while
    // this seam is false, exactly like the loading/failed gates. Production
    // mirrors store.listOpen; the default keeps fixtures (which stub the
    // store without an open state) operable.
    property bool accountStoreOpen: true
    readonly property int imapAccountCount:
        accountCatalog.filter(row => row.provider === "imap_smtp").length
    readonly property bool sidebarStateVisible: accountCatalogFailed || imapAccountCount === 0
    property var composeDraft: null
    property var composeSender: ({})
    // #1252: minimized composer keeps its dialog alive behind the dock pill
    // (reference minimized state, mail-compose.ui.tsx:208-225).
    property bool composeMinimized: false
    // #1314: compose target held while the discard prompt is open.
    property var composeSwitchTarget: null
    // #1314: the dock pill alone restores the minimized editor; every other
    // entry point requests a target and goes through the switch guard.
    function restoreCompose() {
        if (composeMinimized && composeLoader.item) {
            composeMinimized = false
            composeLoader.item.open()
        }
    }
    function applyComposeSwitch(target) {
        // #1314: a switch drops the minimized editor and recreates the
        // composer for the new target. Reusing the retained instance was the
        // filed bug: its draftUuid/initial bindings silently re-seeded it to
        // the other draft and a later Save wrote the wrong row.
        composeMinimized = false
        composeLoader.active = false
        composeDraft = target
        composeSender = composeDraft === null ? page.mail.bindNewTextSubmission() : ({})
        composeLoader.active = true
    }
    function openCompose(draft) {
        if (composeMinimized && composeLoader.item) {
            const target = draft ?? null
            const targetUuid = target ? String(target.uuid ?? "") : ""
            if (targetUuid.length > 0 && targetUuid === String(composeLoader.item.draftUuid)) {
                restoreCompose()
                return
            }
            // #1314: switching identity over a minimized editor with unsaved
            // edits must be resolved explicitly first (acceptance: prompt
            // before discard); a clean editor may be replaced silently.
            if (!composeLoader.item.hasUnsavedEdits()) {
                applyComposeSwitch(target)
                return
            }
            composeSwitchTarget = target
            mailComposeSwitchDialog.open()
            return
        }
        if (composeLoader.active)
            return
        composeDraft = draft ?? null
        composeSender = composeDraft === null ? page.mail.bindNewTextSubmission() : ({})
        composeLoader.active = true
    }
    // #1473: reference derives selecting from the selection set itself
    // (mail-list.ui.tsx:172 - selectedIds.size > 0); the first row checkbox
    // starts selection implicitly and no explicit Select mode exists anymore.
    readonly property bool selecting: selection.count > 0
    property var loadedSeenIds: []
    // #1399 exordy: identity of the last published message list, so a
    // same-index replacement publish is observable (see rememberLoadedIds).
    property var lastPublishedIds: []
    property double batchOperation: 0
    // #1277: single in-flight row star commit (reference disables the pending
    // control; MailStore serialises batches anyway). The token matches
    // messageBatchFinished; the uuid selects the row's pending oracle.
    property double starOperation: 0
    property string starPendingUuid: ""
    property string batchNotice: ""
    // #1473: single-row read toggles keep their
    // token too (actionBusy serialises store batches, so one slot suffices)
    // and failures surface through readNotice.
    property double readOperation: 0
    property string readNotice: ""
    // Handed to the store as one atomic batch; kept as a page function so
    // every dispatch path (toolbar button, row menu, dialog, test) goes
    // through the same guards.
    function dispatchBatchAction(action, target) {
        page.batchNotice = "";
        if (page.starPendingUuid !== "")
            return 0;
        page.batchOperation = page.mail.applyMessageBatch(action, selection.ids, target);
        if (!page.batchOperation)
            page.batchNotice = qsTr("Could not update the selected messages. Refresh the folder and try again.");
        return page.batchOperation;
    }

    readonly property var batchRows: displayedMessages.filter(row => selection.contains(row.uuid))
    property bool unreadOnly: false
    // #1225: custom-folder CRUD UI state (reference mail-sidebar.ui.tsx:282-436
    // at ad280b0). folderForm mirrors the reference editingFolder state, keyed
    // by account so the inline form renders inside that one group: an empty
    // account means the group shows its New folder button instead.
    property var folderForm: ({account: "", mode: "", id: "", initial: ""})
    // The moreVert menu and the delete dialog share this dispatch target.
    property var folderTarget: ({account: "", id: "", name: ""})
    // Group owning the in-flight/recent mutation - the pending/error lines are
    // per-group in the reference, so they render only under this account.
    property string folderOpAccount: ""
    // True once the current operation produced an error line; the success edge
    // of folderPending closes the form/dialog only while it stays false.
    property bool folderOpHadError: false
    // Item that opened the inline form; the reference restores focus to the
    // trigger when the form closes (Escape path, mail-sidebar.ui.tsx:345-349).
    property var folderFormAnchor: null
    // Preview/sample folders are read-only: the reference passes no handlers
    // there, which hides the row menu and disables the New folder button.
    readonly property bool folderCrudEnabled: !(mail?.sampleFolders ?? false)
    readonly property bool folderPendingNow: mail?.folderPending ?? false
    readonly property string folderErrorNow: String(mail?.folderError ?? "")
    property bool folderOpWasPending: false
    onFolderPendingNowChanged: {
        // The NOTIFY behind folderPendingNow is the store-wide mailChanged,
        // so this handler also fires on traffic unrelated to any folder
        // mutation; only close once an in-flight mutation actually settles
        // (reference closes the form in submitFolderName and the dialog in
        // submitRemoval on the resolution turn).
        if (folderPendingNow) {
            page.folderOpWasPending = true;
            return;
        }
        if (!page.folderOpWasPending || folderOpHadError)
            return;
        page.folderOpWasPending = false
        // Read the error through the store getter, not the mirrored QML
        // property: both re-bind off the same NOTIFY, and this handler is
        // subscribed first, so folderErrorNow can still hold the pre-reply
        // value here while the reply already carries an error.
        if (String(page.mail?.folderError ?? "").length > 0)
            return;
        page.closeFolderForm()
        if (mailFolderDeleteDialog.opened)
            mailFolderDeleteDialog.close()
    }
    onFolderErrorNowChanged: if (folderErrorNow.length > 0) folderOpHadError = true
    function beginFolderForm(account, mode, id, initial, anchor) {
        page.folderOpAccount = account;
        page.folderOpHadError = false;
        page.folderFormAnchor = anchor;
        page.folderOpWasPending = false;
        page.folderForm = {account: account, mode: mode, id: id, initial: initial};
    }
    function closeFolderForm() {
        page.folderForm = ({account: "", mode: "", id: "", initial: ""});
        const anchor = page.folderFormAnchor;
        page.folderFormAnchor = null;
        if (anchor)
            anchor.forceActiveFocus(Qt.OtherFocusReason);
    }
    function submitFolderForm(rawText) {
        const name = String(rawText ?? "").trim();
        const form = page.folderForm;
        if (!name.length || page.folderPendingNow || !form.account.length)
            return;
        if (form.mode === "new")
            page.mail.createFolder(form.account, name);
        else
            page.mail.renameFolder(form.id, name);
    }
    function openFolderDelete(account, id, name) {
        // Reference mail-sidebar.ui.tsx:305-308: opening the dialog clears
        // the inline error line before arming the removal target.
        page.mail.clearFolderError();
        page.folderOpAccount = account;
        page.folderOpHadError = false;
        page.folderOpWasPending = false;
        page.folderTarget = {account: account, id: id, name: name};
        mailFolderDeleteDialog.open();
    }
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
    // #1370: outbox selection seam (docs/NATIVE_DESKTOP_MAIL_OUTBOX.md). The
    // reference renders the outbox in the list slot for a selected account
    // (mail-session-page.ui.tsx:471-484 @ad280b0); the sidebar row that calls
    // selectOutbox ships with #1371, and while the ledger round is dormant
    // loading/error are page-level hooks the view mirrors.
    property string outboxAccount: ""
    property bool outboxLoading: false
    property bool outboxError: false
    function selectOutbox(account) {
        page.outboxAccount = String(account)
        resetSelection()
        page.mail.selectMessage("")
    }
    readonly property string outboxMailboxLabel: {
        const info = accountCatalog.find(row => row.id === outboxAccount)
        return info ? String(info.email ?? "") : ""
    }
    // #1371: the sidebar Outbox row reads the local outgoing ledger through
    // functions (outboxItems/outboxAttentionCount), and a function call in a
    // binding re-evaluates only on its property dependencies. mailChanged is
    // the ledger-write seam (every attempt insert/update emits it), so this
    // revision tick drives the row's visibility and badge bindings - the
    // same idiom NativeMailOutboxSection uses for its rows.
    property int outboxRevision: 0
    Connections {
        target: page.mail
        function onMailChanged() { page.outboxRevision += 1 }
    }
    // #1219: the reference grid column clamp uses `20vw`, the whole window
    // viewport (workspace_ui ad280b0 pages/mail-workspace.css:4), so the
    // folder column tracks the window width rather than the page width.
    readonly property real viewportWidth: Window.window ? Window.window.width : width
    // #1609 (docs/NATIVE_DESKTOP_MAIL_SIDEBAR_RESIZE.md): the reference
    // resize model (sidebar-width.hook.ts) - a stored preferred width
    // (0 = unset) re-clamped on every relayout against viewport-aware
    // bounds, so window resizes re-clamp stored widths like the hook does;
    // the existing formula stays the default while no width is stored.
    property var preferences: null
    readonly property real panelMinimum: 180
    readonly property real panelMaximum:
        Math.max(180, Math.min(600, Math.round(page.viewportWidth * 0.4)))
    function clampPanelWidth(value) {
        return Math.min(page.panelMaximum, Math.max(page.panelMinimum, Math.round(value)))
    }
    readonly property real folderPanelDefaultWidth:
        Math.max(180, Math.min(317, Math.round(page.viewportWidth * 0.20)))
    readonly property real folderPanelWidth: page.clampPanelWidth(
        preferences && preferences.mailSidebarPreferredWidth > 0
            ? preferences.mailSidebarPreferredWidth : page.folderPanelDefaultWidth)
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
    // #1248 (reference mail-list-toolbar.ui.tsx:104-160 @ad280b0): the tune
    // menu holds the two square checkbox filters; the reference local mode
    // folds them into the same cached-row filter as unread + query
    // (mail-list-search.hook.ts:33-46), ANDed together.
    property bool starredOnly: false
    property bool attachmentsOnly: false
    readonly property int menuFilterCount: (starredOnly ? 1 : 0) + (attachmentsOnly ? 1 : 0)
    readonly property var filteredMessages: {
        const rows = mail?.messages ?? [];
        const query = searchField.text.trim().toLocaleLowerCase();
        if (!unreadOnly && !starredOnly && !attachmentsOnly && !query)
            return rows;
        return rows.filter(row => (!unreadOnly || row.unread)
            && (!starredOnly || row.starred === true)
            && (!attachmentsOnly || (row.attachments?.length ?? 0) > 0)
            && (!query || [row.sender, row.subject, row.snippet].some(field => (field ?? "").toLocaleLowerCase().includes(query))));
    }

    readonly property int pageSize: 50
    readonly property int pageNumber: mail?.pageNumber ?? 1
    readonly property bool serverPaged: mail?.serverPaged ?? false
    readonly property bool localFiltering: unreadOnly || searchField.text.trim().length > 0
    readonly property var displayedMessages: serverPaged || localFiltering
        ? filteredMessages : filteredMessages.slice((pageNumber - 1) * pageSize, pageNumber * pageSize)

    // #1301 local search scope (reference mail-list-search.hook.ts:66-88,
    // 99-104, 117-134 @ad280b0). Any active filter or text runs as a local
    // scan over the cached rows here, so the scan is "active" for every
    // filter shape; the reference routes flag-only queries to a server mode
    // whose label the native store cannot honestly show until #1321 ships.
    // Drafts keep the plain loaded-row search with no scope line
    // (mail-list-search.hook.ts:25 useLoadedMailListSearch). The reference
    // debounces the scan reopen 200 ms behind the last change; that settle
    // window also gates the "Messages checked: N" coverage counter, and
    // searchScanReopens counts the settles (test oracle for "one reopen per
    // keystroke burst").
    readonly property bool searchScopeActive: (unreadOnly || starredOnly
        || attachmentsOnly || searchField.text.trim().length > 0)
        && selectedFolder?.kind !== "drafts"
    readonly property int searchScannedRows: (mail?.messages ?? []).length
    property int searchScanReopens: 0

    Timer {
        id: filterDelay
        interval: 200
        onTriggered: {
            page.mail?.setFolderSearchMode(page.localFiltering)
            page.searchScanReopens += 1
        }
    }
    readonly property bool searchScanSettled: !filterDelay.running
    onLocalFilteringChanged: filterDelay.restart()
    onMenuFilterCountChanged: filterDelay.restart()

    onPageNumberChanged: {
        // #1368: an appended continuation page grows the SAME list, so it
        // keeps the reading position, the checked rows and the loaded-id
        // ledger (#1387). The row Repeater revalidates its delegates
        // synchronously, which momentarily collapses the content and clamps
        // contentY to 0 (same fold-shrink family as the sidebar accordion
        // #660/#693): capture the settled offset and restore it after the
        // relayout.
        if (page.mail?.pageWasAppended) {
            if (threadScroll.contentItem)
                page.pendingAppendY = threadScroll.contentItem.contentY
            return
        }
        // Only a REPLACEMENT page re-keys the scope: a successful batch can
        // invalidate cursors and return to page one. Keep its partial-failure
        // notice even though selection cannot cross a replacement.
        selection?.clear();
        loadedSeenIds = [];
        batchOperation = 0;
        if (!threadScroll.contentItem)
            return
        threadScroll.contentItem.contentY = 0;
    }

    // #1368: the appended rows re-land into the list over the next layout
    // passes; while that relayout folds the content the offset clamps away.
    // Restore once, as soon as the content is tall enough to hold the
    // captured position (same capture-on-NOTIFY/restore-after-relayout
    // shape as the sidebar accordion #660/#693).
    property int pendingAppendY: -1
    Connections {
        target: threadScroll.contentItem
        enabled: page.pendingAppendY >= 0
        function onContentHeightChanged() {
            if (page.pendingAppendY < 0 || !threadScroll.contentItem)
                return
            if (threadScroll.contentItem.contentHeight
                    >= page.pendingAppendY + threadScroll.contentItem.height) {
                threadScroll.contentItem.contentY = page.pendingAppendY
                page.pendingAppendY = -1
            }
        }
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
        if (daysAgo <= 0)
            return qsTr("Today");
        if (daysAgo === 1)
            return qsTr("Yesterday");
        if (daysAgo < 7)
            return qsTr("This week");
        // #1249: one Older bucket past seven days replaces the month headers
        // (reference mail-list.ui.tsx:82-99 keys dayGroups today/yesterday/week/older).
        return qsTr("Older");
    }

    // #1249: scroll-end continuation, mirroring the reference IntersectionObserver
    // auto-load near the list boundary (mail-list.ui.tsx:269-320). A pending page
    // load on top of already-visible rows is the reference loadingMore state.
    readonly property bool continuationLoading:
        page.mail?.state === "ready" && (page.mail?.pagePending ?? false)
        && (page.mail?.messages?.length ?? 0) > 0

    function maybeLoadMore() {
        if (!page.visible)
            return;
        const store = page.mail;
        if (!store || store.state !== "ready")
            return;
        if (!store.pageHasNext || store.pagePending || store.actionBusy)
            return;
        if (page.localFiltering && !store.serverPaged)
            return;
        // #1368: the continuation appends below the visible rows so the
        // reader keeps their place; nextPage() would replace the page.
        store.appendNextPage();
    }

    NativeMailSelection {
        id: selection
        objectName: "mailSelection"
        // #1473: with the Select mode gone (reference selects from the first
        // checkbox click), row-level selection must stay available on every
        // non-draft mailbox; drafts never get a checkbox (selectable =
        // !draftsView, mail-list.ui.tsx:540).
        enabled: page.visible && !page.outboxAccount
            && page.selectedFolder?.kind !== "drafts"
        visibleRows: page.displayedMessages
        loadedIds: page.loadedSeenIds
        // #1387: while server-paged the continuation batches grow the SAME
        // visible list, so the scope is the folder's growing list and an
        // append must not re-key it. Explicit folder changes still re-key via
        // folderId, and a replacement page-number change clears the selection
        // directly in onPageNumberChanged. Locally paged lists slice by page,
        // so there the page number stays part of the scope.
        scope: page.serverPaged ? page.folderId
                                : page.folderId + ":" + page.pageNumber
    }

    // #1247: remember every row id loaded in the current folder/page scope so
    // selected rows hidden by local filters keep their selection (reference
    // mail-list.ui.tsx:163-170). Scope changes reset the ledger.
    function rememberLoadedIds() {
        const cur = (page.mail?.messages ?? []).map(row => row.uuid);
        if (!cur.length) {
            // #1399 exordy: a refresh can publish an EMPTY replacement
            // while the store already sits at the replaced index - the
            // same seam that hides a non-empty replace from the ledger.
            // A settled empty publish must re-key the ledger too, or the
            // vanished ids keep a hidden selection that blocks the
            // visibility-gated bulk actions. A transient loading publish
            // keeps the ledger: while the store is loading the rows are
            // hidden, not gone.
            if (page.lastPublishedIds.length
                && !page.mail?.pageWasAppended
                && (page.mail?.state ?? "ready") !== "loading") {
                page.lastPublishedIds = [];
                page.loadedSeenIds = [];
            }
            return;
        }
        // #1399 exordy: a refresh can publish a replacement WHILE the store
        // already sits at the replaced index, and then pageNumber never
        // changes - the onPageNumberChanged re-key seam below never fires and
        // a merge-only ledger would keep vanished ids selected (hidden rows
        // that block the visibility-gated bulk actions). Compare the
        // published identity instead: a replacement re-keys the ledger to
        // the published rows, and the selection prunes ids whose rows left
        // the loaded scope (survivors keep their selection). An append grew
        // the SAME list, so its publish keeps the ledger.
        const prev = page.lastPublishedIds;
        const replaced = cur.length !== prev.length
            || cur.some((id, i) => id !== prev[i]);
        page.lastPublishedIds = cur.slice();
        if (replaced && !page.mail?.pageWasAppended) {
            page.loadedSeenIds = cur.slice();
            return;
        }
        const merged = page.loadedSeenIds.slice();
        let changed = false;
        for (const id of cur) {
            if (!merged.includes(id)) {
                merged.push(id);
                changed = true;
            }
        }
        if (changed)
            page.loadedSeenIds = merged;
    }

    Connections {
        target: page.mail
        enabled: !!page.mail
        function onMailChanged() { page.rememberLoadedIds() }
    }

    // #1249: auto-continuation near the list boundary, mirroring the reference
    // IntersectionObserver (mail-list.ui.tsx:283-291); the Next page button below
    // stays as the explicit fallback, like the reference "Load more" fallback.
    // Fired on movement end only: a list shorter than the viewport is atYEnd from
    // the start, and pre-fetching there would contradict the explicit paging UX.
    Connections {
        target: threadScroll.contentItem
        enabled: page.visible
        function onMovementEnded() {
            if (threadScroll.contentItem && threadScroll.contentItem.atYEnd)
                page.maybeLoadMore()
        }
    }

    // keepReadOperation=true marks view-scoped changes (search edit, filter
    // chips, Escape exits a selection): the visible subset changes but the
    // folder view does not, so an already-dispatched single-row read toggle
    // must keep its token and its failure can still surface (#1473). Navigation boundaries (folder, page, session, hiding the
    // page) keep the full reset.
    function resetSelection(keepReadOperation) {
        selection?.clear();
        batchOperation = 0;
        batchNotice = "";
        if (!keepReadOperation) {
            readOperation = 0;
            readNotice = "";
        }
        clearStarPending();
    }

    function clearStarPending() {
        page.starOperation = 0;
        page.starPendingUuid = "";
    }

    function toggleStar(row) {
        if (page.starPendingUuid !== "" || page.batchOperation !== 0)
            return;
        const token = page.mail.applyMessageBatch(
            row.starred ? "unstar" : "star", [row.uuid]);
        if (!token)
            return;
        page.starOperation = token;
        page.starPendingUuid = row.uuid;
    }

    Shortcut {
        sequence: StandardKey.SelectAll
        enabled: page.selecting && page.visible && !searchField.activeFocus && !composeLoader.active
            && page.mail.state === "ready" && !page.mail.actionBusy && !page.mail.pagePending
        onActivated: selection.selectAll()
    }

    onFolderIdChanged: {
        resetSelection();
        loadedSeenIds = [];
        unreadOnly = false;
        starredOnly = false;
        attachmentsOnly = false;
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
            const wasSelectingOnly = page.selecting && !page.reading;
            if (page.reading)
                page.backToMessages();
            else
                // #1473 exordy finding: exiting a selection is view-scoped -
                // the folder view and page do not move - so an in-flight
                // single-row read toggle keeps its token and its failure can
                // still surface after Escape.
                page.resetSelection(true);
            event.accepted = true;
            // #1473: the reference returns focus to the list's search input
            // when Escape exits a selection and focus fell out of the panel
            // (mail-list.ui.tsx:222-229, #1247 precedent).
            if (wasSelectingOnly)
                searchField.forceActiveFocus();
        }
    }

    // #1402: initial keyboard anchor for the mail section (see
    // defaultFocusStop). Zero-size and behind every real stop in scene
    // order, so the first Tab from it lands on the first real mail control.
    Item {
        id: mailFocusAnchor
        objectName: "mailFocusAnchor"
        width: 0
        height: 0
        activeFocusOnTab: true
        Accessible.ignored: true
    }

    Loader {
        id: composeLoader
        active: false
        sourceComponent: NativeMailComposeDialog {
            colors: page.colors
            mail: page.mail
            submissionSender: page.composeSender
            // #1253: the From rows list the connected imap_smtp mailboxes
            // (reference senders from the mailbox store).
            senderRows: page.accountCatalog
                    .filter(row => row.provider === "imap_smtp")
                    .map(row => ({id: String(row.id), name: row.displayName ?? "",
                                  email: row.email ?? ""}))
            // #1375: the reference feeds the mention menu live workspace
            // contacts (recipientSuggestions, mail-compose.ui.tsx:319
            // @ad280b0). Native has no contact ledger yet, so the menu is
            // fed from the same live directory as recipient autocomplete
            // (#1253, MailStore::recipientDirectory). exordy finding
            // 4818975272: compose is available during loading, so the feed
            // must follow incoming mail - the binding reads the notifying
            // messages property (the length is a reactivity dependency,
            // not a filter) so mailChanged re-evaluates recipientDirectory
            // while the dialog is open.
            mentionContacts: page.mail && page.mail.messages.length >= 0
                    ? page.mail.recipientDirectory()
                          .map(email => ({name: "", email: email}))
                    : []
            draftUuid: page.composeDraft ? page.composeDraft.uuid : ""
            initialRecipients: page.composeDraft ? (page.composeDraft.recipients ?? []).join(", ") : ""
            initialCc: page.composeDraft ? (page.composeDraft.cc ?? []).join(", ") : ""
            initialBcc: page.composeDraft ? (page.composeDraft.bcc ?? []).join(", ") : ""
            initialSubject: page.composeDraft ? page.composeDraft.subject ?? "" : ""
            initialBody: page.composeDraft ? page.composeDraft.body ?? "" : ""
            initialBodyHtml: page.composeDraft ? page.composeDraft.bodyHtml ?? "" : ""
            // #1358: reopening a draft seeds the compose slots from its server
            // attachment rows; the dialog adopts them once (ready cards).
            initialAttachments: page.composeDraft ? page.composeDraft.attachments ?? [] : []
            onClosed: {
                if (minimizeRequested)
                    page.composeMinimized = true
                else
                    composeLoader.active = false
            }
        }
        onLoaded: item.open()
    }
    // #1569: the dialog restores focus to whichever trigger opened it (the
    // populated-rail trailing action or the welcome-state button). Focus on
    // the rail action must scroll it into view at the minimum window size -
    // same viewport idiom as the connect dialog's Tab ring (#1388).
    property var connectFocusTarget: null
    // #1569 fix round (exordy finding 4903406466): the stored rail Button can
    // be destroyed while the dialog is open - the connect success appends the
    // account before the close lands, folderGroups grows and the trailing
    // connect slot (isConnectRow) moves to a fresh delegate, deactivating
    // this Loader and destroying the saved instance. The dialog therefore
    // also receives a resolver that re-looks-up the LIVE rail action by
    // objectName at close time; the flag distinguishes the rail trigger from
    // the welcome-state button, which never swaps.
    property bool connectFocusIsRail: false
    function findRailConnectAction(node) {
        if (!node)
            return null
        if (node.objectName === "mailSidebarConnectButton")
            return node
        const kids = node.children ?? []
        for (let i = 0; i < kids.length; ++i) {
            const hit = page.findRailConnectAction(kids[i])
            if (hit)
                return hit
        }
        return null
    }
    function revealStopInFolderScroll(stop) {
        const flick = folderScroll.contentItem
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
        const view = folderScroll.availableHeight
        if (bottom > view)
            flick.contentY = flick.contentY + (bottom - view)
        else if (top < 0)
            flick.contentY = Math.max(0, flick.contentY + top)
    }
    // #1257: mailbox connect dialog (docs/NATIVE_DESKTOP_MAIL_ACCOUNT_CONNECT.md).
    Loader {
        id: connectLoader
        active: false
        sourceComponent: NativeMailConnectDialog {
            colors: page.colors
            store: page.accountStore
            onClosed: connectLoader.active = false
        }
        onLoaded: {
            item.focusReturnTarget = page.connectFocusTarget ?? connectMailboxButton
            item.focusReturnResolver = page.connectFocusIsRail
                    ? (() => page.findRailConnectAction(page))
                    : null
            item.openDialog()
        }
    }
    // #1252: minimized-composer dock pill (reference mail-compose.ui.tsx:208-225,
    // mail-compose.css:287-293): fixed right/bottom 16 px, max width
    // min(320, 100% - 32), drafts glyph 18 + truncated subject-or-title +
    // chevron-up 16, aria label "Restore mail draft".
    Rectangle {
        id: composeDockPill
        objectName: "mailComposeDockPill"
        visible: page.composeMinimized && composeLoader.item !== null
        z: 20
        width: Math.min(dockRow.implicitWidth + 24, 320, Math.max(1, page.width - 32))
        height: 36
        radius: 8
        color: page.colors["bg-elevated"]
        border.color: page.colors["border-subtle"]
        x: page.width - width - 16
        y: page.height - height - 16
        Accessible.role: Accessible.Button
        Accessible.name: qsTr("Restore mail draft")
        // #1313: the reference docks a real <Button> (mail-compose.ui.tsx:
        // 208-225), so the pill is keyboard-operable: a Tab stop with a
        // visible focus indication, Return/Space and the accessibility press
        // action (plain-Item stop + sibling ring, the
        // mailDeliveryToastOpenOutbox precedent). Every activation shares
        // the click's restoreCompose seam
        // - openCompose() is a NEW-target request, so routing the keyboard
        // and a11y stops through it made a dirty minimized editor face the
        // discard prompt on a keyboard activation instead of a restore.
        activeFocusOnTab: true
        Accessible.onPressAction: page.restoreCompose()
        Keys.onReturnPressed: (event) => { page.restoreCompose(); event.accepted = true }
        Keys.onEnterPressed: (event) => { page.restoreCompose(); event.accepted = true }
        Keys.onSpacePressed: (event) => { page.restoreCompose(); event.accepted = true }
        Rectangle {
            objectName: "mailComposeDockFocusRing"
            anchors.fill: composeDockPill
            anchors.margins: 1
            radius: composeDockPill.radius
            color: "transparent"
            border.width: 2
            border.color: page.colors.accent
            visible: composeDockPill.activeFocus
        }
        Row {
            id: dockRow
            anchors.centerIn: parent
            spacing: 8
            Image {
                objectName: "mailComposeDockGlyph"
                width: 18
                height: 18
                source: "qrc:/workspace/icons-masked/drafts.svg"
                sourceSize.width: 18
                sourceSize.height: 18
                asynchronous: false
                layer.enabled: true
                layer.effect: MultiEffect {
                    colorization: 1.0
                    colorizationColor: page.colors["icon-base"]
                }
                Accessible.ignored: true
            }
            Text {
                objectName: "mailComposeDockLabel"
                width: Math.min(implicitWidth, composeDockPill.width - 74)
                anchors.verticalCenter: parent.verticalCenter
                text: composeLoader.item ? composeLoader.item.dockLabel : ""
                textFormat: Text.PlainText
                elide: Text.ElideRight
                color: page.colors["text-primary"]
                font.pixelSize: 13
                Accessible.ignored: true
            }
            Image {
                objectName: "mailComposeDockChevron"
                width: 16
                height: 16
                anchors.verticalCenter: parent.verticalCenter
                source: "qrc:/workspace/icons-masked/chevron-up.svg"
                sourceSize.width: 16
                sourceSize.height: 16
                asynchronous: false
                layer.enabled: true
                layer.effect: MultiEffect {
                    colorization: 1.0
                    colorizationColor: page.colors["icon-base"]
                }
                Accessible.ignored: true
            }
        }
        MouseArea {
            anchors.fill: parent
            onClicked: page.restoreCompose()
        }
    }
    // #1314: an identity switch over a minimized composer with unsaved edits
    // is resolved explicitly: Cancel keeps the minimized editor untouched,
    // Discard recreates the composer for the requested target so a later
    // Save writes only the newly opened draft.
    Popup {
        id: mailComposeSwitchDialog
        objectName: "mailComposeSwitchDialog"
        parent: Overlay.overlay
        x: Overlay.overlay ? Math.round((Overlay.overlay.width - width) / 2) : 0
        y: Overlay.overlay ? Math.round((Overlay.overlay.height - height) / 2) : 0
        width: Overlay.overlay ? Math.min(Overlay.overlay.width - 48, 448) : 448
        padding: 24
        modal: true
        dim: true
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        Overlay.modal: Rectangle { color: "#80000000" }
        background: Rectangle {
            radius: 10
            color: page.colors["bg-elevated"]
            border.color: page.colors["border-subtle"]
        }
        contentItem: Column {
            spacing: 16
            Text {
                objectName: "mailComposeSwitchDialogBody"
                width: parent.width
                text: qsTr("The minimized draft has unsaved changes. Discard them and open the other message?")
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                font.pixelSize: 14
                color: page.colors["text-primary"]
            }
            Row {
                anchors.right: parent.right
                spacing: 8
                Button {
                    objectName: "mailComposeSwitchCancel"
                    text: qsTr("Cancel")
                    padding: 8
                    onClicked: mailComposeSwitchDialog.close()
                    background: Rectangle {
                        radius: 8
                        color: parent.hovered ? page.colors["sidebar-item-hover"] : "transparent"
                        border.color: page.colors["border-subtle"]
                    }
                }
                Button {
                    objectName: "mailComposeSwitchDiscard"
                    text: qsTr("Discard and open")
                    padding: 8
                    onClicked: {
                        mailComposeSwitchDialog.close()
                        page.applyComposeSwitch(page.composeSwitchTarget)
                    }
                    background: Rectangle {
                        radius: 8
                        color: parent.hovered ? page.colors["sidebar-item-hover"]
                                              : page.colors["card-bg"]
                    }
                }
            }
        }
    }
    onVisibleChanged: {
        if (!visible) {
            resetSelection();
            // #1314: the switch prompt belongs to the mail surface; hiding the
            // page must not leave it modal over another section.
            mailComposeSwitchDialog.close();
            if (composeLoader.item) {
                if (composeLoader.item.sendingLocked)
                    composeLoader.item.minimizeRequested = true;
                composeLoader.item.close();
            }
        }
    }
    Connections {
        target: page.mail
        function onMessageBatchFinished(token, failedIds, succeededCount) {
            if (token === page.starOperation) {
                page.clearStarPending();
                return;
            }
            if (token === page.readOperation) {
                // #1473: a failed single-row read
                // toggle must reach a visible notice, not rest silent.
                page.readOperation = 0;
                page.readNotice = failedIds.length
                    ? qsTr("Could not update the message. Try again.") : "";
                return;
            }
            if (token !== page.batchOperation)
                return;
            page.batchOperation = 0;
            // The selection controls are busy-guarded while a batch is in
            // flight (row checkboxes, keyboard activation and select-all all
            // gate on actionBusy), so the selection at completion is exactly
            // this batch's dispatched set: failed ids stay for retry and the
            // succeeded ones leave (#1473).
            selection.retain(failedIds);
            page.batchNotice = failedIds.length
                ? qsTr("Could not update %1 of %2 selected messages.")
                    .arg(failedIds.length).arg(failedIds.length + succeededCount)
                : "";
        }
        function onOwnerRetired() {
            page.resetSelection();
            if (composeLoader.item)
                composeLoader.item.close();
            composeLoader.active = false;
            page.composeMinimized = false;
            page.groupExpanded = ({});
            page.seedGroupExpansion();
            // #1225: a retired session aborts its folder mutation (MailStore::
            // reset drops the pending state), so no form or dialog may stay.
            page.closeFolderForm();
            mailFolderDeleteDialog.close();
            mailFolderMenu.close();
        }
    }

    // #1257 (reference mail-account-actions.ui.tsx + mail-sidebar.ui.tsx:248-254
    // at ad280b0): a moreVert-18 ghost trigger on the account header row that
    // the reference reveals on hover/focus/menu-open (mail-sidebar.css:10-17),
    // a one-item menu (mailbox-props.hook.ts:115 picks "delete" for folder-less
    // accounts, "disable" otherwise) and a confirm dialog. Menu and dialog are
    // page-level siblings (streamMenu precedent - never materialized inside a
    // row delegate). Deviation: the Basic Button has no spinner, so the
    // in-flight "loading" state keeps the label and disables both buttons.
    property string accountActionsTarget: ""
    property string accountActionsAddress: ""
    property string accountActionsMode: "disable"   // "delete" | "disable"
    property bool accountActionsSubmitting: false
    property string accountActionsError: ""
    readonly property bool accountActionsDeleting: accountActionsMode === "delete"

    function submitAccountRemove() {
        if (accountActionsSubmitting || accountTargetActionsInvalid())
            return
        accountActionsSubmitting = true
        accountActionsError = ""
        // The seam lives on the account store (NativeExternalAccounts), not
        // on the mail store: Main.qml binds accountStore to it.
        if (accountStore)
            accountStore.removeMailbox(accountActionsTarget, accountActionsMode)
    }
    function accountTargetActionsInvalid() {
        return accountActionsTarget.length === 0
            || (accountActionsDeleting
                && accountRemoveConfirmField.text.trim() !== accountActionsAddress)
    }

    Menu {
        id: mailAccountActionsMenu
        objectName: "mailAccountActionsMenu"
        property var triggerAnchor: null
        parent: Overlay.overlay
        width: 220
        topPadding: 5
        bottomPadding: 5
        leftPadding: 1
        rightPadding: 1
        modal: false
        dim: false
        focus: true
        background: Rectangle {
            radius: 6
            color: page.colors["bg-elevated"]
            border.color: page.colors["border-subtle"]
        }
        function openFor(account, address, mode, anchor) {
            page.accountActionsTarget = account
            page.accountActionsAddress = address
            page.accountActionsMode = mode
            triggerAnchor = anchor
            // Reference dropdown anchor: opens under the trigger, sideOffset 4.
            const local = anchor.mapToItem(Overlay.overlay, 0, anchor.height + 4)
            x = Math.max(0, Math.min(local.x, Overlay.overlay.width - width))
            y = Math.min(local.y, Overlay.overlay.height - height)
            mailAccountActionsMenu.popup()
        }
        MenuItem {
            objectName: "mailAccountActionsItem"
            contentItem: Text {
                text: page.accountActionsDeleting
                    ? qsTr("Delete connection") : qsTr("Disconnect mailbox")
                textFormat: Text.PlainText
                color: page.accountActionsDeleting ? page.dangerColor : page.textColor
            }
            onTriggered: {
                page.accountActionsError = ""
                page.accountActionsSubmitting = false
                accountRemoveConfirmField.text = ""
                mailAccountRemoveDialog.open()
            }
        }
    }

    Popup {
        id: mailAccountRemoveDialog
        objectName: "mailAccountRemoveDialog"
        parent: Overlay.overlay
        x: Overlay.overlay ? Math.round((Overlay.overlay.width - width) / 2) : 0
        y: Overlay.overlay ? Math.round((Overlay.overlay.height - height) / 2) : 0
        width: Overlay.overlay ? Math.min(Overlay.overlay.width - 48, 448) : 448
        padding: 24
        modal: true
        dim: true
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        Overlay.modal: Rectangle { color: "#80000000" }
        background: Rectangle {
            radius: 10
            color: page.colors["bg-elevated"]
            border.color: page.colors["border-subtle"]
        }
        // Reference focuses the confirm input on open (delete flow only; the
        // disable dialog has no field) and returns focus to the trigger on
        // close - the trigger keeps focus in the Basic focus model otherwise.
        onOpened: if (page.accountActionsDeleting) accountRemoveConfirmField.forceActiveFocus()
        onClosed: page.accountActionsTarget = ""
        contentItem: Column {
            spacing: 16
            Text {
                objectName: "mailAccountRemoveDialogTitle"
                width: parent.width
                text: page.accountActionsDeleting
                    ? qsTr("Delete connection") : qsTr("Disconnect mailbox")
                textFormat: Text.PlainText
                font.pixelSize: 18
                font.weight: Font.DemiBold
                color: page.colors["text-primary"]
            }
            Text {
                objectName: "mailAccountRemoveDialogBody"
                width: parent.width
                text: page.accountActionsDeleting
                    ? qsTr("Enter %1 to delete the connection.").arg(page.accountActionsAddress)
                    : qsTr("Sync will stop for %1. Imported messages will be kept.").arg(page.accountActionsAddress)
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                font.pixelSize: 14
                color: page.colors["text-secondary"]
            }
            Text {
                objectName: "mailAccountRemoveConfirmLabel"
                visible: page.accountActionsDeleting
                text: qsTr("Confirm email address")
                textFormat: Text.PlainText
                color: page.colors["text-primary"]
                Accessible.labelFor: accountRemoveConfirmField
            }
            NativeField {
                id: accountRemoveConfirmField
                objectName: "mailAccountRemoveField"
                visible: page.accountActionsDeleting
                width: parent.width
                colors: page.colors
                maximumLength: 320
                Accessible.name: qsTr("Confirm email address")
            }
            Text {
                objectName: "mailAccountRemoveDialogError"
                width: parent.width
                visible: page.accountActionsError.length > 0
                text: page.accountActionsError
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                font.pixelSize: 14
                color: page.dangerColor
                Accessible.role: Accessible.AlertMessage
                Accessible.name: text
            }
            Row {
                anchors.right: parent.right
                spacing: 8
                Button {
                    objectName: "mailAccountRemoveCancel"
                    text: qsTr("Cancel")
                    enabled: !page.accountActionsSubmitting
                    padding: 8
                    onClicked: mailAccountRemoveDialog.close()
                    background: Rectangle {
                        radius: 8
                        color: parent.hovered ? page.colors["sidebar-item-hover"] : "transparent"
                        border.color: page.colors["border-subtle"]
                    }
                }
                Button {
                    objectName: "mailAccountRemoveConfirm"
                    text: page.accountActionsDeleting
                        ? qsTr("Delete connection") : qsTr("Disconnect mailbox")
                    padding: 8
                    enabled: !page.accountActionsSubmitting && !page.accountTargetActionsInvalid()
                    onClicked: page.submitAccountRemove()
                    contentItem: Text {
                        text: parent.text
                        textFormat: Text.PlainText
                        color: page.accountActionsDeleting
                            && parent.enabled && parent.hovered ? page.colors["on-accent"]
                            : page.accountActionsDeleting ? page.dangerColor
                            : page.textColor
                        font: parent.font
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                    background: Rectangle {
                        radius: 8
                        color: page.accountActionsDeleting
                            ? (parent.enabled && parent.hovered ? page.dangerColor : "transparent")
                            : parent.hovered ? page.colors["sidebar-item-hover"]
                            : page.colors["card-bg"]
                        border.color: page.colors["border-subtle"]
                        opacity: parent.enabled ? 1.0 : 0.5
                    }
                }
            }
        }
    }

    Connections {
        target: page.accountStore
        function onMailboxRemoveFinished(result) {
            if (!mailAccountRemoveDialog.visible)
                return
            page.accountActionsSubmitting = false
            if (result === "removed") {
                mailAccountRemoveDialog.close()
                return
            }
            page.accountActionsError = result === "forbidden"
                ? qsTr("You do not have permission to change this connection.")
                : page.accountActionsDeleting
                    ? qsTr("Could not delete connection.")
                    : qsTr("Could not disconnect mailbox.")
        }
    }

    // #1225: one page-level folder menu (streamMenu precedent: never built
    // inside a row delegate) for the custom-row Rename/Delete actions
    // (reference mail-sidebar.ui.tsx:284-310 DropdownMenu).
    Menu {
        id: mailFolderMenu
        objectName: "mailFolderMenu"
        property var triggerAnchor: null
        parent: Overlay.overlay
        width: 180
        topPadding: 5
        bottomPadding: 5
        leftPadding: 1
        rightPadding: 1
        modal: false
        dim: false
        focus: true
        background: Rectangle {
            radius: 6
            color: page.colors["bg-elevated"]
            border.color: page.colors["border-subtle"]
        }
        function openFor(account, id, name, anchor) {
            page.folderTarget = {account: account, id: id, name: name};
            triggerAnchor = anchor;
            // Reference dropdown anchor: opens under the trigger, sideOffset 4.
            const local = anchor.mapToItem(Overlay.overlay, 0, anchor.height + 4)
            x = Math.max(0, Math.min(local.x, Overlay.overlay.width - width))
            y = Math.min(local.y, Overlay.overlay.height - height)
            mailFolderMenu.popup()
        }
        MenuItem {
            objectName: "mailFolderMenuRename"
            text: qsTr("Rename")
            onTriggered: {
                const target = page.folderTarget;
                page.beginFolderForm(target.account, "rename", target.id,
                    target.name, mailFolderMenu.triggerAnchor);
            }
        }
        MenuItem {
            objectName: "mailFolderMenuDelete"
            contentItem: Text {
                text: qsTr("Delete")
                textFormat: Text.PlainText
                color: page.dangerColor
            }
            onTriggered: {
                const target = page.folderTarget;
                page.openFolderDelete(target.account, target.id, target.name);
            }
        }
    }

    // #1225: delete confirmation (reference AppDialog at
    // mail-sidebar.ui.tsx:417-436): title mail.sidebar.deleteNamed, body
    // deleteConfirm, folderNotEmpty line INSIDE the dialog while it owns the
    // error, footer Cancel + Delete with the submit disabled while pending.
    Popup {
        id: mailFolderDeleteDialog
        objectName: "mailFolderDeleteDialog"
        parent: Overlay.overlay
        // #1249: the bare window harness has no overlay until a popup opens;
        // guard the geometry bindings like the attachment toast does (:1680)
        // so a late binding pass cannot read `.width` of null (TypeError).
        x: Overlay.overlay ? Math.round((Overlay.overlay.width - width) / 2) : 0
        y: Overlay.overlay ? Math.round((Overlay.overlay.height - height) / 2) : 0
        width: Overlay.overlay ? Math.min(Overlay.overlay.width - 48, 448) : 448
        padding: 24
        modal: true
        dim: true
        focus: true
        closePolicy: page.folderPendingNow
            ? Popup.NoAutoClose : Popup.CloseOnEscape | Popup.CloseOnPressOutside
        Overlay.modal: Rectangle { color: "#80000000" }
        background: Rectangle {
            radius: 10
            color: page.colors["bg-elevated"]
            border.color: page.colors["border-subtle"]
        }
        contentItem: Column {
            spacing: 16
            Text {
                objectName: "mailFolderDeleteDialogTitle"
                width: parent.width
                text: qsTr("Delete %1").arg(page.folderTarget.name)
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                font.pixelSize: 18
                font.weight: Font.DemiBold
                color: page.colors["text-primary"]
            }
            Text {
                objectName: "mailFolderDeleteDialogBody"
                width: parent.width
                text: qsTr("This folder must be empty before you can delete it.")
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                font.pixelSize: 14
                color: page.colors["text-secondary"]
            }
            Text {
                objectName: "mailFolderDeleteDialogError"
                width: parent.width
                visible: page.folderErrorNow.length > 0
                text: page.folderErrorNow
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                font.pixelSize: 14
                color: page.dangerColor
                Accessible.role: Accessible.AlertMessage
                Accessible.name: text
            }
            Row {
                anchors.right: parent.right
                spacing: 8
                Button {
                    objectName: "mailFolderDeleteCancel"
                    text: qsTr("Cancel")
                    enabled: !page.folderPendingNow
                    padding: 8
                    onClicked: mailFolderDeleteDialog.close()
                    background: Rectangle {
                        radius: 8
                        color: parent.hovered ? page.colors["sidebar-item-hover"] : "transparent"
                        border.color: page.colors["border-subtle"]
                    }
                }
                Button {
                    objectName: "mailFolderDeleteConfirm"
                    text: qsTr("Delete")
                    enabled: !page.folderPendingNow
                    padding: 8
                    onClicked: page.mail.deleteFolder(page.folderTarget.id)
                    background: Rectangle {
                        radius: 8
                        color: parent.hovered ? page.colors["sidebar-item-hover"]
                                              : page.colors["card-bg"]
                        opacity: enabled ? 1.0 : 0.5
                    }
                }
            }
        }
    }

    RowLayout {
        objectName: "mailColumnsRow"
        anchors.fill: parent
        anchors.topMargin: 4 // workspace padding-top (mail-workspace.css:7)
        spacing: 0

        Rectangle {
            objectName: "mailFolderColumn"
            Layout.preferredWidth: page.folderPanelWidth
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
                        page.openCompose(null);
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
                            // #1257 reference mail-session-page.ui.tsx:452:
                            // the welcome notice carries the connect action
                            // button when no mailbox is connected (loading and
                            // failed states own their own controls).
                            Item {
                                width: parent ? parent.width - 24 : 0
                                height: connectMailboxButton.implicitHeight
                                visible: !page.accountCatalogLoading && !page.accountCatalogFailed
                                Button {
                                    id: connectMailboxButton
                                    objectName: "mailConnectButton"
                                    text: qsTr("Connect mailbox")
                                    anchors.horizontalCenter: parent.horizontalCenter
                                    onClicked: {
                                        // The welcome trigger never swaps;
                                        // clear any rail-trigger state from an
                                        // earlier open so the dialog does not
                                        // resolve a rail action that belongs
                                        // to no trigger (#1569 fix round).
                                        page.connectFocusTarget = null
                                        page.connectFocusIsRail = false
                                        connectLoader.active = true
                                    }
                                }
                            }
                        }
                        Repeater {
                            // #1569: with a populated catalog the last entry
                            // is the reference trailing "Connect mailbox"
                            // row (mail-sidebar.ui.tsx:643 renders it as the
                            // last <li>), so the action lives inside the
                            // model - a static sibling after the Repeater
                            // would land BEFORE the delegates, because the
                            // Repeater appends them to this Column last.
                            model: page.folderGroups.length
                                + (page.folderGroups.length > 0 ? 1 : 0)
                            delegate: Column {
                                id: mailbox
                                required property int index
                                readonly property bool isConnectRow:
                                    index >= page.folderGroups.length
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
                                    // The ghost actions trigger and the hover fill key off
                                    // accountHeader.hovered; a Control only receives hover
                                    // events when hoverEnabled is on (folder-row precedent).
                                    hoverEnabled: true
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
                                        // #1257 (reference mail-sidebar.ui.tsx:248-254):
                                        // ghost moreVert-18 on the account header, revealed
                                        // on hover/focus and while this account's menu or
                                        // confirm dialog owns the state (mail-sidebar.css:10-17).
                                        Button {
                                            id: accountActionsTrigger
                                            objectName: "mailAccountActions-" + mailbox.modelData.account
                                            padding: 0
                                            leftPadding: 12
                                            rightPadding: 12
                                            Layout.alignment: Qt.AlignVCenter
                                            opacity: accountHeader.hovered || accountHeader.visualFocus
                                                || (page.accountActionsTarget === mailbox.modelData.account
                                                    && (mailAccountActionsMenu.visible
                                                        || mailAccountRemoveDialog.visible)) ? 1.0 : 0.0
                                            Accessible.name: qsTr("Mailbox actions for %1")
                                                .arg(mailbox.modelData.title)
                                            contentItem: Glyph {
                                                source: "qrc:/workspace/icons/more.svg"
                                                width: 18
                                                height: 18
                                                tint: page.iconBaseColor
                                            }
                                            background: Rectangle {
                                                radius: 6
                                                color: accountActionsTrigger.hovered
                                                    ? page.colors["sidebar-item-hover"]
                                                    : "transparent"
                                            }
                                            onClicked: mailAccountActionsMenu.openFor(
                                                mailbox.modelData.account,
                                                mailbox.modelData.title,
                                                mailbox.modelData.folders.length === 0
                                                    ? "delete" : "disable",
                                                accountActionsTrigger)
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
                                            // #1370: picking a folder leaves the
                                            // outbox view (reference: selecting a
                                            // folder clears the outbox selection).
                                            onClicked: {
                                                page.outboxAccount = ""
                                                page.mail.selectFolder(modelData.id)
                                            }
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
                                                // #1225 (reference mail-sidebar.ui.tsx:282-319):
                                                // a moreVert-18 ghost trigger on CUSTOM rows
                                                // only, hidden entirely when the sidebar is
                                                // read-only, disabled while a mutation is on
                                                // the wire.
                                                Button {
                                                    id: folderMoreButton
                                                    objectName: "mailFolderMore-" + folderRow.modelData.id
                                                    visible: folderRow.modelData.kind === "custom"
                                                        && page.folderCrudEnabled
                                                    enabled: !page.folderPendingNow
                                                    padding: 0
                                                    leftPadding: 12
                                                    rightPadding: 12
                                                    Layout.alignment: Qt.AlignVCenter
                                                    Accessible.name: qsTr("Actions for %1")
                                                        .arg(folderRow.modelData.title)
                                                    contentItem: Glyph {
                                                        source: "qrc:/workspace/icons/more.svg"
                                                        width: 18
                                                        height: 18
                                                        tint: page.iconBaseColor
                                                    }
                                                    background: Rectangle {
                                                        radius: 6
                                                        color: folderMoreButton.hovered
                                                            && folderMoreButton.enabled
                                                            ? page.colors["sidebar-item-hover"]
                                                            : "transparent"
                                                    }
                                                    onClicked: mailFolderMenu.openFor(
                                                        mailbox.modelData.account,
                                                        folderRow.modelData.id,
                                                        folderRow.modelData.title,
                                                        folderMoreButton)
                                                }
                                            }
                                        }
                                    }
                                    // #1371 (docs/NATIVE_DESKTOP_MAIL_OUTBOX.md
                                    // "Sidebar entry"; reference
                                    // mail-sidebar.ui.tsx:146-164 @ad280b0): an
                                    // Outbox row after the folder rows, shown
                                    // per account when the outgoing ledger has
                                    // attempts for it or its outbox is selected;
                                    // the badge counts attention rows only and
                                    // the row is purely local (no HTTP).
                                    // #1569 round 2 (coderabbit finding
                                    // 4903414005): the trailing connect delegate
                                    // reuses the empty-account fallback; the
                                    // account-only Outbox row must not render
                                    // there or a local-folder page shows a
                                    // duplicate Outbox above the connect action.
                                    ItemDelegate {
                                        id: outboxRow
                                        objectName: "mailOutboxRow-" + mailbox.modelData.account
                                        width: parent ? parent.width : 0
                                        height: 42
                                        padding: 12
                                        hoverEnabled: true
                                        readonly property int attention: {
                                            page.outboxRevision
                                            return page.mail
                                                ? page.mail.outboxAttentionCount(mailbox.modelData.account) : 0
                                        }
                                        readonly property bool shown: {
                                            page.outboxRevision
                                            return page.outboxAccount === mailbox.modelData.account
                                                || (page.mail
                                                    && page.mail.outboxItems(mailbox.modelData.account).length > 0)
                                        }
                                        // #1569 round 2: the connect delegate's
                                        // empty-account fallback must not render
                                        // the account-only Outbox row (dup).
                                        visible: shown && !mailbox.isConnectRow
                                        // Reference countDescription =
                                        // mail.outbox.attentionCount_{plural};
                                        // Qt numerus idiom per Main.qml:453.
                                        readonly property string attentionLabel: attention === 0 ? ""
                                            : attention === 1 ? qsTr("%n message needs attention", "", attention)
                                                : qsTr("%n messages need attention", "", attention)
                                        Accessible.name: attentionLabel.length > 0
                                            ? qsTr("Outbox") + ", " + attentionLabel : qsTr("Outbox")
                                        readonly property bool selected: page.outboxAccount === mailbox.modelData.account
                                        onClicked: page.selectOutbox(mailbox.modelData.account)
                                        background: Rectangle {
                                            objectName: "mailOutboxRowBg-" + mailbox.modelData.account
                                            radius: 8
                                            // Same shape as the folder rows
                                            // (card-bg-active / sidebar-item-hover).
                                            color: outboxRow.selected ? page.colors["card-bg-active"]
                                                 : outboxRow.hovered ? page.colors["sidebar-item-hover"]
                                                 : "transparent"
                                            border.width: outboxRow.visualFocus ? 2 : 0
                                            border.color: page.colors.accent
                                        }
                                        contentItem: RowLayout {
                                            objectName: "mailOutboxRowContent-" + mailbox.modelData.account
                                            spacing: 8
                                            // 28 px glyph slot mirrors the folder
                                            // rows (ui.tsx:554-556); the sent
                                            // folder already borrows send.svg for
                                            // the reference send_outline glyph.
                                            Item {
                                                Layout.preferredWidth: 28
                                                Layout.preferredHeight: 28
                                                Glyph {
                                                    objectName: "mailOutboxGlyph-" + mailbox.modelData.account
                                                    anchors.centerIn: parent
                                                    width: 18
                                                    height: 18
                                                    source: "qrc:/workspace/icons/send.svg"
                                                    tint: outboxRow.selected ? page.textColor
                                                        : outboxRow.hovered ? page.mutedColor
                                                        : page.iconBaseColor
                                                }
                                            }
                                            Text {
                                                objectName: "mailOutboxTitle-" + mailbox.modelData.account
                                                Layout.fillWidth: true
                                                text: qsTr("Outbox")
                                                textFormat: Text.PlainText
                                                font.pixelSize: 14
                                                color: page.textColor
                                                elide: Text.ElideRight
                                            }
                                            UnreadBadge {
                                                count: outboxRow.attention
                                                labelObjectName: "mailOutboxBadge-" + mailbox.modelData.account
                                            }
                                        }
                                    }
                                    // #1225 inline create/rename form (reference
                                    // mail-sidebar.ui.tsx:325-367): compact field
                                    // maxLength 255 + 32x32 confirm/cancel buttons,
                                    // replacing the New folder button in this group
                                    // while editingFolder is set. The padded wrapper
                                    // is a plain Column (RowLayout carries no
                                    // *Padding properties in Qt 6.10).
                                    Column {
                                        id: folderFormColumn
                                        objectName: "mailFolderForm-" + mailbox.modelData.account
                                        width: parent.width
                                        // #1569 round 3 (exordy finding
                                        // 4903998911): the connect delegate's
                                        // empty-account fallback equals the
                                        // LOCAL group's account, so an open
                                        // local create/rename form incubated a
                                        // second visible field inside the
                                        // connect delegate, each stealing focus
                                        // on open. The form belongs to the real
                                        // group only (same purity gate as
                                        // outboxRow / newFolderButton).
                                        visible: !mailbox.isConnectRow
                                            && page.folderForm.account === mailbox.modelData.account
                                            && page.folderForm.mode.length > 0
                                        leftPadding: 8 // form p-2
                                        rightPadding: 8
                                        topPadding: 8
                                        bottomPadding: 8
                                        RowLayout {
                                            width: parent.width
                                            spacing: 8 // gap-2
                                            TextField {
                                                id: folderFormInput
                                                objectName: "mailFolderFormInput-" + mailbox.modelData.account
                                                Layout.fillWidth: true
                                                Layout.alignment: Qt.AlignVCenter
                                                maximumLength: 255
                                                enabled: !page.folderPendingNow
                                                placeholderText: qsTr("Folder name")
                                                Accessible.name: qsTr("Folder name")
                                                font.pixelSize: 14
                                                onAccepted: page.submitFolderForm(text)
                                                Keys.onEscapePressed: if (!page.folderPendingNow)
                                                    page.closeFolderForm()
                                                background: Rectangle {
                                                    radius: 8
                                                    color: page.colors["bg"]
                                                    border.color: page.colors["border-subtle"]
                                                }
                                            }
                                            Button {
                                                objectName: "mailFolderFormConfirm-" + mailbox.modelData.account
                                                Layout.preferredWidth: 32 // size-8 px-0
                                                Layout.preferredHeight: 32
                                                Layout.alignment: Qt.AlignVCenter
                                                padding: 0
                                                enabled: !page.folderPendingNow
                                                    && folderFormInput.text.trim().length > 0
                                                Accessible.name: page.folderForm.mode === "new"
                                                    ? qsTr("Create folder") : qsTr("Save")
                                                contentItem: Glyph {
                                                    source: "qrc:/workspace/icons/check.svg"
                                                    width: 18
                                                    height: 18
                                                    tint: page.iconBaseColor
                                                }
                                                background: Rectangle {
                                                    radius: 8
                                                    color: parent.hovered && parent.enabled
                                                        ? page.colors["sidebar-item-hover"]
                                                        : "transparent"
                                                    border.color: page.colors["border-subtle"]
                                                }
                                                onClicked: page.submitFolderForm(folderFormInput.text)
                                            }
                                            Button {
                                                objectName: "mailFolderFormCancel-" + mailbox.modelData.account
                                                Layout.preferredWidth: 32
                                                Layout.preferredHeight: 32
                                                Layout.alignment: Qt.AlignVCenter
                                                padding: 0
                                                enabled: !page.folderPendingNow
                                                Accessible.name: qsTr("Cancel")
                                                contentItem: Glyph {
                                                    source: "qrc:/workspace/icons/close.svg"
                                                    width: 18
                                                    height: 18
                                                    tint: page.iconBaseColor
                                                }
                                                background: Rectangle {
                                                    radius: 8
                                                    color: parent.hovered && parent.enabled
                                                        ? page.colors["sidebar-item-hover"]
                                                        : "transparent"
                                                    border.color: page.colors["border-subtle"]
                                                }
                                                onClicked: page.closeFolderForm()
                                            }
                                        }
                                        // The reference focuses the field when the
                                        // form opens and prefills a rename target.
                                        onVisibleChanged: if (visible) {
                                            folderFormInput.text = page.folderForm.initial
                                            folderFormInput.forceActiveFocus(Qt.OtherFocusReason)
                                        }
                                        // #1269: re-targeting (create -> rename, or
                                        // rename -> rename) inside this same group keeps
                                        // the Column visible, so onVisibleChanged alone
                                        // leaves the previous target's text in the field
                                        // and one Save renames the new target with the
                                        // carried value. Re-initialize on every
                                        // folderForm (re)assignment this group owns;
                                        // when the assignment also opens the form, this
                                        // handler and onVisibleChanged converge on the
                                        // same value in either evaluation order.
                                        Connections {
                                            target: page
                                            function onFolderFormChanged() {
                                                const form = page.folderForm
                                                if (!folderFormColumn.visible
                                                    || form.account !== mailbox.modelData.account
                                                    || form.mode.length === 0)
                                                    return
                                                folderFormInput.text = form.initial
                                                folderFormInput.forceActiveFocus(Qt.OtherFocusReason)
                                            }
                                        }
                                    }
                                    // New folder button (reference :369-387):
                                    // h-42 ghost, plus-20 leading icon, text-secondary;
                                    // read-only mode keeps it visible but disabled.
                                    Button {
                                        id: newFolderButton
                                        objectName: "mailNewFolderButton-" + mailbox.modelData.account
                                        width: parent.width
                                        height: 42 // h-[42px]!
                                        // #1569: the trailing connect row reuses
                                        // the empty-account fallback modelData,
                                        // whose guards would otherwise match -
                                        // the row shows the connect action only.
                                        visible: !mailbox.isConnectRow
                                            && (page.folderForm.account !== mailbox.modelData.account
                                                || page.folderForm.mode.length === 0)
                                        enabled: !page.folderPendingNow && page.folderCrudEnabled
                                        padding: 0
                                        leftPadding: 12
                                        rightPadding: 12
                                        Accessible.name: qsTr("New folder")
                                        contentItem: RowLayout {
                                            spacing: 8
                                            Glyph {
                                                source: "qrc:/workspace/icons/plus.svg"
                                                Layout.preferredWidth: 20
                                                Layout.preferredHeight: 20
                                                tint: page.colors["text-secondary"]
                                                Layout.alignment: Qt.AlignVCenter
                                            }
                                            Text {
                                                text: qsTr("New folder")
                                                textFormat: Text.PlainText
                                                font.pixelSize: 14
                                                color: page.colors["text-secondary"]
                                                Layout.fillWidth: true
                                            }
                                        }
                                        background: Rectangle {
                                            radius: 8
                                            color: newFolderButton.hovered && newFolderButton.enabled
                                                ? page.colors["sidebar-item-hover"]
                                                : "transparent"
                                        }
                                        onClicked: page.beginFolderForm(
                                            mailbox.modelData.account, "new", "", "", newFolderButton)
                                    }
                                }
                                // #1225 pending + error lines (reference :406-415):
                                // px-3 py-1 text-sm, status under the folder list,
                                // alert hidden while the delete dialog owns the error.
                                Text {
                                    objectName: "mailFolderPendingLine-" + mailbox.modelData.account
                                    visible: page.folderPendingNow
                                        && page.folderOpAccount === mailbox.modelData.account
                                        && !mailbox.isConnectRow
                                    width: parent ? parent.width : 0
                                    leftPadding: 12
                                    rightPadding: 12
                                    topPadding: 4
                                    bottomPadding: 4
                                    text: qsTr("Applying changes…")
                                    textFormat: Text.PlainText
                                    font.pixelSize: 14
                                    color: page.colors["text-secondary"]
                                    Accessible.role: Accessible.StatusBar
                                    Accessible.name: text
                                }
                                Text {
                                    objectName: "mailFolderErrorLine-" + mailbox.modelData.account
                                    visible: page.folderErrorNow.length > 0
                                        && !mailFolderDeleteDialog.opened
                                        && page.folderOpAccount === mailbox.modelData.account
                                        && !mailbox.isConnectRow
                                    width: parent ? parent.width : 0
                                    leftPadding: 12
                                    rightPadding: 12
                                    topPadding: 4
                                    bottomPadding: 4
                                    text: page.folderErrorNow
                                    textFormat: Text.PlainText
                                    wrapMode: Text.Wrap
                                    font.pixelSize: 14
                                    color: page.dangerColor
                                    Accessible.role: Accessible.AlertMessage
                                    Accessible.name: text
                                }
                                // #1569 reference mail-session-page.ui.tsx:443-452
                                // + mail-sidebar.ui.tsx:643 (workspace_ui
                                // 6e5392e2): with mailboxes connected a single
                                // ghost "Connect mailbox" trails the account
                                // groups inside the rail scroller - h-[42px]
                                // justify-start ghost, text-secondary, plus-20
                                // leading icon (the newFolderButton is the
                                // shipped twin of that reference shape). It
                                // opens the #1257 dialog; the dialog restores
                                // focus back here (Escape contract :522), and
                                // keyboard focus reveals it in the viewport at
                                // the 700x600 minimum window size. The row is
                                // LOADER-gated on isConnectRow so the object
                                // handle exists exactly once - every delegate
                                // would otherwise instantiate a (hidden) twin
                                // and the first-match visual-tree lookup would
                                // hit the hidden one.
                                Loader {
                                    width: parent ? parent.width : 0
                                    height: item ? item.height : 0
                                    active: mailbox.isConnectRow
                                    sourceComponent: Button {
                                        id: sidebarConnectButton
                                        objectName: "mailSidebarConnectButton"
                                        // #1569 fix round (exordy finding
                                        // 4903406458): the row is folder-derived
                                        // and stays visible while the account
                                        // catalog loads or after it failed, but
                                        // the store rejects a connect then -
                                        // the action waits for a usable catalog
                                        // instead of opening a dialog that can
                                        // not complete (the store additionally
                                        // answers guard rejections with a
                                        // verdict for any race that remains).
                                        // #1569 round 2: a store that is not
                                        // open (local-folder-only pages) can
                                        // not accept a connect either.
                                        enabled: !page.accountCatalogLoading
                                                && !page.accountCatalogFailed
                                                && page.accountStoreOpen
                                        width: parent ? parent.width : 0
                                        height: 42 // h-[42px]!
                                        padding: 0
                                        leftPadding: 12
                                        rightPadding: 12
                                        text: qsTr("Connect mailbox")
                                        Accessible.name: text
                                        onActiveFocusChanged:
                                            if (activeFocus)
                                                page.revealStopInFolderScroll(sidebarConnectButton)
                                        contentItem: RowLayout {
                                            spacing: 8
                                            Glyph {
                                                source: "qrc:/workspace/icons/plus.svg"
                                                Layout.preferredWidth: 20
                                                Layout.preferredHeight: 20
                                                tint: page.colors["text-secondary"]
                                                Layout.alignment: Qt.AlignVCenter
                                            }
                                            Text {
                                                text: sidebarConnectButton.text
                                                textFormat: Text.PlainText
                                                font.pixelSize: 14
                                                color: page.colors["text-secondary"]
                                                Layout.fillWidth: true
                                            }
                                        }
                                        background: Rectangle {
                                            radius: 8
                                            color: sidebarConnectButton.hovered
                                                ? page.colors["sidebar-item-hover"]
                                                : "transparent"
                                            // #1222 inset 2 px focus ring, matching
                                            // the account header idiom.
                                            border.width: sidebarConnectButton.visualFocus ? 2 : 0
                                            border.color: page.colors.accent
                                        }
                                        onClicked: {
                                            page.connectFocusTarget = sidebarConnectButton
                                            page.connectFocusIsRail = true
                                            connectLoader.active = true
                                        }
                                    }
                                }
                            }
                        }
                        // #1569 round 9 (exordy finding 4909444384): the connect
                        // reconciliation lives in the STORE, not in the modal -
                        // the dialog may be safely dismissed while it waits for
                        // catalog evidence. This rail notice keeps the
                        // unresolved status visible after such a dismissal and
                        // clears itself when a later read settles the attempt
                        // (flag cleared with the verdict) or the store retires
                        // it.
                        Label {
                            objectName: "mailConnectUnresolvedNotice"
                            width: parent ? parent.width - 24 : 0
                            wrapMode: Text.Wrap
                            horizontalAlignment: Text.AlignHCenter
                            font.pixelSize: 12
                            color: page.mutedColor
                            visible: page.accountStore !== null
                                && Boolean(page.accountStore.connectVerificationPending)
                            text: qsTr("Workspace could not confirm whether it added the mailbox.")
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
                visible: !page.reading && page.outboxAccount === ""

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
                        objectName: "mailSelectionCount"
                        visible: page.selecting && selection.count > 0
                        color: page.colors.accent
                        font.pixelSize: 14
                        text: qsTr("Selected messages: %1").arg(selection.count)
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
                            objectName: "mailAllFilter"
                            Layout.preferredWidth: 0
                            text: qsTr("All")
                            selected: !page.unreadOnly
                            // #1247: filters no longer clear the selection -
                            // hidden selections survive and surface through the
                            // hidden-selection notice (mail-list.ui.tsx:163-181).
                            onClicked: page.unreadOnly = false
                        }
                        FilterButton {
                            objectName: "mailUnreadFilter"
                            Layout.preferredWidth: 0
                            text: qsTr("Unread")
                            selected: page.unreadOnly
                            onClicked: page.unreadOnly = true
                        }
                    }
                    // #1473: the reference deleted the Select/Done toggle
                    // (mail-list-toolbar.ui.tsx at 48e49874): selection starts
                    // with the first row checkbox, so the toolbar keeps only
                    // the filters, the select-all-visible checkbox and search.
                    // #1247: square select-all checkbox with the indeterminate
                    // state (mail-list-toolbar.ui.tsx:82-104, mail-list.css:52-62).
                    // #1330: the box is a standard Controls.CheckBox now and
                    // derives its checkState from the selection model itself.
                    RowLayout {
                        spacing: 8
                        visible: !page.outboxAccount
                            && page.selectedFolder?.kind !== "drafts"
                        MailSelectAllCheckbox {
                        }
                        Text {
                            text: qsTr("All")
                            color: page.colors["text-secondary"]
                            font.pixelSize: 14
                            Accessible.ignored: true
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
                        onTextEdited: page.resetSelection(true)
                        // Every text change slides the settle window (the
                        // reference debounces per query change,
                        // mail-list-search.hook.ts:99-104); textChanged (not
                        // textEdited) also covers programmatic clears.
                        onTextChanged: filterDelay.restart()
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
                    // #1248 tune trigger (reference mail-list-toolbar.ui.tsx:120-160):
                    // size-10 ghost button with the 32 px tune glyph; when a menu
                    // filter is active the reference switches to filled + text-accent
                    // and floats a count Badge bg-accent/on-accent at the top end.
                    // Hidden on drafts like the Select button. Plain Item + MouseArea
                    // per the menu-trigger precedent; keyboard-operable via
                    // activeFocusOnTab + Enter/Space.
                    Item {
                        id: mailFilterButton
                        objectName: "mailFilterButton"
                        Layout.preferredWidth: 40
                        Layout.preferredHeight: 38
                        visible: page.selectedFolder?.kind !== "drafts"
                        Accessible.role: Accessible.Button
                        Accessible.name: qsTr("Filters")
                        Accessible.onPressAction: mailFilterMenu.openFromTrigger()
                        activeFocusOnTab: true
                        Keys.onEnterPressed: mailFilterMenu.openFromTrigger()
                        Keys.onReturnPressed: mailFilterMenu.openFromTrigger()
                        Rectangle {
                            anchors.fill: parent
                            radius: 8
                            color: page.menuFilterCount > 0 ? page.colors["card-bg-active"] : "transparent"
                            border.width: mailFilterButton.activeFocus ? 2 : 0
                            border.color: page.colors.accent
                        }
                        Glyph {
                            anchors.centerIn: parent
                            width: 32
                            height: 32
                            source: "qrc:/workspace/icons/tune.svg"
                            tint: page.menuFilterCount > 0 ? page.colors.accent : page.colors["icon-base"]
                        }
                        Rectangle {
                            objectName: "mailFilterBadge"
                            visible: page.menuFilterCount > 0
                            width: 16
                            height: 16
                            radius: 8
                            color: page.colors.accent
                            anchors { top: parent.top; right: parent.right }
                            Text {
                                objectName: "mailFilterBadgeText"
                                anchors.centerIn: parent
                                text: page.menuFilterCount
                                font.pixelSize: 10
                                color: page.colors["on-accent"]
                            }
                        }
                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: mailFilterMenu.openFromTrigger()
                        }
                    }
                }

                // #1247: hidden selections (rows the current filters hide) keep
                // the visibility-dependent bulk actions disabled until the
                // filters change or the selection is cleared.
                Text {
                    objectName: "mailHiddenSelectionNotice"
                    Layout.fillWidth: true
                    visible: page.selecting && selection.hiddenSelectedCount > 0
                    text: qsTr("Selected messages outside the visible list: %1. Change the filters or clear the selection to move or delete messages.").arg(selection.hiddenSelectedCount)
                    wrapMode: Text.WordWrap
                    color: page.textColor
                    font.pixelSize: 14
                }

                NativeMailBatchActions {
                    Layout.fillWidth: true
                    visible: page.selecting
                    mail: page.mail
                    folder: page.selectedFolder
                    selectedRows: page.batchRows
                    hiddenSelected: selection.hiddenSelectedCount > 0
                    colors: page.colors
                    onActionRequested: (action, target) => {
                        page.dispatchBatchAction(action, target);
                    }
                }
                Text {
                    objectName: "mailBatchNotice"
                    Layout.fillWidth: true
                    visible: page.selecting && page.batchNotice.length > 0
                    text: page.batchNotice
                    wrapMode: Text.WordWrap
                    color: page.dangerColor
                    font.pixelSize: 13
                }

                // #1301 (reference mail-list.ui.tsx:459-466 @ad280b0): a
                // text-sm text-text-secondary status line under the toolbar
                // naming the search scope, with the scanned coverage joined
                // by a middot once the local scan settles. The reference
                // splits server-mode wording to the backend scope (tracked
                // in #1321); the native store runs every filter over the
                // cached rows, so an active scan labels the downloaded
                // scope for every filter shape.
                Text {
                    objectName: "mailSearchScopeLine"
                    Layout.fillWidth: true
                    visible: page.searchScopeActive
                    text: page.searchScanSettled && page.mail?.state === "ready"
                        ? qsTr("In downloaded mail from this folder") + " · "
                            + qsTr("Messages checked: %1").arg(page.searchScannedRows)
                        : qsTr("In downloaded mail from this folder")
                    font.pixelSize: 14
                    color: page.mutedColor
                    wrapMode: Text.WordWrap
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
                Text {
                    objectName: "mailReadNotice"
                    // #1473: a failed single-row
                    // read toggle must name itself where the user acted, not
                    // rest silent.
                    Layout.fillWidth: true
                    visible: page.readNotice.length > 0
                    text: page.readNotice
                    font.pixelSize: 13
                    color: page.dangerColor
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
                                        readonly property bool selected: page.selecting
                                            ? selection.contains(modelData.uuid) : page.selectedMessage?.uuid === modelData.uuid
                                        // #1275: reference row fallbacks - blank
                                        // sender renders Unknown sender, blank
                                        // subject No subject (mail-message-row.ui.tsx:29-32).
                                        readonly property string displaySender:
                                            (modelData.sender ?? "").trim().length > 0
                                                ? modelData.sender : qsTr("Unknown sender")
                                        readonly property string displaySubject:
                                            (modelData.subject ?? "").trim().length > 0
                                                ? modelData.subject : qsTr("No subject")
                                        objectName: "mailMessageRow-" + modelData.uuid
                                        width: parent.width
                                        implicitHeight: 48
                                        padding: 12
                                        hoverEnabled: true
                                        Accessible.name: [modelData.sender, modelData.subject].join(", ")
                                        Accessible.checkable: page.selecting && !modelData.draft
                                        Accessible.checked: selected
                                        enabled: page.mail?.state === "ready"
                                        onClicked: {
                                            // #1473: with the checkbox carrying
                                            // selection, the row itself always
                                            // opens the message (reference
                                            // mail-list.ui.tsx onActivateMessage).
                                            // The reader pane is exclusive with
                                            // selection mode (reading requires
                                            // !selecting), so activating while a
                                            // selection is live first drops it
                                            // view-scoped - the same scope as the
                                            // Escape exit, so an in-flight
                                            // single-row read token survives -
                                            // and the clicked row opens at once.
                                            // While a batch is in flight the
                                            // selection is frozen (dispatched-set
                                            // contract), so activation stays
                                            // fully inert: no reset AND no
                                            // selectMessage - arming the reader
                                            // would let the clicked row pop open
                                            // the moment the batch drains the
                                            // selection.
                                            if (page.selecting) {
                                                if (page.batchOperation !== 0)
                                                    return;
                                                page.resetSelection(true);
                                            }
                                            page.mail.selectMessage(modelData.uuid);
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
                                            id: rowGrid
                                            // #1275: reference clamp-grid column model
                                            // (mail-list.css:20-37 at ad280b02: grid
                                            // 0.5rem 2rem clamp(5.5rem,19cqw,16rem)
                                            // minmax(0,1fr) max-content, gap 12,
                                            // subject cap min(22rem,80 pct); the cqw
                                            // container is the list panel) and the
                                            // narrow contract (mail-list.css:69-74:
                                            // container < 36rem -> sender
                                            // clamp(5.5rem,28cqw,10rem), gap 8, preview
                                            // hidden, subject max-width 100 pct).
                                            readonly property real containerWidth:
                                                threadScroll.availableWidth
                                            readonly property bool narrow: containerWidth < 576
                                            readonly property real senderColumnWidth: narrow
                                                ? Math.max(88, Math.min(160, 0.28 * containerWidth))
                                                : Math.max(88, Math.min(256, 0.19 * containerWidth))
                                            spacing: narrow ? 8 : 12
                                            // #1473: the reference read-toggle is a
                                            // 20 x 32 hit area with an 8 px dot at
                                            // left -0.375rem (mail-message-row.ui.tsx:105-131,
                                            // mail-list.css:38-53): filled sidebar-unread
                                            // when unread, a text-muted outlined ring when
                                            // read; aria-label "<readLabel>: <subject>";
                                            // disabled at 0.6 opacity while an action is in
                                            // flight. A click flips the flag without opening
                                            // the message.
                                            Item {
                                                id: readToggle
                                                objectName: "mailRowReadToggle-" + messageRow.modelData.uuid
                                                Layout.preferredWidth: 20
                                                Layout.preferredHeight: 32
                                                Layout.leftMargin: -6
                                // reference left: -0.375rem
                                                // #1473: the store
                                                // refuses row actions on draft rows and while a
                                                // page load is in flight (MailStore::
                                                // applyMessageBatch), so the control mirrors the
                                                // reference presentation instead of inviting a
                                                // silently rejected click: drafts render no dot
                                                // at all (toggleRead is null for draftsView,
                                                // mail-list.ui.tsx:436), pending loads show the
                                                // disabled button.
                                                readonly property bool supported:
                                                    !messageRow.modelData.draft
                                                    && page.selectedFolder?.kind !== "drafts"
                                                readonly property bool actionAvailable:
                                                    supported
                                                    && page.mail?.state === "ready"
                                                    && !page.mail.actionBusy
                                                    && !page.mail.pagePending
                                                enabled: actionAvailable
                                                // #1473: the reference
                                                // toggle is a real <button> - it joins the tab
                                                // chain and Space/Enter activate it (this Qt build
                                                // has no per-item tab order and the delegate row
                                                // is not a tab stop, so the opt-in lives here;
                                                // the ring paints from activeFocus).
                                                activeFocusOnTab: actionAvailable
                                                Accessible.role: Accessible.Button
                                                Accessible.name: (messageRow.modelData.unread
                                                    ? qsTr("Mark as read") : qsTr("Mark as unread"))
                                                    + ": " + messageRow.displaySubject
                                                Accessible.onPressAction: readToggleArea.activateToggle()
                                                Keys.onSpacePressed: (event) => { event.accepted = true; readToggleArea.activateToggle(); }
                                                Keys.onReturnPressed: (event) => { event.accepted = true; readToggleArea.activateToggle(); }
                                                Keys.onEnterPressed: (event) => { event.accepted = true; readToggleArea.activateToggle(); }
                                                Rectangle {
                                                    anchors.centerIn: parent
                                                    width: 8
                                                    height: 8
                                                    radius: 4
                                                    objectName: "mailRowUnreadDot-" + messageRow.modelData.uuid
                                                    visible: readToggle.supported
                                                    // #1250: reference unread dot is
                                                    // bg-sidebar-unread, not badge-bg
                                                    // (mail-message-row.ui.tsx:80) - the tokens
                                                    // only coincide in blue-cold.
                                                    color: messageRow.modelData.unread
                                                        ? page.colors["sidebar-unread"] : "transparent"
                                                    border.width: messageRow.modelData.unread ? 0 : 1
                                                    border.color: page.mutedColor
                                                    opacity: readToggle.actionAvailable ? 1.0 : 0.6
                                                }
                                                Rectangle {
                                                    anchors.fill: parent
                                                    anchors.margins: -2
                                                    radius: 4
                                                    color: "transparent"
                                                    border.width: readToggle.activeFocus ? 1 : 0
                                                    border.color: page.colors.accent
                                                }
                                                MouseArea {
                                                    id: readToggleArea
                                                    anchors.fill: parent
                                                    cursorShape: readToggle.actionAvailable
                                                        ? Qt.PointingHandCursor : Qt.WaitCursor
                                                    onClicked: activateToggle()
                                                    function activateToggle() {
                                                        if (!readToggle.actionAvailable)
                                                            return;
                                                        // #1473: keep
                                                        // the token so a failed request reaches a
                                                        // visible notice instead of a silent 0.
                                                        page.readNotice = "";
                                                        const token = page.mail.applyMessageBatch(
                                                            messageRow.modelData.unread ? "read" : "unread",
                                                            [messageRow.modelData.uuid]);
                                                        if (!token) {
                                                            page.readNotice =
                                                                qsTr("Could not update the message. Try again.");
                                                            return;
                                                        }
                                                        page.readOperation = token;
                                                    }
                                                }
                                            }
                                            // #1473: one 32 px slot shares the avatar and the
                                            // selection checkbox: the checkbox is transparent
                                            // and unclickable until the row is hovered,
                                            // keyboard-focused or selected (mail-list.css:56-86),
                                            // and hides the avatar while revealed; drafts never
                                            // get one (selectable = !draftsView).
                                            Item {
                                                id: avatarSlot
                                                Layout.preferredWidth: 32
                                                Layout.preferredHeight: 32
                                                // #1473: the checkbox
                                                // tracks the SELECTION SET only - the reader's
                                                // open row (messageRow.selected fallback) is not
                                                // a selection and must never render or claim a
                                                // check (reference mail-list.css:69-76 reveals
                                                // on :hover/:focus-within/[data-selected] of the
                                                // selection). #1473:
                                                // selection is inert while a batch OR a page
                                                // request is in flight (`interactive` gates on
                                                // actionBusy and pagePending): neither an
                                                // in-flight batch can gain a member, nor can a
                                                // click land on rows the arriving page is about
                                                // to replace (where it would be quietly dropped
                                                // at the page swap).
                                                readonly property bool selectableRow:
                                                    selection.enabled && !messageRow.modelData.draft
                                                readonly property bool interactive:
                                                    selectableRow && !page.mail.actionBusy
                                                    && !page.mail.pagePending
                                                readonly property bool selectedRow:
                                                    selection.contains(messageRow.modelData.uuid)
                                                readonly property bool checkboxRevealed:
                                                    selectableRow
                                                    && (messageRow.hovered || messageRow.visualFocus
                                                        || readToggle.activeFocus || selectBox.activeFocus
                                                        || selectedRow)
                                                MailRowAvatar {
                                                    anchors.fill: parent
                                                    objectName: "mailRowAvatar-" + messageRow.modelData.uuid
                                                    sender: messageRow.displaySender
                                                    visible: !avatarSlot.checkboxRevealed
                                                }
                                                Rectangle {
                                                    id: selectBox
                                                    anchors.centerIn: parent
                                                    width: 16
                                                    height: 16
                                                    objectName: "mailMessageCheckbox-" + messageRow.modelData.uuid
                                                    // #1473: keyboard
                                                    // operability mirrors the reference <input>
                                                    // (mail-list.css:62-66: opacity 0 but still
                                                    // focusable; :focus-within reveals it). The
                                                    // control stays in the tab chain and paints
                                                    // through opacity; `revealed` is the test
                                                    // seam, the MouseArea mirrors
                                                    // pointer-events: none while hidden.
                                                    readonly property bool revealed:
                                                        avatarSlot.checkboxRevealed
                                                    opacity: avatarSlot.checkboxRevealed ? 1.0 : 0.0
                                                    activeFocusOnTab: avatarSlot.interactive
                                                    radius: 3
                                                    color: avatarSlot.selectedRow ? page.colors.accent : "transparent"
                                                    border.color: avatarSlot.selectedRow ? page.colors.accent : page.mutedColor
                                                    Accessible.role: Accessible.CheckBox
                                                    Accessible.name: qsTr("Select %1").arg(messageRow.displaySubject)
                                                    Accessible.checkable: true
                                                    Accessible.checked: avatarSlot.selectedRow
                                                    Accessible.onToggleAction: selectBox.toggleRow()
                                                    Keys.onSpacePressed: (event) => { event.accepted = true; selectBox.toggleRow(); }
                                                    Keys.onReturnPressed: (event) => { event.accepted = true; selectBox.toggleRow(); }
                                                    Keys.onEnterPressed: (event) => { event.accepted = true; selectBox.toggleRow(); }
                                                    function toggleRow() {
                                                        if (!avatarSlot.interactive)
                                                            return;
                                                        selection.toggle(messageRow.modelData.uuid);
                                                    }
                                                    Glyph {
                                                        anchors.fill: parent
                                                        anchors.margins: 2
                                                        visible: avatarSlot.selectedRow
                                                        source: "qrc:/workspace/icons/check.svg"
                                                        tint: page.colors["on-accent"]
                                                    }
                                                    Rectangle {
                                                        anchors.fill: parent
                                                        anchors.margins: -4
                                                        radius: 5
                                                        color: "transparent"
                                                        border.width: selectBox.activeFocus ? 1 : 0
                                                        border.color: page.colors.accent
                                                    }
                                                    MouseArea {
                                                        anchors.fill: parent
                                                        anchors.margins: -8 // reference 32 x 32 hit area
                                                        // #1473: the hit area stays
                                                        // click-accepting while a batch or a
                                                        // page request is in flight - inert
                                                        // means toggleRow discards the click,
                                                        // not that the pointer falls through to
                                                        // the row delegate (which would drop
                                                        // the selection and open the message).
                                                        enabled: avatarSlot.checkboxRevealed
                                                        onClicked: selectBox.toggleRow()
                                                    }
                                                }
                                            }
                                            MailRowText {
                                                id: rowSenderColumn
                                                objectName: "mailMessageSender-" + messageRow.modelData.uuid
                                                Layout.preferredWidth: rowGrid.senderColumnWidth
                                                text: messageRow.displaySender
                                            }
                                            Item {
                                                id: rowBody
                                                objectName: "mailRowBody-" + messageRow.modelData.uuid
                                                Layout.fillWidth: true
                                                Layout.minimumWidth: 0
                                                Layout.preferredHeight: 20
                                                // #1275: reference subject/preview body
                                                // (mail-message-row.ui.tsx .mail-message-body,
                                                // gap 8) - subject is capped at
                                                // min(352 px, 80 pct) of this column.
                                                RowLayout {
                                                    anchors.fill: parent
                                                    spacing: 8
                                                    MailRowText {
                                                        objectName: "mailMessageSubject-" + messageRow.modelData.uuid
                                                        Layout.maximumWidth: rowGrid.narrow
                                                            ? rowBody.width
                                                            : Math.min(352, 0.8 * rowBody.width)
                                                        text: messageRow.displaySubject
                                                    }
                                                    MailRowText {
                                                        objectName: "mailMessageSnippet-" + messageRow.modelData.uuid
                                                        Layout.fillWidth: true
                                                        visible: !rowGrid.narrow
                                                        text: messageRow.modelData.snippet
                                                        color: page.mutedColor
                                                        font.weight: Font.Normal
                                                    }
                                                }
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
                                        // #1277: reference star toggle (see
                                        // docs/NATIVE_DESKTOP_MAIL_ROW_STAR.md):
                                        // 28x28 control occupying the flags-cell
                                        // left per the source calc (mail-list.css:39-46:
                                        // the control ends 56 - 28 = 28 px inside the
                                        // sender column; #1277 shipped a 16 px inset,
                                        // corrected in #1246 because the thread badge
                                        // needs the same cell - see
                                        // docs/NATIVE_DESKTOP_MAIL_THREAD_BADGE.md),
                                        // 24 px glyph, accent when starred;
                                        // opacity-0 until hover/focus while unset;
                                        // aria-pressed maps to Accessible
                                        // checkable/checked; a Spinner replaces
                                        // the glyph while the flag request is in
                                        // flight; rows the list cannot star (native:
                                        // drafts) carry the read-only 28 px span
                                        // (mail-message-row.ui.tsx:135-142).
                                        Item {
                                            id: starCell
                                            readonly property var rowModel: messageRow.modelData
                                            readonly property bool starred: !!rowModel.starred
                                            readonly property bool pending:
                                                page.starPendingUuid === rowModel.uuid
                                            readonly property bool readOnly: !!rowModel.draft
                                            objectName: "mailRowStar-" + rowModel.uuid
                                            width: 28
                                            height: 28
                                            x: rowGrid.x + rowSenderColumn.x + rowSenderColumn.width - 56
                                            y: (messageRow.height - 28) / 2
                                            opacity: (starCell.starred || starCell.pending
                                                || messageRow.hovered || starCell.activeFocus
                                                || messageRow.visualFocus) ? 1.0 : 0.0
                                            activeFocusOnTab: !starCell.readOnly
                                            Accessible.role: starCell.readOnly
                                                ? Accessible.StaticText : Accessible.Button
                                            Accessible.name: starCell.readOnly
                                                ? qsTranslate("MailRowStar", "Starred")
                                                : (starCell.starred
                                                   ? qsTr("Unstar %1").arg(messageRow.displaySubject)
                                                   : qsTr("Star %1").arg(messageRow.displaySubject))
                                            Accessible.checkable: !starCell.readOnly
                                            Accessible.checked: starCell.starred
                                            Glyph {
                                                objectName: "mailRowStarGlyph-" + starCell.rowModel.uuid
                                                anchors.centerIn: parent
                                                width: 24
                                                height: 24
                                                visible: !starCell.pending
                                                source: starCell.starred
                                                    ? "qrc:/workspace/icons/star.svg"
                                                    : "qrc:/workspace/icons/star_outline.svg"
                                                tint: starCell.starred
                                                    ? page.colors.accent : page.colors["text-primary"]
                                            }
                                            BusyIndicator {
                                                objectName: "mailRowStarPending-" + starCell.rowModel.uuid
                                                anchors.centerIn: parent
                                                width: 16
                                                height: 16
                                                running: starCell.pending
                                                visible: starCell.pending
                                            }
                                            MouseArea {
                                                anchors.fill: parent
                                                enabled: !starCell.readOnly
                                                onClicked: page.toggleStar(starCell.rowModel)
                                            }
                                            Keys.onSpacePressed: {
                                                if (!starCell.readOnly)
                                                    page.toggleStar(starCell.rowModel)
                                            }
                                            Keys.onReturnPressed: {
                                                if (!starCell.readOnly)
                                                    page.toggleStar(starCell.rowModel)
                                            }
                                        }
                                        // #1246: thread-count badge (see
                                        // docs/NATIVE_DESKTOP_MAIL_THREAD_BADGE.md):
                                        // reference flags-cell badge
                                        // (mail-message-row.ui.tsx:88-96) rendered only
                                        // for threadCount > 1 - 24 px pill (h-6 rounded-
                                        // full), min width 24 (min-w-6), 8 px inline
                                        // (px-2), 12 px medium label (text-xs),
                                        // bg-card-bg-active + text-text-primary, flush
                                        // with the sender column right edge (flags cell
                                        // justify-end). The shipping wire DTO carries no
                                        // thread field, so like the reference it stays
                                        // hidden on real traffic (defensive parse in
                                        // mail-store.cpp).
                                        Rectangle {
                                            id: threadBadge
                                            readonly property int threadCount:
                                                Number(messageRow.modelData.threadCount) || 0
                                            objectName: "mailThreadBadge-" + messageRow.modelData.uuid
                                            visible: threadCount > 1
                                            width: Math.max(24, threadBadgeText.implicitWidth + 16)
                                            height: 24
                                            radius: 12
                                            color: page.colors["card-bg-active"]
                                            x: rowGrid.x + rowSenderColumn.x + rowSenderColumn.width - width
                                            y: (messageRow.height - height) / 2
                                            Accessible.role: Accessible.StaticText
                                            Accessible.name: threadBadgeText.text
                                            Text {
                                                id: threadBadgeText
                                                objectName: "mailThreadBadgeText-" + messageRow.modelData.uuid
                                                anchors.centerIn: parent
                                                text: String(threadBadge.threadCount)
                                                textFormat: Text.PlainText
                                                font.pixelSize: 12
                                                font.weight: Font.Medium
                                                color: page.colors["text-primary"]
                                            }
                                        }
                                    }
                                }
                            }

                            Item {
                                objectName: "mailListTruncatedNotice"
                                // #1036: the page budget stopped the traversal, so the visible
                                // rows are only a partial view. #1249: the reference renders
                                // this gap as the scroll-end continuation status
                                // (mail-list.ui.tsx:294-302, key mail.list.gap).
                                visible: page.mail && page.mail.state === "ready" && page.mail.listTruncated
                                    && !page.continuationLoading
                                Layout.fillWidth: true
                                Layout.topMargin: 8
                                implicitHeight: truncatedNoticeText.implicitHeight
                                Text {
                                    id: truncatedNoticeText
                                    objectName: "mailListTruncatedNoticeText"
                                    width: parent ? parent.width : 0
                                    text: qsTr("Some messages have yet to be loaded.")
                                    horizontalAlignment: Text.AlignHCenter
                                    font.pixelSize: 12
                                    wrapMode: Text.WordWrap
                                    color: page.mutedColor
                                    Accessible.role: Accessible.StaticText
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
                                    // #1312: the copy is keyed off ALL active
                                    // predicates (searchScopeActive), not the
                                    // localFiltering load-mode flag - a Starred
                                    // or Has-attachments filter that empties the
                                    // current page must not claim the folder is
                                    // empty; that copy is reserved for the
                                    // genuinely empty unfiltered folder.
                                    text: page.searchScopeActive ? qsTr("No matching messages") : qsTr("This folder is empty")
                                }
                            }
                        }
                    }
                    // #1473: reference FloatingLoadingOverlay top-right
                    // (mail-list.ui.tsx:370-390): while rows are visible and a page
                    // continuation is in flight, a floating spinner + label replaces the
                    // removed inline boundary text. The label follows the reference:
                    // the gap copy wins while a page gap precedes. Native has no
                    // row-visible background refresh state - a folder refresh renders
                    // the full mailLoadingState cover - so the refreshing leg of the
                    // reference condition has no distinct native state to mirror.
                    Row {
                        objectName: "mailListBusyOverlay"
                        anchors.top: parent.top
                        anchors.right: parent.right
                        anchors.margins: 8
                        spacing: 8
                        z: 2
                        visible: page.continuationLoading
                            && (page.displayedMessages?.length ?? 0) > 0
                        BusyIndicator {
                            objectName: "mailListBusyOverlaySpinner"
                            running: parent.visible
                            anchors.verticalCenter: parent.verticalCenter
                        }
                        Text {
                            objectName: "mailListBusyOverlayText"
                            anchors.verticalCenter: parent.verticalCenter
                            text: page.mail?.listTruncated
                                ? qsTr("Some messages have yet to be loaded.")
                                : qsTr("Loading more messages…")
                            font.pixelSize: 12
                            color: page.mutedColor
                            Accessible.role: Accessible.StaticText
                        }
                    }
                    Rectangle {
                        objectName: "mailLoadingState"
                        id: loadingStateRect
                        anchors.fill: parent
                        visible: page.mail?.state === "loading"
                        color: page.color
                        // #1249: the reference pairs the spinner with a status line
                        // (mail-list.ui.tsx:249-264, key mail.list.loading).
                        Column {
                            anchors.centerIn: parent
                            spacing: 8
                            BusyIndicator {
                                anchors.horizontalCenter: parent.horizontalCenter
                                running: loadingStateRect.visible
                            }
                            Text {
                                objectName: "mailLoadingText"
                                anchors.horizontalCenter: parent.horizontalCenter
                                text: qsTr("Loading messages…")
                                color: page.mutedColor
                                font.pixelSize: 14
                            }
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
                                objectName: "mailErrorText"
                                // #1249: reference wording (mail-list.ui.tsx:249-266, key mail.list.loadError).
                                text: qsTr("Could not load messages.")
                                font.pixelSize: 14
                                color: page.textColor
                                Accessible.role: Accessible.AlertMessage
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
                RowLayout {
                    Layout.fillWidth: true
                    visible: pageErrorLabel.text.length > 0
                    Text {
                        id: pageErrorLabel
                        Layout.fillWidth: true
                        text: page.mail?.pageError ?? ""
                        color: page.dangerColor
                        wrapMode: Text.Wrap
                        Accessible.role: Accessible.AlertMessage
                    }
                    FilterButton {
                        objectName: "mailPageRetry"
                        Layout.fillWidth: false
                        text: qsTr("Retry")
                        onClicked: page.mail.refresh()
                    }
                }
                RowLayout {
                    objectName: "mailPagination"
                    Layout.alignment: Qt.AlignRight
                    Layout.bottomMargin: 12
                    spacing: 8
                    visible: page.mail?.state === "ready" && (!page.localFiltering || page.serverPaged)
                        && (page.pageNumber > 1 || page.mail.pageHasNext)
                    FilterButton {
                        objectName: "mailPreviousPage"
                        text: qsTr("Previous page")
                        enabled: page.mail.pageHasPrevious && !page.mail.pagePending && !page.mail.actionBusy
                        onClicked: {
                            page.resetSelection();
                            page.mail.previousPage();
                        }
                    }
                    Text {
                        objectName: "mailPageNumber"
                        text: qsTr("Page %1").arg(page.pageNumber)
                        color: page.textColor
                        font.pixelSize: 14
                    }
                    FilterButton {
                        objectName: "mailNextPage"
                        text: qsTr("Next page")
                        enabled: page.mail.pageHasNext && !page.mail.pagePending && !page.mail.actionBusy
                        onClicked: {
                            page.resetSelection();
                            page.mail.nextPage();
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
                onResponseRequested: draft => {
                    page.openCompose(draft);
                }
                onEditDraftRequested: draft => {
                    page.openCompose(draft);
                }
                onAttachmentDownloadRequested: (message, attachment) => {
                    if (message && attachment)
                        page.mail.downloadAttachment(String(message.uuid), attachment);
                }
                unavailableFileUuids: page.attachmentUnavailableSnapshot
            }

            // #1370: the outbox occupies the list slot while an account's
            // outbox is selected (reference mail-session-page.ui.tsx listState
            // slot @ad280b0). Dormant: pure local state, zero HTTP.
            // Loader (not visible:) because a list subtree incubated while
            // hidden never gets laid out in Qt 6.10 (#879 lesson).
            Loader {
                anchors.fill: parent
                active: page.outboxAccount !== ""
                sourceComponent: Component {
                    NativeMailOutboxSection {
                        mail: page.mail
                        account: page.outboxAccount
                        colors: page.colors
                        mailboxLabel: page.outboxMailboxLabel
                        loading: page.outboxLoading
                        error: page.outboxError
                        canRetry: true
                        onRetryRequested: page.outboxError = false
                    }
                }
            }
        }
    }

    // #1609 (docs/NATIVE_DESKTOP_MAIL_SIDEBAR_RESIZE.md): folders-panel
    // resize handle cloned from the reference shared Sidebar
    // (sidebar.ui.tsx): 8 px wide, straddling the panel's inner edge by 4 px,
    // col-resize cursor, slider semantics, and a 2 px accent indicator that
    // lights on hover/press/focus - the same shape the calendar lanes shipped
    // (#1478), with the mail bounds. Declared as a late child so its tab stop
    // sits after every pinned mail-page control, and z above the columns so
    // the edge stays grabbable over the list.
    component MailPanelResizeHandle: MouseArea {
        id: handle
        required property real currentWidth
        required property var resizeTo           // JS(value) writing a persisted width
        width: 8
        y: 4                                     // mailColumnsRow anchors.topMargin
        height: Math.max(0, page.height - 4)
        z: 10
        cursorShape: Qt.ColResizeCursor
        hoverEnabled: true
        focusPolicy: Qt.TabFocus
        activeFocusOnTab: true
        Accessible.role: Accessible.Slider
        Accessible.name: qsTr("Resize mail folders panel")
        // Qt 6.10 Quick's Accessible attached type has no value-range
        // properties (same deviation as the calendar handles, #1478), so the
        // slider role and name are the portable part; the live width stays
        // readable through page.folderPanelWidth.
        property real startX: 0
        property real startWidth: 0
        onPressed: mouse => {
            startX = mapToItem(page, mouse.x, 0).x
            startWidth = currentWidth
            forceActiveFocus()
        }
        onPositionChanged: mouse => {
            if (!pressed)
                return
            resizeTo(startWidth + (mapToItem(page, mouse.x, 0).x - startX))
        }
        Keys.onPressed: event => {
            const step = event.modifiers & Qt.ShiftModifier ? 40 : 16
            if (event.key === Qt.Key_Right)
                resizeTo(currentWidth + step)
            else if (event.key === Qt.Key_Left)
                resizeTo(currentWidth - step)
            else if (event.key === Qt.Key_Home)
                resizeTo(page.panelMinimum)
            else if (event.key === Qt.Key_End)
                resizeTo(page.panelMaximum)
            else
                return
            event.accepted = true
        }
        Rectangle {
            // Reference after: indicator - 2 px accent bar inset 12 px from
            // top and bottom, opacity 0 -> 1 on hover/press/focus-visible.
            width: 2
            y: 12
            height: Math.max(0, parent.height - 24)
            anchors.horizontalCenter: parent.horizontalCenter
            radius: 1
            color: page.colors["accent"]
            opacity: handle.containsMouse || handle.pressed || handle.activeFocus ? 1 : 0
            Behavior on opacity { NumberAnimation { duration: 120 } }
        }
    }

    MailPanelResizeHandle {
        objectName: "mailSidebarResizeHandle"
        x: page.folderPanelWidth - 4
        currentWidth: page.folderPanelWidth
        resizeTo: function (value) {
            if (page.preferences)
                page.preferences.mailSidebarPreferredWidth = page.clampPanelWidth(value)
        }
    }

    // #1241: the reader card flow (mail-reader-props.hook.ts:112-173). The
    // snapshot mirrors the store's per-message 403/404 set so the card error
    // variant and the toast follow the reference texts; other failures only
    // raise the retry toast and keep the card clickable.
    property var attachmentUnavailableSnapshot: []
    function refreshAttachmentUnavailable() {
        page.attachmentUnavailableSnapshot = page.mail
            ? page.mail.unavailableAttachmentUuids(page.mail.selectedMessageUuid)
            : [];
    }
    Connections {
        target: page.mail
        function onMailChanged() { page.refreshAttachmentUnavailable(); }
        function onAttachmentStatesChanged() { page.refreshAttachmentUnavailable(); }
        function onAttachmentDownloadFinished(messageUuid, success, failureKind) {
            if (success || String(messageUuid) !== String(page.mail?.selectedMessageUuid ?? ""))
                return;
            attachmentToastText.text = failureKind === 1
                ? qsTr("Attachment unavailable")
                : qsTr("Couldn't download the attachment. Try again.");
            attachmentToast.open();
        }
    }
    Popup {
        id: attachmentToast
        objectName: "mailAttachmentToast"
        parent: Overlay.overlay
        z: 10000
        x: Overlay.overlay ? Math.round((Overlay.overlay.width - width) / 2) : 0
        y: Overlay.overlay ? Math.round((Overlay.overlay.height - height) / 2) : 0
        padding: 0
        modal: false
        focus: false
        closePolicy: Popup.NoAutoClose
        background: Rectangle {
            radius: 12
            color: page.colors["composer-outer"]
            border.width: 1
            border.color: page.colors["border-subtle"]
        }
        Text {
            id: attachmentToastText
            objectName: "mailAttachmentToastText"
            textFormat: Text.PlainText
            color: page.colors["text-primary"]
            font.pixelSize: 13
            padding: 12
        }
        // The reference toast duration (AppToast default), like the
        // ownStatusErrorTimer pattern in Main.qml.
        Timer {
            interval: 5000
            running: attachmentToast.visible
            onTriggered: attachmentToast.close()
        }
    }

    // #1372: delivery toasts on outgoing attempt transitions
    // (docs/NATIVE_DESKTOP_MAIL_OUTBOX.md "Delivery toasts", reference
    // mail-outgoing-notifications.hook.ts:96-115 @ad280b0). A transition to
    // sent/queued raises a success toast; failed/retryable raise a warning
    // toast carrying the "Open outbox" action, which selects that account's
    // outbox through the #1370 selectOutbox seam. The counter is the test
    // oracle for "exactly one toast per transition" (toasts share surfaces).
    property int mailDeliveryToastCount: 0
    // Shortens the shared display interval so timing witnesses do not wait
    // through the real 5 s default; production keeps the reference AppToast
    // duration and every toast gets its own full interval from the moment it
    // appears.
    property int mailDeliveryToastIntervalMs: 5000
    // Closely spaced transitions QUEUE: a toast that arrives while one is
    // visible waits its turn and then gets its own full display interval -
    // the shared popup is never overwritten while visible. QML `var` identity
    // is not stable across reads, so every mutation writes the array back.
    // The queue carries the transition STATUS, never a translated snapshot:
    // the label below is a qsTr binding, so a language switch retranslates
    // the visible and the queued toasts like every other text on the page.
    property var deliveryToastQueue: []
    property string deliveryToastStatus: ""
    readonly property string deliveryToastLabel: {
        if (deliveryToastStatus === "sent")
            return qsTr("Sent")
        if (deliveryToastStatus === "queued")
            return qsTr("Queued")
        if (deliveryToastStatus === "failed")
            return qsTr("Could not confirm sending")
        if (deliveryToastStatus === "retryable")
            return qsTr("The original draft is ready to retry.")
        return ""
    }
    readonly property bool deliveryToastIsWarning:
        deliveryToastStatus === "failed" || deliveryToastStatus === "retryable"
    function openDeliveryToast(status, account) {
        page.mailDeliveryToastCount += 1
        const queue = page.deliveryToastQueue
        queue.push({status: status, account: account})
        page.deliveryToastQueue = queue
        page.pumpDeliveryToast()
    }
    function pumpDeliveryToast() {
        if (deliveryToast.visible)
            return
        const queue = page.deliveryToastQueue
        if (queue.length === 0)
            return
        const next = queue.shift()
        page.deliveryToastQueue = queue
        page.deliveryToastStatus = next.status
        deliveryToastAction.account = next.account
        deliveryToastAction.visible = next.account.length > 0
        deliveryToast.open()
    }
    Connections {
        target: page.mail
        function onOutgoingAttemptTransitioned(uuid, accountUuid, previousStatus, status) {
            // A fresh attempt has no previous status and never toasts;
            // idempotent writes never arrive (the store filters them).
            if (previousStatus.length === 0)
                return
            if (status === "sent" || status === "queued")
                page.openDeliveryToast(status, "")
            else if (status === "failed" || status === "retryable")
                page.openDeliveryToast(status, accountUuid)
        }
        function onOwnerRetired() {
            // Toasts belong to the mailbox session that raised them: after a
            // project switch a stale warning must not stay able to select the
            // retired account's outbox. Drop the queue first, then close -
            // the close dispatch pumps, and an empty queue keeps it shut.
            page.deliveryToastQueue = []
            deliveryToast.close()
            if (!deliveryToast.visible)
                page.deliveryToastStatus = ""
        }
    }
    Popup {
        id: deliveryToast
        objectName: "mailDeliveryToast"
        parent: Overlay.overlay
        z: 10000
        x: Overlay.overlay ? Math.round((Overlay.overlay.width - width) / 2) : 0
        y: Overlay.overlay ? Math.round((Overlay.overlay.height - height) / 2) : 0
        padding: 0
        modal: false
        focus: false
        closePolicy: Popup.NoAutoClose
        background: Rectangle {
            radius: 12
            color: page.colors["composer-outer"]
            border.width: 1
            border.color: page.colors["border-subtle"]
        }
        Row {
            Text {
                id: deliveryToastText
                objectName: "mailDeliveryToastText"
                textFormat: Text.PlainText
                text: page.deliveryToastLabel
                color: page.deliveryToastIsWarning
                    ? page.colors["danger"] : page.colors["text-primary"]
                font.pixelSize: 13
                padding: 12
            }
            // Reference toast action (label mail.outbox.open); it survives
            // the re-render because the store re-checks scope when invoked,
            // here: only while the page is alive and the account view exists.
            Rectangle {
                id: deliveryToastAction
                objectName: "mailDeliveryToastOpenOutbox"
                property string account: ""
                visible: false
                // Keyboard-operable chip (exo-review #1389): a tab stop with
                // an accessible name; Return/Space activate exactly like the
                // mouse click. A plain Item stops, so the focus cue is the
                // sibling ring below rather than a Control template.
                activeFocusOnTab: true
                Accessible.role: Accessible.Button
                Accessible.name: deliveryToastActionLabel.text
                function activate() {
                    // Selecting the outbox while the mail section is off
                    // screen would show nothing, so the action first asks
                    // the shell to bring the mail section up, then
                    // selects that account's outbox and retires.
                    page.openMailSectionRequested()
                    page.selectOutbox(deliveryToastAction.account)
                    deliveryToast.close()
                }
                Keys.onReturnPressed: activate()
                Keys.onEnterPressed: activate()
                Keys.onSpacePressed: activate()
                width: deliveryToastActionLabel.implicitWidth + 20
                height: deliveryToastActionLabel.implicitHeight + 14
                anchors.verticalCenter: parent.verticalCenter
                radius: 8
                color: page.colors["accent-soft"]
                Text {
                    id: deliveryToastActionLabel
                    anchors.centerIn: parent
                    text: qsTr("Open outbox")
                    color: page.colors["accent"]
                    font.pixelSize: 13
                }
                Rectangle {
                    anchors.fill: parent
                    anchors.margins: -1
                    radius: 9
                    color: "transparent"
                    border.width: 2
                    border.color: page.colors["accent"]
                    visible: deliveryToastAction.activeFocus
                }
                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: deliveryToastAction.activate()
                }
            }
        }
        // Explicit restart per open (not a visibility-bound Timer): the queue
        // can close and reopen the popup inside one change batch, where a
        // `running: visible` binding may coalesce and never restart - each
        // toast must get its OWN full interval from the moment it appears.
        onOpened: deliveryToastTimer.restart()
        onClosed: {
            deliveryToastTimer.stop()
            page.pumpDeliveryToast()
        }
        Timer {
            id: deliveryToastTimer
            interval: page.mailDeliveryToastIntervalMs
            onTriggered: deliveryToast.close()
        }
    }

    component MailRowText: Text {
        textFormat: Text.PlainText
        elide: Text.ElideRight
        color: page.textColor
        font.pixelSize: 14
        font.weight: messageRow.modelData.unread ? Font.DemiBold : Font.Normal
    }

    // #1248: filter dropdown (reference DropdownMenu keepOpenOnSelect: a toggle
    // does NOT close the menu - mail-list-toolbar.ui.tsx:129-146 @ad280b0).
    // Non-checkable ItemDelegates draw the same square checkbox precedent as
    // the row selection box (#1247 mailMessageCheckbox) and flip the filter
    // while the popup stays open; Esc / outside click close it (reference).
    Menu {
        id: mailFilterMenu
        objectName: "mailFilterMenu"
        // #1248 fix: do NOT bind parent. The popup moves itself under the
        // overlay when it opens, so a parent binding (the earlier
        // `Overlay.overlay ?? page` form) re-evaluates against the popup's own
        // parent write and Qt flags it as a `Binding loop detected for
        // property "parent"` warning-as-error at page creation. The parent is
        // resolved imperatively in openFromTrigger(): the real window's
        // overlay when present, the page as fallback for the bare harness.
        width: 200
        topPadding: 5
        bottomPadding: 5
        leftPadding: 1
        rightPadding: 1
        modal: false
        dim: false
        focus: true
        closePolicy: Popup.CloseOnPressOutside | Popup.CloseOnEscape
        background: Rectangle {
            radius: 6
            color: page.colors["bg-elevated"]
            border.color: page.colors["border-subtle"]
        }
        function openFromTrigger() {
            // Resolve the visual parent at open time instead of binding it
            // (see the loop note above): the real window's overlay when
            // present, the page fallback for the bare test harness.
            const overlay = Overlay.overlay
            if (overlay)
                mailFilterMenu.parent = overlay
            else if (!mailFilterMenu.parent)
                mailFilterMenu.parent = page
            // Reference dropdown anchor: opens under the trigger, align end, sideOffset 4.
            const host = mailFilterMenu.parent
            const local = mailFilterButton.mapToItem(host, 0, mailFilterButton.height + 4)
            x = Math.max(0, Math.min(local.x + mailFilterButton.width - width, host.width - width))
            y = Math.min(local.y, host.height - height)
            mailFilterMenu.popup()
        }
        ItemDelegate {
            id: starredFilterRow
            objectName: "mailFilterStarredRow"
            width: mailFilterMenu.availableWidth
            height: 34
            leftPadding: 10
            rightPadding: 10
            hoverEnabled: true
            Accessible.checkable: true
            Accessible.checked: page.starredOnly
            contentItem: RowLayout {
                spacing: 8
                Rectangle {
                    objectName: "mailFilterStarredCheck"
                    Layout.preferredWidth: 16
                    Layout.preferredHeight: 16
                    radius: 3
                    color: page.starredOnly ? page.colors.accent : "transparent"
                    border.width: 1
                    border.color: page.starredOnly ? page.colors.accent : page.mutedColor
                    Glyph {
                        anchors.fill: parent
                        anchors.margins: 2
                        visible: page.starredOnly
                        source: "qrc:/workspace/icons/check.svg"
                        tint: page.colors["on-accent"]
                    }
                }
                Text {
                    Layout.fillWidth: true
                    text: qsTr("Starred")
                    font.pixelSize: 13
                    color: page.textColor
                    verticalAlignment: Text.AlignVCenter
                }
            }
            background: Rectangle {
                color: starredFilterRow.hovered ? page.colors["card-bg-active"] : "transparent"
            }
            onClicked: {
                page.starredOnly = !page.starredOnly
                page.resetSelection(true)
            }
        }
        ItemDelegate {
            id: attachmentsFilterRow
            objectName: "mailFilterAttachmentsRow"
            width: mailFilterMenu.availableWidth
            height: 34
            leftPadding: 10
            rightPadding: 10
            hoverEnabled: true
            Accessible.checkable: true
            Accessible.checked: page.attachmentsOnly
            contentItem: RowLayout {
                spacing: 8
                Rectangle {
                    objectName: "mailFilterAttachmentsCheck"
                    Layout.preferredWidth: 16
                    Layout.preferredHeight: 16
                    radius: 3
                    color: page.attachmentsOnly ? page.colors.accent : "transparent"
                    border.width: 1
                    border.color: page.attachmentsOnly ? page.colors.accent : page.mutedColor
                    Glyph {
                        anchors.fill: parent
                        anchors.margins: 2
                        visible: page.attachmentsOnly
                        source: "qrc:/workspace/icons/check.svg"
                        tint: page.colors["on-accent"]
                    }
                }
                Text {
                    Layout.fillWidth: true
                    text: qsTr("Has attachments")
                    font.pixelSize: 13
                    color: page.textColor
                    verticalAlignment: Text.AlignVCenter
                }
            }
            background: Rectangle {
                color: attachmentsFilterRow.hovered ? page.colors["card-bg-active"] : "transparent"
            }
            onClicked: {
                page.attachmentsOnly = !page.attachmentsOnly
                page.resetSelection(true)
            }
        }
    }

    // #1330: standard Controls.CheckBox with a custom accent indicator (the
    // house pattern of Main.qml's ownStatusAway) replaces the hand-rolled
    // Item+MouseArea surrogate: toggle semantics, hover, focus ring, keyboard
    // activation (Space native, Return via AbstractButton's Enter-or-Space
    // activation) and the CheckBox accessibility role come from the shared
    // control. Reference: square 16 px indicator; checked/indeterminate fill
    // accent, the indeterminate dash is on-accent 8 x 2 px (mail-list.css:52-62,
    // shared/ui/checkbox/checkbox.css:25-30).
    component MailSelectAllCheckbox: CheckBox {
        id: selectAllBox
        objectName: "mailSelectAllCheckbox"
        // Tri-state read kept as bools for the selection contract witnesses.
        readonly property bool indeterminate: checkState === Qt.PartiallyChecked
        // Qt 6.10 Basic keeps the indicator out of implicitWidth for a
        // label-less control, so pin the 16 x 16 box explicitly.
        width: 16
        height: 16
        padding: 0
        spacing: 0
        hoverEnabled: true
        activeFocusOnTab: true
        enabled: selection.visibleCount > 0 && !page.mail.actionBusy && !page.mail.pagePending
        // The model is the only state authority. A plain click would let the
        // control self-toggle checkState (C++ write) to a state the model
        // may never reach - at the 50-id limit a select-all is a no-op and
        // a self-toggled Checked would stick. Qt's nextCheckState callback
        // (QQuickCheckBox QJSValue property) replaces the default state
        // cycle, so every click resolves to the model-derived state
        // instead - including a no-op click, which "toggles" back to the
        // same indeterminate value. The binding below only re-derives on
        // real model changes.
        checkState: selection.allVisibleSelected ? Qt.Checked
            : (selection.someVisibleSelected ? Qt.PartiallyChecked : Qt.Unchecked)
        nextCheckState: function() {
            return selection.allVisibleSelected ? Qt.Checked
                : (selection.someVisibleSelected ? Qt.PartiallyChecked : Qt.Unchecked);
        }
        Accessible.name: qsTr("Select all visible messages")
        // `clicked` fires once per mouse press and per native Space activation
        // on AbstractButton; Return has no native activation, so it is wired
        // explicitly (the keyboard-only contract of #1247).
        onClicked: selection.toggleVisibleSelection()
        Keys.onReturnPressed: { selection.toggleVisibleSelection(); event.accepted = true }
        indicator: Rectangle {
            anchors.verticalCenter: parent.verticalCenter
            width: 16
            height: 16
            radius: 4
            color: selectAllBox.enabled
                ? (selectAllBox.checked || selectAllBox.indeterminate ? page.colors.accent : "transparent")
                : page.colors["border-subtle"]
            border.width: 2
            border.color: selectAllBox.activeFocus || selectAllBox.checked || selectAllBox.indeterminate
                || selectAllBox.hovered
                ? page.colors.accent : page.colors["border-subtle"]
            Rectangle {
                anchors.centerIn: parent
                width: 8
                height: 2
                radius: 1
                color: page.colors["on-accent"]
                visible: selectAllBox.indeterminate
            }
            Text {
                anchors.centerIn: parent
                visible: selectAllBox.checked
                text: "\u2713"
                font.pixelSize: 11
                font.weight: Font.DemiBold
                color: page.colors["on-accent"]
            }
        }
        contentItem: Item {}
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

    // #1276 (part of #1246): the row avatar follows the reference sm Avatar
    // base contract (avatar.tsx SIZE_CLASS sm + base classes at ad280b02):
    // 32px round bg-bg surface with a 1px border-border-subtle ring and
    // two-word initials (text-xs font-semibold text-text-primary), derived
    // AFTER the blank-field fallback (mail-message-row.ui.tsx:29-38). The
    // photo variant is not shipped: the mailbox wire DTO carries no sender
    // avatar URL (#1274 evidence), so the reference itself only ever shows
    // initials on real traffic. The sidebar account avatar keeps MailAvatar
    // - its tone contract (mail-sidebar.ui.tsx:97-102) is a separate row.
    component MailRowAvatar: Rectangle {
        id: rowAvatar
        required property string sender
        // Reference initials: first code point of each of the first two
        // whitespace-separated words, uppercased (split(/\s+/, 2) shape).
        readonly property string initials: {
            const words = sender.trim().split(/\s+/).slice(0, 2)
            let out = ""
            for (const word of words) {
                const chars = Array.from(word)
                if (chars.length > 0)
                    out += chars[0]
            }
            return out.toUpperCase()
        }
        radius: width / 2
        color: page.colors["bg"]
        border.width: 1
        border.color: page.colors["border-subtle"]
        Text {
            anchors.centerIn: parent
            text: rowAvatar.initials
            textFormat: Text.PlainText
            color: page.colors["text-primary"]
            font.pixelSize: 12
            font.weight: Font.DemiBold
        }
    }
}
