pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Popup {
    id: check
    objectName: "connectionCheck"
    required property Design d
    signal repair(string issue)
    readonly property var model: d.session.connectionCheck
    readonly property var r: model.report
    readonly property bool host: d.hostSide
    readonly property bool busy: model.running
    readonly property string waiting: busy ? d.t("正在检查…","正在檢查…","Checking…")
                                           : d.t("未能确认","無法確認","Unknown")
    readonly property string offline: d.t("请在 Windows 上体检","請在 Windows 上檢查","Check on Windows")
    readonly property string problem: r.protocol === 0 ? "version" : r.interfaceType === -1 ? "network"
        : host && r.access === false ? "access" : r.service === 1 ? "service" : r.firewall === false ? "firewall"
        : r.account === -2 || r.account === -1 ? "account" : r.account === -4 && !(r.relayRtt >= 0) ? "relay"
        : !host && !r.live && !r.nearby ? "nearby" : ""
    readonly property string guidance: {
        if (busy) return d.t("正在检查网络和两端状态，最多 3 秒。","正在檢查網路及兩端狀態，最多 3 秒。","Checking both ends. This takes up to 3 seconds.")
        switch (problem) {
        case "version": return d.t("协议不兼容。请更新较旧的一端后再连接。","協定不相容。請更新較舊的一端再連線。","Update the older app before reconnecting.")
        case "network": return d.t("未找到 IPv4 网络。检查 Wi-Fi 或网线。","未找到 IPv4 網路。檢查 Wi-Fi 或網路線。","No IPv4 network. Check Wi-Fi or Ethernet.")
        case "access": return d.t("这台电脑已暂停接入。可在设备页开启「允许本机被控」。","這台電腦已暫停接入。可在裝置頁開啟允許控制。","Access is off. Turn it on under Devices when ready.")
        case "service": return d.t("Windows 服务已停止。请启动 Zephpane 服务或重新运行安装包。","Windows 服務已停止。請啟動服務或重新執行安裝程式。","Start the Zephpane service on Windows or run Setup again.")
        case "firewall": return d.t("未找到完整的双网络规则。请在 Windows 允许此版本通过防火墙，或用安装包修复。","未找到完整的雙網路規則。請在 Windows 允許此版本通過防火牆，或用安裝程式修復。","Allow this Windows build on both network profiles or run Setup to repair.")
        case "account": return r.account === -2
            ? d.t("服务身份与已保存的公钥不符。先找管理员核对。","服務身分與儲存的公鑰不符。請先找管理員核對。","Server identity changed. Check the key with your administrator.")
            : d.t("账号服务未响应。可尝试已配对的局域网设备。","帳號服務未回應。可嘗試已配對的區網裝置。","Server unreachable. Try a paired device on the LAN.")
        case "relay": return d.t("中继节点没回应 UDP 探测。直连仍可用，请让管理员运行中继检查。","中繼節點未回應 UDP。仍可直連，請管理員檢查中繼。","No UDP reply. Direct connections can still work. Ask the server owner to check TURN.")
        case "nearby": return d.t("没发现附近设备。确认两端在同一网络，Windows 已开启接入。","沒有附近裝置。請確認網路相同且 Windows 已開啟接入。","No nearby devices. Check both networks and Windows access.")
        }
        if (r.peerBuild && r.localBuild !== r.peerBuild)
            return d.t("版本不同，协议兼容。更新两端可用全部新功能。","版本不同，協定相容。更新兩端即可使用所有新功能。","Compatible builds. Update both apps for all features.")
        if (r.bridge === false)
            return d.t("未确认系统助手。管理员窗口或锁屏功能可能受限。","未確認系統助手。管理員視窗或鎖定功能可能受限。","System helper not found. Elevated windows may be unavailable.")
        return d.t("已检查的项目未发现阻断连接的问题。","已檢查的項目未發現阻斷連線的問題。","No connection blockers found in the completed checks.")
    }
    function rows() {
        const t = (a,b,c) => d.t(a,b,c)
        const unknown = t("未获取","未取得","Unavailable")
        const pc = host ? r.localBuild : r.peerBuild
        const mac = host ? r.peerBuild : r.localBuild
        const recent = !r.live && r.protocol >= 0 ? t("上次","上次","Last") + " · " : ""
        const route = !host && r.live ? " · " + d.routeSummary(r.route) : ""
        const nic = r.interfaceType === 2 ? "Wi-Fi" : r.interfaceType === 1 ? t("以太网","乙太網路","Ethernet")
            : r.interfaceType === 3 ? "IPv4" : r.interfaceType === -1 ? t("离线","離線","Offline") : waiting
        const a = r.account
        const relay = r.relayRtt >= 0 ? t("实际路径","實際路徑","Live route") + " · " + r.relayRtt + " ms"
            : a > 0 ? "UDP · " + a + " ms" : a === -4 ? t("UDP 未回包","UDP 未回應","No UDP response")
            : a === 0 ? waiting : t("未提供测速节点","未提供測速節點","No test endpoint")
        const remote = !host && !r.windows && (!busy || !r.live) ? offline : waiting
        return [
            [t("当前网络","目前網路","Network"), nic + route + (r.profiles ? " · Windows " + r.profiles : ""), r.interfaceType === -1],
            [t("局域网发现","區網探索","Nearby"), r.lan ? t("已直连","已直連","Direct LAN") :
                host ? (r.nearby ? t("正在广播","正在廣播","Announcing") : r.live ? t("已连接","已連線","Connected") : t("未广播","未廣播","Not announcing")) :
                r.nearby ? t("已发现设备","已發現裝置","Device found") : r.live ? t("使用当前连接","使用目前連線","Active session") : busy ? waiting : t("未发现","未發現","None found"), problem === "nearby"],
            [t("防火墙","防火牆","Firewall"), r.firewall === true ? "TCP + UDP · Private + Public" :
                r.firewall === false ? t("当前程序的规则不全或未启用","目前程式規則不完整或未啟用","Missing or disabled rules") : remote, r.firewall === false],
            [t("后台服务","背景服務","Service"), r.service === 2 ? t("运行中","執行中","Running") : r.service === 1 ?
                t("已停止","已停止","Stopped") : r.service === 0 ? t("未安装服务","未安裝服務","Not installed") : remote, r.service === 1],
            [t("系统助手","系統助手","System helper"), r.bridge === true ? t("已检测到桥进程","已偵測到橋接程序","Bridge process detected") :
                r.bridge === false ? t("当前会话未检测到","目前工作階段未偵測到","No process in this session") : r.service === 2 ?
                t("无法核实当前会话","無法核實目前工作階段","Session could not be verified") : r.service < 2 ? "—" : remote, r.bridge === false],
            [t("账号服务","帳號服務","Account"), a === undefined ? (r.accountOnline ? t("已登录","已登入","Signed in") :
                t("未配置，可用局域网","未設定，可用區網","Optional for LAN")) : a === 0 ? waiting : a === -1 ?
                t("不可达","無法連線","Unreachable") : a === -2 ? t("身份不匹配","身分不符","Key mismatch") :
                t("连接正常，公钥匹配","連線正常，公鑰相符","Reachable, key matches"), a === -1 || a === -2],
            [t("中继延迟","中繼延遲","TURN latency"), relay, problem === "relay"],
            [t("两端版本","兩端版本","Builds"), recent + "Mac " + (mac || unknown) + "   ·   Windows " + (pc || unknown) +
                (r.protocol > 0 ? "  /  v" + r.protocol : ""), r.protocol === 0]
        ]
    }
    Connections {
        target: check.model
        function onStarted() { check.open() }
    }
    anchors.centerIn: Overlay.overlay
    width: Math.min(628, parent.width - 44)
    height: Math.min(body.implicitHeight + 40, parent.height - 44)
    modal: true; focus: true; padding: 20
    background: Rectangle { radius: 17; color: check.d.panel; border.color: check.d.line }
    contentItem: ColumnLayout {
        id: body
        spacing: 12
        RowLayout {
            ZText { d: check.d; strong: true; px: 18; Layout.fillWidth: true; text: d.t("连接体检","連線檢查","Connection check") }
            ZText { d: check.d; muted: true; text: check.busy ? "…" : (check.r.elapsed || 0) + " ms" }
        }
        ZText {
            d: check.d; text: check.guidance; wrap: true; Layout.fillWidth: true
            color: check.problem && !check.busy ? d.warning : d.ink
            Accessible.role: Accessible.StaticText
        }
        ScrollView {
            id: list
            Layout.fillWidth: true; Layout.fillHeight: true
            Layout.preferredHeight: rows.implicitHeight; clip: true
            contentWidth: availableWidth
            Column {
                id: rows
                width: list.availableWidth - 12
                Repeater {
                    model: check.rows()
                    RowLayout {
                        id: row
                        required property var modelData
                        width: rows.width; height: Math.max(34,value.implicitHeight + 10)
                        ZText { d: check.d; muted: true; Layout.preferredWidth: 126; text: row.modelData[0] }
                        ZText {
                            id: value; d: check.d; px: 12; text: row.modelData[1]
                            color: row.modelData[2] ? d.warning : d.ink
                            Layout.fillWidth: true; wrap: true
                        }
                    }
                }
            }
        }
        RowLayout {
            ZButton {
                d: check.d; objectName: "checkAgain"; enabled: !check.busy
                text: d.t("重新体检","重新檢查","Run again")
                onClicked: check.d.session.checkConnection()
            }
            Item { Layout.fillWidth: true }
            ZButton {
                d: check.d; objectName: "repairGuide"
                visible: !check.busy && (check.host ? ["network","access","account","firewall","service"] : ["account","nearby"]).includes(check.problem)
                text: check.problem === "account" ? d.t("账号设置","帳號設定","Account")
                    : check.problem === "network" ? d.t("网络设置","網路設定","Network")
                    : check.problem === "firewall" ? d.t("打开防火墙","開啟防火牆","Firewall")
                    : check.problem === "service" ? d.t("打开服务","開啟服務","Services")
                    : d.t("查看设备","查看裝置","Devices")
                onClicked: { check.close(); check.repair(check.problem) }
            }
            ZButton { d: check.d; primary: true; text: d.t("完成","完成","Done"); onClicked: check.close() }
        }
    }
}
