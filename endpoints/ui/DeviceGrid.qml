pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

GridLayout {
    id: grid
    required property Design d
    property alias model: items.model
    property alias card: items.delegate
    readonly property alias count: items.count
    function itemAt(index: int): Item { return items.itemAt(index) }

    // A disclosure needs the whole row. Leave the action targets and their
    // consent bindings alive across a resize or a change of view.
    Layout.fillWidth: true
    Layout.minimumWidth: 0
    Layout.preferredWidth: 1
    columns: d.pref.deviceGrid && width >= (d.lang === "en" ? 838 : 700) ? 2 : 1
    uniformCellWidths: true
    columnSpacing: 13
    rowSpacing: 13
    Repeater { id: items }
}

