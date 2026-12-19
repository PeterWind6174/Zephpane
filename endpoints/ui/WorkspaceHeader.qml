pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

RowLayout {
    id: header
    required property Design d
    required property int section
    required property string status
    required property color statusColor
    property bool showShortcuts: false
    signal manageShortcuts()
    signal search()
    signal back()
    Layout.leftMargin: 29; Layout.rightMargin: 29; Layout.preferredHeight: 80
    spacing: 13
    ZButton {
        objectName: "backToDevices"; d: header.d; glyph: "back"; quiet: true
        visible: header.section === 5
        hint: d.t("返回设备","返回裝置","Back to devices")
        onClicked: header.back()
    }
    ZText { objectName: "sectionHeading"; d: header.d; text: header.d.pages[header.section].label; strong: true; px: 23; Layout.fillWidth: true }
    ZButton {
        objectName: d.hostSide ? "" : "accessPage"; d: header.d; glyph: "shield"; quiet: true
        visible: !d.hostSide && header.section === 0
        hint: d.pages[5].label
        onClicked: header.showAccess()
    }
    signal showAccess()
    Rectangle {
        objectName: "workspaceStatus"
        implicitWidth: statusLine.implicitWidth + 24; implicitHeight: 29; radius: 15
        color: header.d.panel; border.color: header.d.line
        RowLayout {
            id: statusLine; anchors.centerIn: parent; spacing: 7
            Rectangle { implicitWidth: 7; implicitHeight: 7; radius: 4; color: header.statusColor }
            ZText { d: header.d; text: header.status; px: 12; muted: true }
        }
    }
    ZButton {
        d: header.d; visible: header.showShortcuts; glyph: "pin"
        hint: d.t("管理 Mac 快捷应用","管理 Mac 快捷應用程式","Manage Mac shortcuts")
        onClicked: header.manageShortcuts()
    }
    ZButton {
        d: header.d; objectName: "paletteButton"; glyph: "search"; start: true
        text: d.t("快速搜索","快速搜尋","Search"); detail: Qt.platform.os === "osx" ? "⌘ K" : "Ctrl K"; Layout.preferredWidth: 166
        onClicked: header.search()
    }
}
