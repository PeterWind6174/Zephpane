pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

Rectangle {
    id: box
    required property Design d
    default property alias childrenInBox: column.data
    property int inset: 20
    property alias gap: column.spacing
    color: d.panel
    border.color: d.line
    radius: d.cardRadius
    Rectangle {
        anchors.fill: parent; anchors.topMargin: 2; anchors.bottomMargin: -2
        radius: box.radius; z: -1
        color: box.d.dark ? "#18000000" : "#0619325a"
        visible: !box.d.opaque
    }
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
