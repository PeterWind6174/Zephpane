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
            ZText { Accessible.ignored: true; d: toggle.d; text: toggle.text; Layout.fillWidth: true; wrap: true }
            ZText { Accessible.ignored: true; d: toggle.d; text: toggle.caption; Layout.fillWidth: true; visible: !!text; muted: true; px: 12; wrap: true }
        }
        Rectangle {
            implicitWidth: 37; implicitHeight: 22; radius: 11
            color: toggle.on ? toggle.d.focus : (toggle.d.dark ? "#556375" : "#99a6b7")
            Rectangle {
                x: toggle.on ? 17 : 2; y: 2; width: 18; height: 18; color: "white"; radius: 9
                Behavior on x { enabled: !toggle.d.reduce; NumberAnimation { duration: 125; easing.type: Easing.OutCubic } }
            }
        }
    }
}
