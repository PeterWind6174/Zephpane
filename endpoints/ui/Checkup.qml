pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls.Basic

PageFlow {
    id: check
    objectName: "connectionCheck"
    signal started()
    signal repair(string issue)
    readonly property var model: d.session.connectionCheck
    readonly property var r: model.report
    readonly property bool host: d.hostSide
    readonly property bool busy: model.running
    readonly property var session: d.session
    readonly property var localInfo: host ? session.server.status : session.account
    readonly property string machine: localInfo?.name || (host ? "Windows" : "Mac")
    readonly property bool mismatch: !!r.peerBuild && !!r.localBuild && r.peerBuild !== r.localBuild
    readonly property bool hasDetails: !host && (!!session.hasLastDiagnostics || session.video.fps !== undefined)
    readonly property bool attention: !!problem || mismatch || r.bridge === false
    readonly property var localFields: host ? [0,1,2,3,4,8,13] : [0,1,8,9,10]
    readonly property var remoteFields: host ? [5,6,7] : [5,11,6,7,12,13,2,3,4]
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
        const route = !host && r.live ? d.routeSummary(r.route || "") : ""
        const codecs = [r.avc ? "H.264" : "",r.hevc ? (r.main10 ? "HEVC 10-bit" : "HEVC") : ""].filter(Boolean)
        const later = t("连接后检查","連線後檢查","Check after connecting")
        const nic = r.interfaceType === 2 ? "Wi-Fi" : r.interfaceType === 1 ? t("以太网","乙太網路","Ethernet")
            : r.interfaceType === 3 ? "IPv4" : r.interfaceType === -1 ? t("离线","離線","Offline") : waiting
        const a = r.account
        const relay = r.relayRtt >= 0 ? t("实际路径","實際路徑","Live route") + " · " + r.relayRtt + " ms"
            : a > 0 ? "UDP · " + a + " ms" : a === -4 ? t("UDP 未回包","UDP 未回應","No UDP response")
            : a === 0 ? waiting : t("未提供测速节点","未提供測速節點","No test endpoint")
        const remote = !host && !r.windows && (!busy || !r.live) ? offline : waiting
        return [
            [t("当前网络","目前網路","Network"), nic + (host && r.profiles ? " · " + r.profiles : ""), r.interfaceType === -1],
            [t("局域网发现","區網探索","Nearby"), r.lan ? t("已直连","已直連","Direct LAN") :
                host ? (r.nearby ? t("正在广播","正在廣播","Announcing") : r.live ? t("已连接","已連線","Connected") : t("未广播","未廣播","Not announcing")) :
                r.nearby ? t("已发现设备","已發現裝置","Device found") : r.live ? t("使用当前连接","使用目前連線","Active session") : busy ? waiting : t("未发现","未發現","None found"), problem === "nearby"],
            [t("防火墙","防火牆","Firewall"), d.firewallResult(r.firewall, remote), r.firewall === false],
            [t("后台服务","背景服務","Service"), d.serviceResult(r.service, remote), r.service === 1],
            [t("系统助手","系統助手","System helper"), r.bridge === true ? t("已检测到桥进程","已偵測到橋接程序","Bridge process detected") :
                r.bridge === false ? t("当前会话未检测到","目前工作階段未偵測到","No process in this session") : r.service === 2 ?
                t("无法核实当前会话","無法核實目前工作階段","Session could not be verified") : r.service < 2 ? "—" : remote, r.bridge === false],
            [t("账号服务","帳號服務","Account"), a === undefined ? (r.accountOnline ? t("已登录","已登入","Signed in") :
                t("未配置，可用局域网","未設定，可用區網","Optional for LAN")) : a === 0 ? waiting : a === -1 ?
                t("不可达","無法連線","Unreachable") : a === -2 ? t("身份不匹配","身分不符","Key mismatch") :
                t("连接正常，公钥匹配","連線正常，公鑰相符","Reachable, key matches"), a === -1 || a === -2],
            [t("中继延迟","中繼延遲","TURN latency"), relay, problem === "relay"],
            [t("两端版本","兩端版本","Builds"), recent + "Mac " + (mac || unknown) + "   ·   Windows " + (pc || unknown) +
                (r.protocol > 0 ? "  /  v" + r.protocol : ""), r.protocol === 0 || mismatch],
            [t("账号登录","帳號登入","Sign-in"), r.accountOnline ? t("已登录","已登入","Signed in") :
                 t("仅局域网","僅區網","Local network only"), false, !r.accountOnline],
            [t("视频解码","影片解碼","Video decoding"), codecs.length ? codecs.join(" · ") : t("软件解码","軟體解碼","Software decoding"), false, !codecs.length],
            [t("声音输出","音效輸出","Sound output"), r.live && !r.sound ? t("未播放远程声音","未播放遠端音效","Not playing") :
                 t("跟随 macOS 系统","跟隨 macOS 系統","System default"), false, !r.sound],
            [t("实际路径","實際路徑","Selected route"), route || later, false, !route],
            [t("设备权限","裝置權限","Access"), !r.live ? later : r.input ? t("可操作","可操作","Control") :
                 t("仅观看","僅檢視","View only"), false, !r.live || !r.input],
            host ? [t("本机接入","本機接入","Incoming access"), r.access ? t("已开启","已開啟","Enabled") :
                 t("未开启","未開啟","Off"), !r.access]
              : [t("高清融合","高畫質融合","HD Fusion"), !r.live ? later : !r.layout ? t("未获布局权限","未獲配置權限","No layout permission") :
                 r.virtualScreen ? t("检测到虚拟屏","偵測到虛擬螢幕","Virtual display detected") :
                 t("没有可用虚拟屏","沒有可用虛擬螢幕","No virtual display"), false, !r.live || !r.layout || !r.virtualScreen]
        ]
    }
    Connections {
        target: check.model
        function onStarted() { report.close(); check.contentY = 0; check.started() }
    }
    readonly property var results: rows()
    Box {
        d: check.d
        RowLayout {
            spacing: 14
            Rectangle {
                implicitWidth: 48; implicitHeight: 48; radius: 14
                color: check.busy ? check.d.active : check.attention ? Qt.tint(check.d.panel,"#20ee9c38") : check.d.end
                Glyph {
                    anchors.centerIn: parent; size: 25; weight: 2
                    ink: check.busy ? check.d.accent : check.attention ? check.d.warning : check.d.success
                    name: check.busy ? "pulse" : check.attention ? "info" : "tick"
                }
            }
            ColumnLayout {
                Layout.fillWidth: true
                ZText {
                    strong: true; px: d.headingSize; d: check.d; Layout.fillWidth: true; wrap: true
                    text: check.busy ? check.waiting : check.attention ? d.t("有项目需要关注","有項目需要留意","Review the results")
                        : d.t("体检完成","檢查完成","Check complete")
                }
                ZText { d: check.d; text: check.guidance; wrap: true; Layout.fillWidth: true; muted: true }
            }
            ZText { d: check.d; muted: true; visible: !check.busy; text: (check.r.elapsed || 0) + " ms" }
            ZButton {
                d: check.d; objectName: "repairGuide"
                visible: !check.busy && (check.host ? ["network","access","account","firewall","service"] : ["account","nearby"]).includes(check.problem)
                text: check.problem === "account" ? d.t("账号设置","帳號設定","Account")
                    : check.problem === "network" ? d.t("网络设置","網路設定","Network")
                    : check.problem === "firewall" ? d.t("打开防火墙","開啟防火牆","Firewall")
                    : check.problem === "service" ? d.t("打开服务","開啟服務","Services")
                    : d.t("查看设备","查看裝置","Devices")
                onClicked: { check.repair(check.problem) }
            }
        }
    }
    component Report: Box {
        id: parentReport
        required property var fields
        required property string title
        required property string icon
        required property bool local
        readonly property var icons: ["link","devices","shield","prefs","user","user","pulse","info",
                                      "user","play","speaker","link","shield","fusion"]
        d: check.d; Layout.alignment: Qt.AlignTop; gap: 11
        PanelTitle { d: check.d; text: parentReport.title; glyph: parentReport.icon }
        RowLayout {
            Layout.fillWidth: true
            ZText {
                d: check.d; strong: true; Layout.fillWidth: true
                text: parentReport.local ? check.machine :
                    !check.host && check.r.live && check.session.deviceName ? check.session.deviceName :
                    check.d.t("远程设备","遠端裝置","Remote device")
            }
            ZText {
                d: check.d; px: 12
                color: parentReport.local ? d.accent : check.r.live ? d.success : d.dim
                text: parentReport.local ? (check.host ? "Windows" : "macOS")
                      : check.r.live ? d.t("已连接","已連線","Connected") : d.t("未连接","未連線","Disconnected")
            }
        }
        Repeater {
            model: parentReport.fields
            ColumnLayout {
                required property int modelData
                readonly property var entry: check.results[modelData]
                readonly property bool partial: !!entry[3] || entry[1] === check.offline || entry[1] === check.waiting ||
                    (modelData === 7 && !check.r.peerBuild) ||
                    (modelData === 6 && !(check.r.relayRtt >= 0) && !(check.r.account > 0)) ||
                    (modelData === 5 && check.r.account === undefined) || entry[1] === "—"
                id: line
                Layout.fillWidth: true; spacing: 8
                Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: check.d.hairline }
                RowLayout {
                    Layout.fillWidth: true; spacing: 8
                    Glyph { name: parentReport.icons[line.modelData]; size: 16; ink: check.d.dim }
                    ZText { d: check.d; text: line.entry[0]; strong: true; Layout.minimumWidth: implicitWidth }
                    ZText {
                        d: check.d; text: line.entry[1]; wrap: true; px: 12; Layout.fillWidth: true
                        horizontalAlignment: Text.AlignRight; color: line.entry[2] ? d.warning : d.quiet
                    }
                    Glyph {
                        name: check.busy ? "time" : line.entry[2] || line.partial ? "info" : "tick"
                        size: 16; ink: check.busy ? check.d.accent : line.entry[2] ? check.d.warning : line.partial ? check.d.dim : check.d.success
                    }
                }
            }
        }
        RowLayout {
            Layout.topMargin: 4; Layout.fillWidth: true
            ZButton {
                d: check.d; small: true; quiet: true
                visible: parentReport.local || !check.r.live
                glyph: parentReport.local ? "prefs" : "devices"
                text: parentReport.local ? d.t("接入设置","接入設定","Access") : d.t("查看设备","檢視裝置","Devices")
                onClicked: check.repair(parentReport.local ? "access" : "devices")
            }
            Item { Layout.fillWidth: true }
            ZButton {
                d: check.d; small: true; quiet: true
                glyph: parentReport.local ? "user" : "pulse"
                text: parentReport.local ? d.t("账号设置","帳號設定","Account")
                    : check.hasDetails ? d.t("详细诊断","詳細診斷","Diagnostics") : d.t("体检报告","檢查報告","View report")
                enabled: !check.busy
                onClicked: {
                    if (parentReport.local) check.repair("account")
                    else if (check.hasDetails) check.repair("diagnostics")
                    else report.open()
                }
            }
        }
    }
    RowLayout {
        Layout.fillWidth: true; visible: check.mismatch
        Glyph { name: "info"; size: 17; ink: check.d.warning }
        ZText {
            d: check.d; wrap: true; Layout.fillWidth: true
            text: d.t("两端版本不同","兩端版本不同","Different builds") + "    " + check.r.localBuild + "   /   " + check.r.peerBuild
        }
        ZButton {
            d: check.d; glyph: "refresh"; small: true
            text: d.t("检查更新","檢查更新","Check for updates"); onClicked: check.session.updates.show()
        }
    }
    GridLayout {
        Layout.fillWidth: true; columnSpacing: 16; rowSpacing: 16
        columns: width >= (check.d.lang === "en" ? 744 : 622) ? 2 : 1
        uniformCellWidths: true
        Report {
            objectName: "environmentCheck"; icon: "pc"
            title: check.d.t("本机环境检查","本機環境檢查","Local environment")
            fields: check.localFields; local: true
        }
        Report {
            objectName: "remoteCheck"; icon: "pulse"
            title: check.d.t("远程连接体检","遠端連線檢查","Remote connection")
            fields: check.remoteFields; local: false
        }
    }
    RowLayout {
        Layout.fillWidth: true; spacing: 12
        ZText {
            d: check.d; wrap: true; Layout.fillWidth: true; muted: true; px: 12
            text: check.r.live ? d.t("以上为本次体检时的连接信息。","以上為檢查時的連線資訊。","Results reflect the connection at check time.")
                : d.t("连入后可检查实际路径与设备权限。","連線後可檢查實際路徑與裝置權限。","Connect to check the actual route and permissions.")
        }
        ZButton {
            d: check.d; glyph: "doc"; small: true; objectName: "reviewCheckReport"
            enabled: !check.busy && !!check.r.localBuild
            text: d.t("导出诊断","匯出診斷","Export report"); onClicked: report.open()
        }
    }
    ZPopup {
        id: report
        modal: true; focus: true; anchors.centerIn: Overlay.overlay
        width: Math.min(500, (Overlay.overlay?.width || 550) - 50)
        height: Math.min(505, (Overlay.overlay?.height || 555) - 50)
        padding: 22
        onAboutToShow: { reportText.text = check.model.previewReport(); reportText.cursorPosition = 0; result.text = "" }
        onClosed: { reportText.text = ""; check.model.clearPreview() }
        popupDesign: check.d
        contentItem: ColumnLayout {
            spacing: 12
            PanelTitle { framed: true; d: check.d; text: d.t("连接体检报告","連線檢查報告","Connection report"); glyph: "pulse" }
            ZText {
                d: check.d; muted: true; wrap: true; Layout.fillWidth: true
                text: d.t("仅导出下方内容，已去除设备名、网络地址、账号和文件信息。","只匯出下方內容，已移除裝置名稱、網路位址、帳號與檔案資訊。","Only these fields are saved. Device names, addresses, accounts and file information are excluded.")
            }
            ScrollView {
                Layout.fillWidth: true; Layout.fillHeight: true
                clip: true
                TextArea {
                    id: reportText; readOnly: true; selectByMouse: true; textFormat: TextEdit.PlainText
                    color: check.d.ink; font.family: check.host ? "Consolas" : "Menlo"; font.pixelSize: 12; padding: 12
                    background: Rectangle { radius: 9; color: check.d.faint }
                }
            }
            RowLayout {
                Layout.fillWidth: true
                ZText { id: result; d: check.d; Layout.fillWidth: true; wrap: true; px: 12 }
                ZButton { d: check.d; text: d.t("关闭","關閉","Close"); onClicked: report.close() }
                ZButton {
                    d: check.d; primary: true; text: d.t("保存 JSON","儲存 JSON","Save JSON")
                    enabled: !!reportText.text
                    onClicked: {
                        const path = check.model.saveReport()
                        const ok = path.toString().length > 0
                        result.color = ok ? d.success : d.danger
                        result.text = ok ? d.t("已导出","已匯出","Saved") : d.t("未能保存文件","無法儲存檔案","Could not save")
                        if (ok) Qt.openUrlExternally(path)
                    }
                }
            }
        }
    }
}
