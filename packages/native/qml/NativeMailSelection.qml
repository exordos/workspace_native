pragma ComponentBehavior: Bound
import QtQml

// A batch is an explicit selection on one displayed page, never the active
// reader's message or an implicit selection across folders.
QtObject {
    id: selection
    property bool enabled: false
    property var visibleRows: []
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

    function contains(id) {
        return ids.includes(id)
    }

    function clear() {
        if (count)
            state.ids = []
    }

    function retain(remaining) {
        const keep = new Set(remaining);
        const visible = visibleIds();
        const next = ids.filter(id => keep.has(id) && visible.has(id));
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
        if (enabled)
            state.ids = Array.from(visibleIds()).slice(0, limit);
    }

    onScopeChanged: clear()
    onVisibleRowsChanged: retain(ids)
    onEnabledChanged: if (!enabled) clear()
}
