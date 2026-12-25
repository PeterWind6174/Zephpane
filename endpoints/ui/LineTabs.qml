pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

// A common baseline, even when a count or the current selection changes.
Item {
    id: tabs
    required property Design d
    required property var options
    required property var current
    property string prefix: ""
    signal picked(var value)
    Layout.fillWidth: true
    implicitHeight: 40
    implicitWidth: strip.implicitWidth
    Rectangle { width: parent.width; height: 1; y: parent.height-1; color: tabs.d.line }
    RowLayout {
        id: strip
        height: tabs.height
        spacing: tabs.width > 675 ? 22 : 13
        width: Math.min(implicitWidth, tabs.width)
        Repeater {
            model: tabs.options
            AbstractButton {
                id: tab
                required property var modelData
                readonly property bool selected: tabs.current === modelData[0]
                readonly property bool counted: modelData.length > 2 && modelData[2] >= 0
                objectName: tabs.prefix ? tabs.prefix + modelData[0] : ""
                text: modelData[1]
                implicitWidth: label.implicitWidth + (counted ? badge.implicitWidth + 6 : 0) + 4
                Layout.fillHeight: true
                Layout.minimumWidth: 28
                focusPolicy: Qt.StrongFocus
                hoverEnabled: true
                Accessible.name: text + (counted ? " " + modelData[2] : "")
                Accessible.role: Accessible.PageTab
                Accessible.selected: selected
                Accessible.onPressAction: click()
                onClicked: tabs.picked(modelData[0])
                Keys.onReturnPressed: click()
                ToolTip.visible: hovered && label.truncated
                ToolTip.text: text
                ToolTip.delay: 400
                background: Rectangle {
                    anchors.fill: parent; color: "transparent"; radius: 6
                    border.color: tabs.d.accent; border.width: tab.visualFocus ? 2 : 0
                    Rectangle {
                        anchors.bottom: parent.bottom; height: 3; radius: 1.5
                        width: parent.width; color: tabs.d.accent; visible: tab.selected
                    }
                }
                contentItem: RowLayout {
                    spacing: 6
                    ZText {
                        id: label
                        d: tabs.d; text: tab.text; px: 14; strong: true
                        Layout.fillWidth: true; Layout.minimumWidth: 0
                        horizontalAlignment: Text.AlignHCenter
                        color: tab.selected ? d.accent : tab.hovered ? d.ink : d.quiet
                    }
                    Rectangle {
                        id: badge
                        visible: tab.counted
                        radius: 6; color: tab.selected ? tabs.d.active : tabs.d.rail
                        implicitHeight: 19; implicitWidth: Math.max(21, number.implicitWidth + 10)
                        ZText {
                            id: number; d: tabs.d; anchors.centerIn: parent; px: 11
                            text: tab.counted ? String(tab.modelData[2]) : ""
                            color: tab.selected ? d.accent : d.quiet
                        }
                    }
                }
            }
        }
    }
}

