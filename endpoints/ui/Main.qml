pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ApplicationWindow {
    id: root
    required property var session
    required property var shell
    width: 1036; height: 706; minimumWidth: 812; minimumHeight: 555
    visible: true
    title: "Zephpane"
    color: design.canvas
    property int section: 0
    readonly property bool compact: design.pref.compact || width < 920
    readonly property var pages: [
        {id: 0, icon: "devices", label: design.t("设备","裝置","Devices"), keys: "shebei lianjie connect network 配对网络"},
        {id: 1, icon: "grid", label: design.t("应用","應用程式","Apps"), keys: "yingyong qidongqi windows launcher 窗口启动器"},
        {id: 2, icon: "agent", label: design.t("Agent 中心","Agent 中心","Agent center"), keys: "mcp ax access shouquan agent pause 授权"},
        {id: 3, icon: "prefs", label: design.t("设置","設定","Settings"), keys: "shezhi pianhao yuyan 显示输入法键盘画质 about language appearance shortcuts"},
        {id: 4, icon: "transfer", label: design.t("传输与声音","傳輸與聲音","Transfers & sound"), keys: "chuanshu wenjian jian tie ban yinpin file clipboard sound audio port tcp"}
    ]
    Design { id: design; session: root.session; shell: root.shell }
    function navigate(page: int) {
        if (page === 10) { commands.open(); return }
        if (page < 0 || page >= pages.length) return
        section = page
        if (page === 1 && session.fusion) apps.focusQuery()
    }
    function toast(message: string) {
        notification.text = message
        timer.restart()
    }
    Connections {
        target: root.shell
        function onNavigate(section: int) { root.navigate(section) }
    }
    Shortcut { sequence: "Ctrl+K"; onActivated: commands.open() }
    Shortcut { sequence: "Ctrl+Q"; onActivated: root.shell.exitApp() }
    Shortcut { sequence: "Ctrl+W"; onActivated: root.close() }
    Shortcut { sequence: "Ctrl+,"; onActivated: root.navigate(3) }
    Shortcut { sequence: "Ctrl+1"; onActivated: root.navigate(0) }
    Shortcut { sequence: "Ctrl+2"; onActivated: root.navigate(1) }
    Shortcut { sequence: "Ctrl+3"; onActivated: root.navigate(2) }
    Shortcut { sequence: "Ctrl+4"; onActivated: root.navigate(4) }
    Shortcut { sequence: "Ctrl+L"; onActivated: { root.navigate(0); dashboard.focusAddress() } }
    Shortcut { sequence: "Ctrl+F"; onActivated: root.navigate(root.session.fusion ? 1 : 10) }
    component Nav: ZButton {
        required property int slot
        d: design
        implicitHeight: 39
        Layout.fillWidth: true
        Layout.leftMargin: 12; Layout.rightMargin: 12
        glyph: root.pages[slot].icon
        text: root.compact ? "" : root.pages[slot].label
        hint: root.pages[slot].label + "   ⌘" + (slot === 3 ? "," : slot === 4 ? 4 : slot + 1)
        quiet: true; start: !root.compact; selected: root.section === slot
        glyphSize: 19
        onClicked: root.navigate(slot)
    }
    RowLayout {
        anchors.fill: parent; spacing: 0
        Rectangle {
            Layout.preferredWidth: root.compact ? 65 : 189; Layout.fillHeight: true
            color: design.sidebar
            Rectangle { height: parent.height; width: 1; x: parent.width - 1; color: design.line }
            ColumnLayout {
                anchors.fill: parent; anchors.topMargin: 21; anchors.bottomMargin: 18
                spacing: 5
                RowLayout {
                    Layout.alignment: Qt.AlignHCenter; Layout.bottomMargin: 22
                    spacing: 6
                    Image {
                        source: "marks/Ribbon.svg"; sourceSize.width: 82; sourceSize.height: 82
                        Layout.preferredWidth: 39; Layout.preferredHeight: 39
                    }
                    ZText { d: design; text: "Zephpane"; visible: !root.compact; px: 19; strong: true }
                }
                Nav { slot: 0 }
                Nav { slot: 1 }
                Nav { slot: 2 }
                Nav { slot: 4 }
                Item { Layout.fillHeight: true }
                ZButton {
                    d: design; glyph: "off"; danger: true; quiet: true; start: !root.compact
                    Layout.fillWidth: true; Layout.leftMargin: 12; Layout.rightMargin: 12
                    visible: root.session.connected; text: root.compact ? "" : design.stopTitle; hint: design.stopTitle
                    onClicked: root.session.disconnectHost()
                }
                Rectangle { Layout.fillWidth: true; Layout.leftMargin: 19; Layout.rightMargin: 19; Layout.bottomMargin: 7; color: design.line; implicitHeight: 1 }
                Nav { slot: 3 }
                RowLayout {
                    Layout.fillWidth: true; Layout.leftMargin: 13; Layout.rightMargin: 13
                    ZButton {
                        d: design; glyph: "panel"; quiet: true; enabled: root.width >= 920
                        hint: d.t("折叠或展开侧栏","收合或展開側欄","Toggle sidebar")
                        onClicked: root.session.setPreference("compact", !design.pref.compact)
                    }
                    ZText { d: design; visible: !root.compact; text: "ALPHA  ·  " + root.shell.build.slice(-6); px: 10; muted: true; font.letterSpacing: 0.5 }
                }
            }
        }
        ColumnLayout {
            Layout.fillWidth: true; Layout.fillHeight: true; spacing: 0
            RowLayout {
                Layout.leftMargin: 29; Layout.rightMargin: 29; Layout.preferredHeight: 80
                spacing: 13
                ZText { d: design; text: root.pages[root.section].label; strong: true; px: 23; Layout.fillWidth: true }
                Rectangle {
                    implicitWidth: statusLine.implicitWidth + 24; implicitHeight: 29; radius: 15
                    color: design.panel; border.color: design.line
                    RowLayout {
                        id: statusLine; anchors.centerIn: parent; spacing: 7
                        Rectangle { implicitWidth: 7; implicitHeight: 7; radius: 4; color: root.session.paused ? design.warning : root.session.connected ? design.success : design.dim }
                        ZText { d: design; text: d.state(); px: 12; muted: true }
                    }
                }
                ZButton {
                    d: design; visible: root.session.shortcuts.length > 0; glyph: "pin"
                    hint: d.t("管理 Mac 快捷应用","管理 Mac 快捷應用程式","Manage Mac shortcuts")
                    onClicked: shelf.openFor("")
                }
                ZButton {
                    d: design; objectName: "paletteButton"; glyph: "search"; start: true
                    text: d.t("快速搜索","快速搜尋","Search"); detail: "⌘ K"; Layout.preferredWidth: 166
                    onClicked: commands.open()
                }
            }
            StackLayout {
                currentIndex: root.section
                Layout.fillWidth: true; Layout.fillHeight: true
                Dashboard { id: dashboard; d: design; onPage: value => root.navigate(value); onToast: message => root.toast(message) }
                AppLibrary { id: apps; d: design; onPage: value => root.navigate(value); onToast: message => root.toast(message) }
                AgentCenter { d: design; onToast: message => root.toast(message) }
                Preferences { d: design }
                DataCenter { d: design; onToast: message => root.toast(message) }
            }
        }
    }
    FusionChoice { d: design }
    DocumentReview { d: design }
    ClipboardDrop { d: design; onToast: message => root.toast(message) }
    DropArea {
        id: incomingFiles
        anchors.fill: parent
        onEntered: drag => { drag.accepted = drag.hasUrls && !!(drag.supportedActions & Qt.CopyAction) }
        onDropped: drop => {
            if (drop.hasUrls && (drop.supportedActions & Qt.CopyAction) && root.session.documents.preview(drop.urls))
                drop.accept(Qt.CopyAction)
            else drop.accepted = false
        }
        Rectangle {
            visible: incomingFiles.containsDrag || !!root.session.drops.hovering; anchors.fill: parent; anchors.margins: 7
            radius: 13; color: "transparent"; border.color: design.focus; border.width: 3
        }
    }
    ShortcutShelf { id: shelf; d: design }
    CommandPalette { id: commands; d: design; pages: root.pages; onGo: value => root.navigate(value) }
    Rectangle {
        visible: timer.running; anchors.bottom: parent.bottom; anchors.bottomMargin: 20; anchors.horizontalCenter: parent.horizontalCenter
        width: Math.min(root.width - 40, notification.implicitWidth + 36)
        height: notification.implicitHeight + 22; color: design.ink; radius: 12
        ZText { id: notification; d: design; color: d.canvas; anchors.centerIn: parent; width: parent.width - 34; wrap: true; Accessible.role: Accessible.AlertMessage }
        Timer { id: timer; interval: 3400 }
    }
}
