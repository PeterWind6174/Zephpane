pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Popup {
    id: shelf
    required property Design d
    readonly property var s: d.session
    property string message: ""
    property string requested: ""
    property bool connecting: false
    property string removing: ""
    property var cards: s.shortcuts
    property string home: "~/Applications/Zephpane"
    anchors.centerIn: Overlay.overlay
    width: 546
    height: Math.min(Overlay.overlay.height - 76, form.contentHeight + 40)
    modal: true; focus: true; padding: 22
    background: Rectangle { radius: 17; color: shelf.d.panel; border.color: shelf.d.line }
    onClosed: { connecting = false; message = ""; requested = ""; removing = "" }
    function openFor(key: string) {
        requested = key
        removing = ""
        message = ""
        open()
    }
    function run(key: string) {
        const result = s.openShortcut(key)
        if (result === "open" || result === "launch") { close(); return }
        if (result === "pair") {
            connecting = true
            message = d.t("正在连接，连接后可点「打开」。","正在連線，連線後可按「開啟」。","Connecting. Select Open when ready.")
        }
        else if (result === "pending") message = d.t("请先完成当前连接。","請先完成目前的連線。","Finish the current connection first.")
        else if (result === "offline") message = d.t("请先在「设备」页连接这台 Windows。","請先在「裝置」頁連線至這台 Windows。","Connect to this Windows PC from Devices first.")
        else if (result === "fusion") message = d.t("正在进入融合。应用列表就绪后即可打开。","正在進入融合。應用清單就緒後即可開啟。","Entering Fusion. Open the app once the list is ready.")
        else if (result === "different") message = d.t("当前连接的是另一台设备。","目前連線至另一台裝置。","A different device is connected.")
        else if (result === "missing") message = d.t("找不到这个入口，请重新创建。","找不到此捷徑，請重新建立。","Shortcut missing. Create it again.")
        else message = d.t("应用不可用，请检查融合、启动权限和控制状态。","應用程式不可用，請檢查融合、啟動權限與控制狀態。","App unavailable. Check control, Fusion and launch permissions.")
    }
    Connections {
        target: shelf.s
        function onShortcutRequested(key: string) { shelf.openFor(key) }
        function onCodesReady() { if (shelf.visible) shelf.close() }
        function onChanged() {
            if (!shelf.visible || !shelf.connecting) return
            if (!shelf.s.busy || (!shelf.s.connected && !shelf.s.opening)) {
                shelf.connecting = false
                shelf.message = shelf.d.notice
            } else if (shelf.s.connected) {
                shelf.connecting = false
                shelf.message = ""
            }
        }
    }
    contentItem: PageFlow {
        id: form
        d: shelf.d; inset: 0
        RowLayout {
            Layout.fillWidth: true
            PanelTitle { d: shelf.d; glyph: "pin"; text: d.t("Mac 快捷应用","Mac 快捷應用程式","Mac shortcuts") }
            ZButton { d: shelf.d; glyph: "close"; quiet: true; hint: d.t("关闭","關閉","Close"); onClicked: shelf.close() }
        }
        ZText {
            d: shelf.d; wrap: true; muted: true; px: 12; Layout.fillWidth: true
            text: d.t("在 Finder 打开下方目录，可将入口拖到 Dock。打开时会重新检查目标与授权。","在 Finder 開啟下方目錄，可將捷徑拖至 Dock。開啟時會重新檢查目標與授權。","In Finder, open the folder below and drag a shortcut to the Dock. The target and access are checked again on use.")
        }
        ZText { d: shelf.d; text: shelf.home; color: d.accent; px: 13 }
        ZText {
            d: shelf.d; wrap: true; Layout.fillWidth: true; color: d.warning
            visible: !!shelf.message; text: shelf.message; Accessible.role: Accessible.AlertMessage
        }
        Repeater {
            model: shelf.cards
            Rectangle {
                id: box
                required property var modelData
                readonly property string token: modelData.key
                readonly property bool confirm: shelf.removing === token
                Layout.fillWidth: true; implicitHeight: line.implicitHeight + 26; radius: 10
                color: shelf.requested === token ? shelf.d.active : shelf.d.canvas
                border.color: shelf.requested === token ? shelf.d.accent : shelf.d.line
                RowLayout {
                    id: line
                    anchors.fill: parent; anchors.margins: 12; spacing: 8
                    ColumnLayout {
                        Layout.fillWidth: true; spacing: 4
                        ZText { d: shelf.d; Layout.fillWidth: true; text: box.modelData.title; strong: true }
                        ZText { d: shelf.d; Layout.fillWidth: true; text: box.modelData.deviceName; muted: true; px: 12 }
                    }
                    ZButton {
                        d: shelf.d; small: true
                        text: box.confirm ? d.t("取消","取消","Cancel") : !shelf.s.connected ? d.t("连接","連線","Connect") : !shelf.s.fusion ? d.t("进入融合","進入融合","Enter Fusion") : d.t("打开","開啟","Open")
                        enabled: box.confirm || (box.modelData.exists && !shelf.connecting)
                        primary: !box.confirm
                        onClicked: if (box.confirm) shelf.removing = ""; else shelf.run(box.token)
                    }
                    ZButton {
                        d: shelf.d; danger: true; small: true
                        text: box.confirm ? d.t("移到废纸篓","移至垃圾桶","Move to Trash") : d.t("移除","移除","Remove")
                        onClicked: {
                            if (!box.confirm) { shelf.removing = box.token; return }
                            if (!shelf.s.removeShortcut(box.token)) shelf.message = d.t("入口文件已改变，未移除。","捷徑檔案已變更，未移除。","The shortcut has changed. It was left untouched.")
                            shelf.removing = ""
                            if (!shelf.cards.length) shelf.close()
                        }
                    }
                }
            }
        }
    }
}
