pragma ComponentBehavior: Bound
import QtQml

// A batch is an explicit selection on one displayed page, never the active
// reader's message or an implicit selection across folders.
// #1247: the id set survives local filters exactly like the reference
// (mail-list.ui.tsx:163-181): rows hidden by the unread/star/attachment/search
// filters stay selected, are reported through hiddenSelectedCount and keep the
// visibility-dependent bulk actions disabled. Ids drop only when their rows
// leave the loaded scope (server-side move/delete) or the scope changes.
QtObject {
    id: selection
    property bool enabled: false
    property var visibleRows: []
    property var loadedIds: []
    property string scope: ""
    readonly property int limit: 50
    readonly property var ids: state.ids
    readonly property int count: ids.length
    property QtObject selectionState: QtObject {
        id: state
        property var ids: []
    }

    function visibleIds() {
        return new Set(visibleRows.filter(row => row?.uuid && !row.draft).map(row => row.uuid))
    }

    readonly property int visibleCount:
        visibleRows.filter(row => row?.uuid && !row.draft).length
    readonly property int visibleSelectionCount: {
        const visible = visibleIds();
        return ids.filter(id => visible.has(id)).length
    }
    readonly property bool allVisibleSelected:
        visibleCount > 0 && visibleSelectionCount === visibleCount
    readonly property bool someVisibleSelected:
        visibleSelectionCount > 0 && !allVisibleSelected
    readonly property int hiddenSelectedCount: count - visibleSelectionCount

    function contains(id) {
        return ids.includes(id)
    }

    function clear() {
        if (count)
            state.ids = []
    }

    // Keeps only the ids the caller explicitly retains (batch partial failure).
    function retain(remaining) {
        const keep = new Set(remaining);
        const next = ids.filter(id => keep.has(id));
        if (next.length !== ids.length)
            state.ids = next;
    }

    function toggle(id) {
        if (!enabled || !id || !visibleIds().has(id))
            return;
        if (contains(id))
            state.ids = ids.filter(selected => selected !== id);
        else if (count < limit)
            state.ids = [...ids, id];
    }

    function selectAll() {
        if (!enabled)
            return;
        const next = [...ids];
        for (const row of visibleRows) {
            const id = row?.uuid;
            if (!id || row.draft || next.includes(id))
                continue;
            if (next.length >= limit)
                break;
            next.push(id);
        }
        // Select-all at the 50-id limit is a silent no-op: the checkbox
        // never self-toggles past the model because the nextCheckState
        // seam (NativeMailPage) hands the click back the model-derived
        // state.
        if (next.length !== count)
            state.ids = next;
    }

    // The reference select-all checkbox: adds every visible id, or removes all
    // visible ids when they are already selected (mail-list.ui.tsx:204-212).
    function toggleVisibleSelection() {
        if (!enabled)
            return;
        // The reference has no cap branch (mail-list.ui.tsx:198-206): the
        // toggle keys ONLY off allVisibleSelected. At the 50-id cap a re-click
        // re-runs selectAll and the model stays authoritative (indeterminate)
        // - the contract master pinned in 93f7f1ba, so no clear-on-cap here.
        if (allVisibleSelected) {
            const visible = visibleIds();
            state.ids = ids.filter(id => !visible.has(id));
        } else {
            selectAll();
        }
    }

    onScopeChanged: clear()
    onLoadedIdsChanged: {
        const loaded = new Set(loadedIds);
        const next = ids.filter(id => loaded.has(id));
        if (next.length !== ids.length)
            state.ids = next;
    }
    onEnabledChanged: if (!enabled) clear()
}
