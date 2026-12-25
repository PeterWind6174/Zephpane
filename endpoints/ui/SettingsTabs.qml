pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

Rectangle {
    id: tabs
    required property Design d
    required property string current
    signal picked(string value)
    objectName: "settingsTabs"
    readonly property var options: d.settingsTabs
    readonly property int columnCount: width >= (d.lang === "en" ? 1030 : 730) ? 8 : 4
    Layout.fillWidth: true; Layout.leftMargin: d.gutter(parent.width); Layout.rightMargin: Layout.leftMargin
    Layout.bottomMargin: 17
    implicitHeight: columnCount === 8 ? 43 : 78
    color: d.rail; radius: 12
    border.width: d.contrast ? 1 : 0; border.color: d.line
    Item {
        anchors.fill: parent; anchors.margins: 4
        Repeater {
            model: tabs.options
            ZButton {
                required property var modelData
                required property int index
                readonly property int column: index % tabs.columnCount
                readonly property real pitch: (tabs.width - 6) / tabs.columnCount
                x: Math.round(column * pitch)
                y: Math.floor(index / tabs.columnCount) * 36
                width: Math.round((column + 1) * pitch) - x - 2
                height: tabs.columnCount === 8 ? 35 : 34
                objectName: "settingsTab_" + modelData[0]
                d: tabs.d; text: modelData[1]
                segment: true; small: true; quiet: !selected
                selected: modelData[0] === tabs.current
                Accessible.checkable: true; Accessible.checked: selected
                labelSize: 13
                onClicked: tabs.picked(modelData[0])
            }
        }
    }
}
