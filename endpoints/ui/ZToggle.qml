pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls.Basic

AbstractButton {
    id: toggle
    required property Design d
    required property bool on
    property string caption: ""
    signal updateValue(bool value)
    implicitWidth: contents.implicitWidth
    implicitHeight: Math.max(34, contents.implicitHeight + 10)
    focusPolicy: Qt.StrongFocus
    hoverEnabled: true
    Accessible.name: text
    Accessible.description: caption
    Accessible.role: Accessible.CheckBox
    Accessible.checked: on
    Accessible.checkable: true
    // A native checkbox can receive either AXPress or the Qt toggle action.
    // Keep the owning model authoritative, especially for permission changes.
    Accessible.onPressAction: if (enabled) click()
    Accessible.onToggleAction: if (enabled) click()
    opacity: enabled ? 1 : .5
    onClicked: updateValue(!on)
    Keys.onReturnPressed: click()
    background: Rectangle {
        radius: 7; color: "transparent"; border.width: toggle.visualFocus ? 2 : 0; border.color: toggle.d.accent
    }
    contentItem: RowLayout {
        id: contents
        spacing: 15
        ColumnLayout {
            spacing: 3
            Layout.fillWidth: true
            ZText { Accessible.ignored: true; d: toggle.d; text: toggle.text; strong: true; Layout.fillWidth: true; wrap: true }
            ZText { Accessible.ignored: true; d: toggle.d; text: toggle.caption; Layout.fillWidth: true; visible: !!text; muted: true; px: 12; wrap: true }
        }
        Rectangle {
            implicitWidth: 41; implicitHeight: 24; radius: 12
            color: toggle.on ? toggle.d.focus : (toggle.d.dark ? "#556375" : "#c5ced9")
            border.color: toggle.d.contrast ? toggle.d.quiet : "#06000000"
            Behavior on color { enabled: !toggle.d.reduce; ColorAnimation { duration: 125 } }
            Rectangle {
                x: toggle.on ? 19 : 2; y: 2; width: 20; height: 20; color: "white"; radius: 10
                Behavior on x { enabled: !toggle.d.reduce; NumberAnimation { duration: 125; easing.type: Easing.OutCubic } }
                Rectangle {
                    z: -1; anchors.fill: parent; anchors.topMargin: 1; anchors.bottomMargin: -1
                    radius: parent.radius; color: "#20132947"; visible: !toggle.d.opaque
                }
            }
        }
    }
}
