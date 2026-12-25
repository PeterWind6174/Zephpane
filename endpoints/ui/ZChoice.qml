pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

Rectangle {
    id: choice
    required property Design d
    required property var options
    required property var current
    signal picked(var value)
    property bool spread: false
    implicitHeight: 38
    implicitWidth: segments.implicitWidth + 6
    color: d.faint
    radius: 10
    border.width: d.contrast ? 1 : 0
    border.color: d.line
    RowLayout {
        id: segments
        anchors.fill: parent
        anchors.margins: 3
        spacing: 3
        uniformCellSizes: choice.spread
        Repeater {
            model: choice.options
            ZButton {
                required property var modelData
                d: choice.d
                Layout.fillWidth: choice.spread
                Layout.fillHeight: true
                segment: true
                labelSize: 13
                selected: choice.current === modelData[0]
                Accessible.checkable: true
                Accessible.checked: selected
                text: modelData[1]
                small: true
                quiet: !selected
                onClicked: choice.picked(modelData[0])
            }
        }
    }
}
