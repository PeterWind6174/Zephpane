pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

// This menu can open while the main window is hidden. Its actions and
// labels are supplied and rechecked by HostTray before dispatch.
Window {
    id: popup
    objectName: "hostTrayMenu"
    required property Design d
    required property string status
    property var commands: []
    property int selectedCommand: 0
    property bool hadFocus: false
    title: d.t("Zephpane 托盘菜单", "Zephpane 系統匣選單", "Zephpane tray menu")
    color: "transparent"
    transientParent: null
    flags: Qt.Popup | Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint | Qt.NoDropShadowWindowHint
    width: d.lang === "en" ? 270 : 242
    // HostTray positions the hidden panel before the first layout polish.
    readonly property int rowHeight: 35
    readonly property int dividerHeight: 11
    readonly property int headerHeight: 40
    height: 24 + headerHeight + commands.length * rowHeight
            + commands.filter(row => row.divider).length * dividerHeight
    onActiveChanged: {
        if (active) hadFocus = true
        else if (hadFocus && visible) hide()
    }
    onVisibleChanged: {
        if (visible) choices.forceActiveFocus()
        else hadFocus = false
    }
    Rectangle {
        anchors.fill: parent; anchors.margins: 4; anchors.topMargin: 6; anchors.bottomMargin: 2
        radius: popup.d.menuRadius + 1; color: popup.d.dark ? "#44000000" : "#160d2740"
        visible: !popup.d.opaque
    }
    Rectangle {
        anchors.fill: parent; anchors.margins: 5
        radius: popup.d.menuRadius; color: popup.d.panel; border.color: popup.d.line
        ColumnLayout {
            id: choices
            anchors.fill: parent; anchors.margins: 7; spacing: 0
            Keys.onEscapePressed: popup.hide()
            Keys.onDownPressed: step(1)
            Keys.onUpPressed: step(-1)
            function step(by: int) {
                if (!rows.count) return
                let i = -1
                for (let n = 0; n < rows.count; ++n)
                    if (rows.itemAt(n)?.activeFocus) i = n
                if (i < 0 && by < 0) i = 0
                rows.itemAt((i + by + rows.count) % rows.count)?.forceActiveFocus(Qt.TabFocusReason)
            }
            RowLayout {
                Layout.fillWidth: true; Layout.margins: 10; spacing: 8
                Layout.preferredHeight: popup.headerHeight - 20
                ZText { d: popup.d; strong: true; text: "Zephpane" }
                ZText {
                    d: popup.d; text: popup.status; muted: true; px: 12
                    Layout.fillWidth: true; horizontalAlignment: Text.AlignRight
                }
            }
            Repeater {
                id: rows
                model: popup.commands
                ZButton {
                    id: command
                    required property var modelData
                    objectName: "hostTrayAction" + modelData.code
                    d: popup.d; menuRow: true; quiet: true; start: true; Layout.fillWidth: true
                    Layout.preferredHeight: popup.rowHeight
                    Layout.topMargin: modelData.divider ? popup.dividerHeight : 0
                    text: modelData.label; glyph: modelData.glyph
                    danger: !!modelData.danger
                    Rectangle {
                        visible: !!command.modelData.divider
                        x: 5; y: -6; width: command.width - 10; height: 1; color: popup.d.hairline
                    }
                    onClicked: {
                        popup.selectedCommand = modelData.code
                        popup.hide()
                    }
                }
            }
        }
    }
}
