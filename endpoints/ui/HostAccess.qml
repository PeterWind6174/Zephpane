pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

PageFlow {
    id: access
    signal serverRequested()
    required property bool sharing
    required property string stateText
    readonly property Design ui: d
    readonly property var s: ui.session
    readonly property string phase: s.phase
    readonly property bool paused: phase === "paused"
    property bool listen: !s.local.mac
    property string macDraft: s.local.mac
    property string pcDraft: s.local.address
    readonly property string guidance: {
        switch (phase) {
        case "waiting": return ui.t("在 Mac 的设备页选择「由 Mac 发起」，输入下方地址。","在 Mac 的裝置頁選擇「由 Mac 發起」，輸入下方位址。","On the Mac, choose From Mac and enter the address below.")
        case "connecting": return ui.t("请保持 Mac 上的 Zephpane 打开，等待连接。","請保持 Mac 上的 Zephpane 開啟，等候連線。","Keep Zephpane open on the Mac while connecting.")
        case "verify": return ui.t("请核对两端显示的代码，在本机的连接请求中选择本次权限。","請核對兩端顯示的代碼，在本機連線要求中選擇本次權限。","Check both codes, then choose permissions in the connection request on this PC.")
        case "paused": return ui.t("远程输入已暂停，画面仍在共享。结束共享可断开连接。","遠端輸入已暫停，畫面仍在共享。結束共享可中斷連線。","Remote input is paused. The screen is still shared. End sharing to disconnect.")
        case "local": return ui.t("本机键鼠优先。停止操作后会自动交还远程控制。","本機鍵鼠優先。停止操作後將自動交回遠端控制。","Local input takes priority. Remote control resumes after you stop.")
        case "link": return ui.t("连接不稳定，已暂停远程输入。连接恢复后会丢弃之前的操作。","連線不穩定，已暫停遠端輸入。連線恢復後會捨棄之前的操作。","Remote input is on hold while the connection recovers. Older actions will be discarded.")
        case "sharing": return ui.t("Mac 正在使用已授权的功能。本机操作优先，你可以随时暂停或结束共享。","Mac 正在使用已授權的功能。本機操作優先，你可以隨時暫停或結束共享。","The Mac has the access you approved. Use this PC to take over, pause input or end sharing.")
        case "stopping": return ui.t("正在收回本次权限并关闭连接。","正在收回本次權限並關閉連線。","Ending access and closing the connection.")
        default: return ui.t("由 Mac 控制这台 Windows 电脑。两种连接方式都共享当前桌面，本机键鼠优先。","由 Mac 控制這部 Windows 電腦。兩種連線方式皆共享目前桌面，本機鍵鼠優先。","A Mac can control this PC using either connection method. You share the current desktop and local input takes priority.")
        }
    }
    signal page(int value)
    function focusAddress() {
        if (!s.busy) {
            endpoint.forceActiveFocus()
            endpoint.selectAll()
        }
    }
    function start() {
        if (!s.busy && endpoint.text.trim()) {
            if (s.share(listen, endpoint.text)) contentY = 0
        }
    }
    DeviceBanner {
        d: access.ui; glyph: "shield"; eyebrow: "WINDOWS"
        title: access.s.busy ? access.stateText : d.t("共享这台电脑","共享這部電腦","Share this PC")
        summary: access.guidance
        ZButton {
            d: access.ui; objectName: "pauseRemote"
            visible: access.sharing; glyph: access.paused ? "play" : "pause"
            text: access.paused ? d.t("恢复操作","恢復操作","Resume input") : d.t("暂停操作","暫停操作","Pause input")
            onClicked: access.s.pause(!access.paused)
        }
        ZButton {
            d: access.ui; visible: access.s.busy; enabled: access.phase !== "stopping"
            glyph: "off"; danger: true; objectName: "stopRemote"
            text: access.sharing ? d.t("结束共享","結束共享","End sharing") : d.t("停止连接","停止連線","Cancel")
            onClicked: access.s.stop()
        }
    }
    Box {
        d: access.ui; visible: !access.s.busy || access.phase === "waiting"
        PanelTitle {
            d: access.ui; glyph: "link"; text: d.t("局域网连接","區域網路連線","Local network")
            ZChoice {
                d: access.ui; enabled: !access.s.busy
                options: [[false, d.t("由 Windows 发起","由 Windows 發起","From Windows")], [true, d.t("由 Mac 发起","由 Mac 發起","From Mac")]]
                current: access.listen
                onPicked: value => { access.listen = value; access.focusAddress() }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            ZInput {
                id: endpoint
                objectName: "hostAddress"
                d: access.ui; Layout.fillWidth: true; code: true; glyph: "pc"
                readOnly: access.s.busy
                maximumLength: 21
                text: access.listen ? access.pcDraft : access.macDraft
                placeholderText: access.listen ? d.t("本机局域网地址","本機區域網路位址","This PC’s LAN address") : d.t("输入 Mac 的局域网地址","輸入 Mac 的區域網路位址","Mac LAN address")
                onTextEdited: { if (access.listen) access.pcDraft = text; else access.macDraft = text }
                onAccepted: access.start()
            }
            ZButton {
                d: access.ui; visible: access.listen; glyph: "copy"; enabled: !!endpoint.text
                hint: d.t("复制本机地址","複製本機位址","Copy address")
                onClicked: access.s.copyEndpoint(endpoint.text)
            }
            ZButton {
                d: access.ui; visible: access.listen && !access.s.busy; glyph: "refresh"
                hint: d.t("更新本机地址","更新本機位址","Refresh address")
                onClicked: { access.s.refresh(); access.pcDraft = access.s.local.address }
            }
            ZButton {
                d: access.ui; visible: !access.listen && !access.s.busy; glyph: "pin"
                hint: d.t("保存 Mac 地址","儲存 Mac 位址","Save Mac address")
                onClicked: if (access.s.saveMac(endpoint.text)) access.macDraft = access.s.local.mac
            }
            ZButton {
                d: access.ui; objectName: "startRemote"; visible: !access.s.busy
                primary: true; glyph: "arrow"; enabled: !!endpoint.text.trim()
                text: access.listen ? d.t("等待连接","等候連線","Listen") : d.t("连接","連線","Connect")
                onClicked: access.start()
            }
        }
        ZText {
            d: access.ui; wrap: true; muted: true; Layout.fillWidth: true; visible: !access.s.busy
            text: access.listen ? d.t("点击「等待连接」后，在 Mac 端输入上方地址。首次连接需核对两组代码。","點選「等候連線」後，在 Mac 端輸入上方位址。首次連線需核對兩組代碼。","Click Listen and enter the address on your Mac. Check both codes on your first connection.")
                                : d.t("在 Mac 点「等待连接」，再输入 Mac 显示的地址。默认端口为 48730。","在 Mac 點選「等候連線」，再輸入 Mac 顯示的位址。預設連接埠為 48730。","Click Listen on your Mac first, then enter its address. The default port is 48730.")
        }
        ZToggle {
            d: access.ui; Layout.fillWidth: true; visible: access.phase === "waiting"
            text: d.t("等待时允许局域网发现","等候時允許區域網路探索","Discoverable while waiting")
            on: access.s.announcing
            onUpdateValue: value => access.s.discover(value)
        }
    }
    Box {
        d: access.ui; visible: !access.s.busy
        DeviceRow {
            d: access.ui; glyph: "link"
            title: d.t("自建服务与协助","自建服務與協助","Server & assistance")
            subtitle: d.t("使用自己的服务器或一次性协助码","使用自己的伺服器或單次協助碼","Use your server or a one-time code")
            ZButton {
                objectName: "openServer"
                d: access.ui; text: d.t("打开","開啟","Open"); glyph: "arrow"
                onClicked: access.serverRequested()
            }
        }
    }
    RowLayout {
        visible: !access.s.busy
        ZButton { d: access.ui; quiet: true; glyph: "grid"; text: d.t("应用范围","應用程式範圍","App scope"); onClicked: access.page(1) }
        ZButton { d: access.ui; quiet: true; glyph: "folder"; text: d.windowsFolder; onClicked: access.page(4) }
        ZButton { d: access.ui; quiet: true; glyph: "prefs"; text: d.t("本机优先","本機優先","Local control"); onClicked: access.page(3) }
    }
}
