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
        radius: 9
        color: field.d.panel
        border.color: field.activeFocus ? field.d.accent : field.d.line
        border.width: field.activeFocus ? 2 : 1
        Glyph { x: 11; anchors.verticalCenter: parent.verticalCenter; ink: field.d.quiet; name: field.glyph; size: 16 }
    }
}
