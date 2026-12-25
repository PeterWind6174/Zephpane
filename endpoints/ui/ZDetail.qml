pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

Item {
    id: detail
    required property Design d
    required property string label
    required property string value
    property bool monospaced: false
    visible: !!value
    Layout.fillWidth: true; Layout.minimumWidth: 0
    implicitHeight: header.implicitHeight + 4 + body.contentHeight
    ZText { id: header; d: detail.d; width: parent.width; muted: true; text: detail.label; px: 12 }
    TextEdit {
        id: body
        width: parent.width; y: header.implicitHeight + 4; readOnly: true
        textFormat: TextEdit.PlainText; selectByMouse: true; wrapMode: TextEdit.Wrap
        color: detail.d.ink; selectionColor: detail.d.accent; selectedTextColor: "white"
        font.pixelSize: detail.monospaced ? 12 : 13
        font.family: detail.monospaced ? Qt.platform.os === "osx" ? "Menlo" : "Consolas" : Application.font.family
        Accessible.name: detail.label; text: detail.value
    }
}
