pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

Rectangle {
    id: box
    required property Design d
    default property alias childrenInBox: column.data
    property int inset: 18
    property alias gap: column.spacing
    color: d.panel
    border.color: d.line
    radius: 15
    implicitHeight: column.implicitHeight + 2 * inset
    implicitWidth: column.implicitWidth + 2 * inset
    Layout.fillWidth: true
    ColumnLayout {
        id: column
        x: box.inset; y: box.inset
        width: box.width - 2 * box.inset
        spacing: 12
    }
}
