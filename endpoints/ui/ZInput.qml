pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic

TextField {
    id: field
    required property Design d
    property string glyph: ""
    property bool code: false
    font.pixelSize: 13
    font.family: code ? (Qt.platform.os === "windows" ? "Consolas" : "Menlo") : Application.font.family
    implicitHeight: 36
    leftPadding: glyph ? 36 : 12
    rightPadding: 10
    topPadding: 0
    bottomPadding: 0
    color: d.ink
    selectionColor: d.focus
    selectedTextColor: "white"
    placeholderTextColor: d.dim
    selectByMouse: true
    Accessible.name: placeholderText
    background: Rectangle {
        radius: field.d.controlRadius
        color: field.d.panel
        border.color: field.activeFocus ? field.d.accent : field.hovered ? field.d.dim : field.d.line
        border.width: field.activeFocus && field.d.contrast ? 2 : 1
        Rectangle {
            z: -1; anchors.fill: parent; anchors.margins: -3; radius: parent.radius + 3
            visible: field.activeFocus && !field.d.contrast
            color: Qt.rgba(field.d.focus.r, field.d.focus.g, field.d.focus.b, .14)
        }
        Glyph { x: 11; anchors.verticalCenter: parent.verticalCenter; ink: field.d.quiet; name: field.glyph; size: 16 }
    }
}
