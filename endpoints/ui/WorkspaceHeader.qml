pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls.Basic

RowLayout {
    id: header
    required property Design d
    required property int section
    required property string status
    required property color statusColor
    property bool showShortcuts: false
    signal manageShortcuts()
    signal search()
    property bool canAdd: false
    signal add()
    signal back()
    Layout.leftMargin: d.gutter(parent.width); Layout.rightMargin: Layout.leftMargin; Layout.preferredHeight: parent.height < 620 ? 72 : 90
    spacing: 9
    ZButton {
        objectName: "backToDevices"; d: header.d; glyph: "back"; quiet: true
        visible: header.section === 5
        hint: d.t("返回设备","返回裝置","Back to devices")
        onClicked: header.back()
    }
    ZText { objectName: "sectionHeading"; d: header.d; text: header.d.pages[header.section === 5 ? 3 : header.section].label; strong: true; px: header.d.titleSize; Layout.fillWidth: true }
    Rectangle {
        id: badge
        objectName: "workspaceStatus"
        readonly property bool interactive: !header.d.hostSide && !!header.d.shell.available
        implicitWidth: statusLine.implicitWidth + 24; implicitHeight: 29; radius: 15
        color: quick.hovered ? header.d.hoverColor : header.d.panel
        border.color: quick.visualFocus ? header.d.accent : header.d.line
        border.width: quick.visualFocus ? 2 : 1
        RowLayout {
            id: statusLine; anchors.centerIn: parent; spacing: 7
            Rectangle { implicitWidth: 7; implicitHeight: 7; radius: 4; color: header.statusColor }
            ZText { d: header.d; text: header.status; px: 12; muted: true }
            Glyph { name: "down"; size: 12; ink: header.d.dim; visible: badge.interactive }
        }
        // The same AppKit panel is reachable when the menu bar is hidden.
        Button {
            id: quick
            objectName: "quickPanelButton"
            anchors.fill: parent
            visible: badge.interactive
            background: null
            contentItem: null
            hoverEnabled: true
            focusPolicy: Qt.StrongFocus
            Accessible.name: header.status + " · " + ToolTip.text
            ToolTip.text: header.d.t("打开快捷面板","打開快速面板","Open quick panel")
            ToolTip.delay: 500
            ToolTip.visible: hovered
            onClicked: header.d.shell.showQuickPanel(mapToItem(null, width / 2, height))
        }
    }
    ZButton {
        d: header.d; visible: header.showShortcuts; glyph: "pin"
        hint: d.t("管理 Mac 快捷应用","管理 Mac 快捷應用程式","Manage Mac shortcuts")
        onClicked: header.manageShortcuts()
    }
    ZButton {
        d: header.d; objectName: "paletteButton"; glyph: "search"; start: true
        text: d.t("快速搜索","快速搜尋","Search"); detail: Qt.platform.os === "osx" ? "⌘ K" : "Ctrl K"; Layout.preferredWidth: header.width < 710 ? 150 : 172
        onClicked: header.search()
    }
    ZButton {
        objectName: header.d.hostSide ? "addMacFromDevices" : "togglePairing"
        visible: header.section === 0 && header.canAdd
        d: header.d; glyph: "plus"; primary: true
        text: d.t("添加设备","新增裝置","Add device")
        onClicked: header.add()
    }
    ZButton {
        objectName: "checkAgain"; d: header.d; glyph: "refresh"; primary: true
        visible: header.section === 7
        enabled: !d.session.connectionCheck.running
        text: d.session.connectionCheck.running ? d.t("检查中…","檢查中…","Checking…") : d.t("重新体检","重新檢查","Run again")
        onClicked: d.session.checkConnection()
    }
}
