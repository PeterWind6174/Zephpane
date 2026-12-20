pragma ComponentBehavior: Bound
import QtQml

// Take a value snapshot once. A sequence backed by a QObject property can
// re-read the entire application list during each filter or find operation.
QtObject {
    id: catalog
    required property var session
    property var rows: []
    function refresh() { rows = session ? session.catalogEntries() : [] }
    onSessionChanged: refresh()
    readonly property Connections updates: Connections {
        target: catalog.session
        function onCatalogChanged() { catalog.refresh() }
    }
}
