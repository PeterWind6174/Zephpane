pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

PageFlow {
    id: home
    objectName: "dashboard"
    readonly property Design ui: d
    readonly property var s: ui.session
    property bool listen: false
    property bool manual: false
    property bool watchNew: false
    property string detailsKey: ""
    property string chosenView: ""
    function showAccount(): void {
        s.findHosts(false)
        accountMode = true
        contentY = 0
    }
    property bool accountMode: false
    readonly property bool useService: s.selfHosted || (accountMode && !s.busy)
    readonly property bool serverOnline: useService && s.account.state === "online"
    property bool editing: false
    property bool adding: false
    readonly property bool showPairing: !s.connected && (adding || s.busy || useService || !s.devices.length)
    onShowPairingChanged: { if (showPairing) contentY = 0 }
    property string removeKey: ""
    property string groupFilter: ""
    property string search: ""
    readonly property var localDevices: serverOnline ? s.deviceHome.local : s.devices
    readonly property bool localList: !useService || (serverOnline && localDevices.length > 0)
    readonly property bool canBrowse: !s.busy || (serverOnline && !s.account.submitting)
    readonly property var filtered: localDevices.filter(m => ui.match(search, m.name + " " + m.group) && (!groupFilter || m.group === groupFilter))
    // Recreate buttons only when their target or action changes. A status
    // update from a signed LAN beacon must not cancel a press or steal focus.
    readonly property string cardActions: !localList ? "[]" : JSON.stringify(
        filtered.map(m => [m.key, m.direct, m.canInput, m.saved, m.personal, m.view, m.listen]))
    Timer {
        interval: 1000
        repeat: true; triggeredOnStart: true
        running: home.visible && !!home.Window.window && home.Window.window.visible
                 && home.canBrowse && (!home.useService || home.serverOnline) && home.s.devices.length > 0
        onTriggered: home.s.observeDevices(true)
        onRunningChanged: if (!running && home.s) home.s.observeDevices(false)
    }
    // Listen once when the nearby picker appears. The viewer enforces
    // the same bounded scan and subnet checks as an explicit refresh.
    readonly property bool showNearby: visible && !!Window.window && Window.window.visible &&
        showPairing && !listen && !useService && !s.busy && !s.connected
    Timer {
        interval: 120; running: home.showNearby
        onTriggered: if (!home.s.finding) home.s.findHosts(true)
    }
    // Ending a scan emits changed(), which also invalidates useService.
    // Defer the close until the current binding pass has completed.
    function stopHiddenScan() {
        if (!showNearby && s && s.finding) s.findHosts(false)
    }
    onShowNearbyChanged: if (!showNearby) Qt.callLater(stopHiddenScan)
    component DirectAccess: ZToggle {
        d: home.ui; Layout.fillWidth: true
        text: d.t("在这台 Mac 上记住配对","在這部 Mac 上記住配對","Remember pairings on this Mac")
        caption: !on
            ? d.t("关闭时仅连接一次。开启后，Mac 会使用钥匙串中的身份与局域网设备配对。",
                  "關閉時僅連線一次。開啟後，Mac 會使用鑰匙圈中的身分與區域網路裝置配對。",
                  "When off, access lasts one session. Turn this on to pair with nearby PCs using this Mac’s Keychain identity.")
            : d.t("连接时，Mac 会在钥匙串中读取或创建身份密钥。要下次直接连接，请让 Windows 记住这台 Mac。",
                  "連線時，Mac 會在鑰匙圈中讀取或建立身分金鑰。若要下次直接連線，請讓 Windows 記住這台 Mac。",
                  "Your Mac reads or creates its identity key in Keychain when you connect. For direct access next time, let Windows remember this Mac.")
        on: !!d.pref.lanKey && !!d.pref.rememberDevices
        onUpdateValue: value => {
            if (value) home.s.setPreference("rememberDevices", true)
            home.s.setPreference("lanKey", value)
        }
    }
    signal page(int section)
    signal toast(string message)
    function showDevice(token: string) {
        if (s.busy || s.connected || !s.devices.some(m => m.key === token)) return
        adding = accountMode = false
        search = groupFilter = removeKey = chosenView = ""
        deviceSearch.clear()
        detailsKey = token
        Qt.callLater(function() {
            if (home.detailsKey !== token || home.s.busy) return
            for (let i = 0; i < lanCards.count; ++i) {
                const card = lanCards.itemAt(i)
                if (card && card.modelData.key === token) {
                    card.reveal()
                    break
                }
            }
        })
    }
    function pair() {
        if (!s.busy && address.text.trim())
            s.pairDevice((listen ? "listen@" : "") + address.text.trim(), watchNew)
    }
    function copyAddress() {
        ui.shell.copyText(address.text)
        toast(ui.t("已复制地址","已複製位址","Address copied"))
    }
    function focusAddress() {
        if (s.busy || s.connected) return
        adding = manual = true
        accountMode = false
        contentY = 0
        address.forceActiveFocus()
        address.selectAll()
    }
    Connections {
        target: home.s
        function onChanged() {
            if (!home.s.connected) home.editing = false
            else {
                home.adding = home.manual = home.listen = false
                home.watchNew = false
                home.detailsKey = ""
                home.chosenView = ""
            }
        }
    }

    DeviceBanner {
        objectName: "deviceBanner"
        d: home.ui
        glyph: home.s.connected ? "link" : "devices"
        wideActions: home.s.connected && d.lang === "en"
        eyebrow: home.s.connected ? d.state() : home.useService ? d.t("自建服务  /  账号","自建服務  /  帳號","SELF-HOSTED  /  ACCOUNT") : d.t("附近设备  /  局域网","附近裝置  /  區域網路","NEARBY  /  LOCAL NETWORK")
        title: home.s.connected ? home.s.deviceName
                    : home.serverOnline ? d.t("我的设备","我的裝置","My devices")
                    : home.s.busy ? d.t("建立安全连接","建立安全連線","Pair your devices")
                    : d.t("在 Mac 上使用 Windows","在 Mac 上使用 Windows","Use Windows on your Mac")
        summary: d.focusHelp ? d.focusAdvice(false) : home.s.connected ?
                    (home.s.transfersOnly ? d.t("画面已收起。仅保留获准的文件传输和端口转发。","畫面已收起。僅保留獲准的檔案傳輸和連接埠轉送。","The desktop is hidden. Only authorized file transfers and ports remain available.")
                    : home.s.inBackground ? d.t("画面已收起。获得授权的 Agent 仍可工作。","畫面已收起。已授權的 Agent 仍能工作。","Video is off. Authorized agents can still work.")
                    : (d.allowed(4) ? d.t("共享当前桌面，本机键鼠优先","共享目前桌面，本機鍵盤和滑鼠優先","Shared session · Local input takes priority")
                                   : d.t("仅查看 · Windows 未授权输入","僅檢視 · Windows 未授權輸入","View only · Input is disabled")))
                    : home.serverOnline ? d.t("在下方选择在线电脑，点设备名称可查看身份和连接视图。","在下方選擇上線的電腦，點裝置名稱可檢視身分及連線檢視。","Select an online PC. Click its name to check its identity or change the starting view.")
                    : home.useService ? d.t("选择信任的服务，连接自己的 Windows，或用一次性协助码临时访问。","選擇信任的服務，連接自己的 Windows，或以單次協助碼暫時存取。","Choose your own server to connect to your devices or offer one-time assistance.")
                    : d.t("两台设备接入同一网络。查看整个桌面，或让两个系统的应用并排工作。","兩部裝置連上同一網路。檢視整個桌面，或讓兩個系統的應用程式並排工作。","Join the same network. Use the full desktop or work with individual windows side by side.")
        RowLayout {
            visible: home.s.connected
            spacing: 8
            ZButton { d: home.ui; visible: home.s.inBackground; text: home.s.transfersOnly ? d.t("重新显示桌面","重新顯示桌面","Show desktop") : d.t("接管并显示","接管並顯示","Take over"); primary: true; glyph: "play"; onClicked: home.s.setBackground(false) }
            ZButton { d: home.ui; visible: d.allowed(3) && !home.s.inBackground; text: d.modeTitle; glyph: home.s.fusion ? "pc" : "fusion"; primary: true; onClicked: home.s.switchMode() }
            ZButton { d: home.ui; visible: home.s.fusion && !home.s.inBackground; text: d.t("应用","應用程式","Apps"); glyph: "grid"; onClicked: home.page(1) }
            ZButton { d: home.ui; text: d.stopTitle; danger: true; glyph: "off"; onClicked: home.s.endSession() }
        }
        ZButton {
            objectName: "togglePairing"; d: home.ui; small: true
            visible: !home.s.busy && !home.s.connected && home.s.devices.length > 0 && !home.s.selfHosted
            primary: !home.showPairing
            glyph: home.showPairing ? "back" : "plus"
            text: home.showPairing ? d.t("返回设备","返回裝置","Back to devices") : d.t("添加设备","新增裝置","Add device")
            onClicked: {
                if (home.showPairing) {
                    home.s.findHosts(false)
                    home.adding = home.accountMode = false
                } else {
                    home.manual = home.listen = home.accountMode = false
                    home.adding = true
                    home.contentY = 0
                }
            }
        }
        ZButton {
            d: home.ui; small: true; glyph: "link"; objectName: "openAccount"
            visible: !home.s.connected && !home.showPairing
            text: d.t("自建服务","自建服務","Server")
            onClicked: home.showAccount()
        }
    }
    ZText {
        d: home.ui; visible: !home.s.connected && !home.showPairing && !!text
        Layout.fillWidth: true; wrap: true; text: d.notice; color: d.warning
    }
    Box {
        id: opening
        d: home.ui
        objectName: "openingStatus"
        visible: home.s.opening && home.s.busy
        readonly property var times: home.s.startup || ({})
        property real elapsed: 0
        readonly property bool verified: times.verified !== undefined
        readonly property bool granted: times.granted !== undefined
        readonly property bool routed: times.route !== undefined
        readonly property bool local: !home.s.selfHosted
        readonly property bool waiting: home.s.connected && !home.s.monitors.length && elapsed > 5000
        Timer {
            interval: 200; repeat: true; triggeredOnStart: true
            running: opening.visible
            onTriggered: opening.elapsed = home.s.openingTime()
        }
        RowLayout {
            ZText {
                d: home.ui; strong: true; wrap: true; Layout.fillWidth: true
                text: home.s.checkCodes ? d.t("请核对设备身份","請核對裝置身分","Check device identity")
                    : opening.times.reconnect !== undefined && opening.times.peer === undefined
                      ? d.t("网络中断，正在重连已授权的设备","網路中斷，正在重連已授權的裝置","Reconnecting to the trusted PC")
                    : opening.times.decoded !== undefined ? d.t("正在显示画面","正在顯示畫面","Presenting the first frame")
                    : opening.waiting ? d.t("已连接，等待可见窗口","已連線，等候可見視窗","Connected, waiting for a window")
                    : opening.granted ? d.t("正在接收画面","正在接收畫面","Receiving video")
                    : opening.verified ? d.t("等待 Windows 授权","等候 Windows 授權","Waiting for permission")
                    : opening.routed ? d.t("正在核验设备身份","正在核驗裝置身分","Verifying devices")
                    : opening.times.peer !== undefined ? d.t("正在建立网络连接","正在建立網路連線","Connecting to the PC")
                    : opening.times.pending !== undefined ? d.t("等待主机接受","等候主機接受","Waiting for the PC")
                    : opening.local ? d.t("正在准备本机身份","正在準備本機身分","Preparing local identity")
                                    : d.t("正在请求连接","正在要求連線","Requesting access")
            }
            ZText { d: home.ui; muted: true; text: (opening.elapsed / 1000).toFixed(1) + " s" }
            ZButton {
                objectName: "cancelOpening"
                d: home.ui; small: true; text: d.t("取消","取消","Cancel")
                onClicked: home.s.cancelOpening()
            }
        }
        RowLayout {
            spacing: 8
            Repeater {
                model: [[opening.routed, home.ui.t("网络","網路","Network")],
                        [opening.verified, home.ui.t("身份","身分","Identity")],
                        [opening.granted, home.ui.t("授权","授權","Access")],
                        [opening.times.decoded !== undefined, home.ui.t("画面","畫面","Video")]]
                ColumnLayout {
                    required property var modelData
                    Layout.fillWidth: true; Layout.preferredWidth: 1; spacing: 5
                    Rectangle {
                        Layout.fillWidth: true; implicitHeight: 3; radius: 1.5
                        color: parent.modelData[0] ? home.ui.accent : home.ui.faint
                    }
                    ZText { d: home.ui; px: 11; muted: !parent.modelData[0]; text: parent.modelData[1] }
                }
            }
        }
    }
    RowLayout {
        objectName: "failedStartup"
        visible: !home.s.connected && !home.s.opening && home.s.hasLastDiagnostics &&
                 home.s.startup.stopped !== undefined && home.s.startup.cancelled === undefined
        ZText {
            d: home.ui; muted: true; wrap: true; Layout.fillWidth: true
            objectName: "failedStage"
            readonly property var last: home.s.startup || ({})
            readonly property string step: last.decoded !== undefined ? d.t("显示画面","顯示畫面","display")
                : last.granted !== undefined ? d.t("接收首帧","接收首幀","first frame")
                : last.verified !== undefined ? d.t("等待授权","等候授權","access approval")
                : last.route !== undefined ? d.t("核对身份","核對身分","identity check")
                : last.peer !== undefined ? d.t("建立网络连接","建立網路連線","network setup")
                : last.request !== undefined ? d.t("等待设备响应","等候裝置回應","device response")
                : d.t("准备连接","準備連線","connection setup")
            text: d.t("连接在「%1」阶段结束，用时 %2 秒。可重试或导出脱敏诊断。",
                      "連線在「%1」階段結束，耗時 %2 秒。可重試或匯出去識別診斷。",
                      "Connection ended during %1 after %2 s. Retry or export a redacted report.")
                   .arg(step).arg(((last.stopped || 0) / 1000).toFixed(1))
        }
        ZButton {
            d: home.ui; small: true
            text: d.t("导出诊断","匯出診斷","Export diagnostics")
            onClicked: home.toast(home.s.exportStats() ? d.t("诊断已导出","診斷已匯出","Diagnostics exported")
                                                     : d.t("导出失败","匯出失敗","Export failed"))
        }
    }
    Box {
        d: home.ui
        visible: home.showPairing
        RowLayout {
            PanelTitle { d: home.ui; text: d.t("连接设备","連接裝置","Connect a device") }
            ZChoice {
                d: home.ui
                enabled: !home.s.busy
                current: home.useService
                options: [[false, d.t("附近设备","附近裝置","Nearby")], [true, d.t("账号与协助","帳號與協助","Account & help")]]
                onPicked: value => {
                    home.accountMode = value
                    if (value) home.s.findHosts(false)
                }
            }
        }
        AccountPane { d: home.ui; visible: home.useService && !home.s.opening }
        RowLayout {
            visible: !home.s.busy && !home.useService
            ZText {
                d: home.ui; Layout.fillWidth: true; wrap: true; muted: true
                text: home.s.finding ? d.t("正在查找同一网络下的 Windows…","正在尋找同一網路中的 Windows…","Looking for PCs on this network…")
                    : home.s.nearby.length ? d.t("选择电脑后输入 6 位码，或在 Windows 点允许。","選擇電腦後輸入 6 位碼，或在 Windows 按允許。","Choose a PC, then enter its six-digit code or click Allow on Windows.")
                    : d.t("在 Windows 打开「允许本机被控」。","在 Windows 開啟「允許控制本機」。","Turn on remote access on Windows.")
            }
            ZButton {
                d: home.ui; small: true; glyph: "refresh"; visible: !home.listen
                text: home.s.finding ? d.t("停止","停止","Stop") : d.t("重新查找","重新尋找","Scan again")
                onClicked: home.s.findHosts(!home.s.finding)
            }
        }
        Repeater {
            model: home.s.nearby
            delegate: ZButton {
                required property string modelData
                d: home.ui; visible: !home.listen && !home.s.busy && !home.useService
                glyph: "pc"; text: modelData + d.t("  ·  开始配对","  ·  開始配對","  ·  Pair")
                onClicked: {
                    address.text = modelData
                    home.pair()
                }
            }
        }
        RowLayout {
            visible: !home.s.busy && !home.useService
            ZButton {
                objectName: "manualPairing"; d: home.ui; quiet: true; small: true
                text: d.t("手动连接","手動連線","Manual connection")
                glyph: home.manual ? "down" : "chevron"
                onClicked: {
                    if (home.manual) {
                        home.manual = home.listen = false
                        address.clear()
                    } else home.focusAddress()
                }
            }
            Item { Layout.fillWidth: true }
            ZChoice {
                d: home.ui; current: home.watchNew
                options: [[false, d.t("远程控制","遠端控制","Control")], [true, d.t("仅观看","僅觀看","View only")]]
                onPicked: value => home.watchNew = value
            }
        }
        RowLayout {
            visible: home.manual && !home.s.busy && !home.useService
            ZChoice {
                d: home.ui; current: home.listen
                options: [[false, d.t("输入地址","輸入位址","Enter address")], [true, d.t("反向连接","反向連線","Reverse")]]
                onPicked: value => {
                    if (home.listen === value) return
                    home.s.findHosts(false)
                    home.listen = value
                    address.text = value ? home.s.localAddress : ""
                    home.focusAddress()
                }
            }
        }
        RowLayout {
            visible: !home.useService && (home.manual || home.s.busy)
            spacing: 8
            ZInput {
                id: address
                objectName: "pairAddress"; visible: home.manual
                d: home.ui; glyph: "link"; code: true
                Layout.fillWidth: true
                enabled: !home.s.busy
                text: home.listen ? home.s.localAddress : ""
                maximumLength: 80
                placeholderText: home.listen ? "Mac IPv4:48730" : "Windows IPv4:48730"
                onAccepted: home.pair()
            }
            ZButton { d: home.ui; glyph: "copy"; hint: d.t("复制本机地址","複製本機位址","Copy Mac address"); visible: home.listen; enabled: !!address.text; onClicked: home.copyAddress() }
            ZButton {
                d: home.ui
                objectName: "connect"
                enabled: home.s.busy || !!address.text.trim()
                text: home.s.busy ? d.stopTitle : home.listen ? d.t("等待连接","等候連線","Listen") : d.t("连接","連線","Connect")
                glyph: home.s.busy ? "off" : "arrow"
                primary: !home.s.busy; danger: home.s.busy
                onClicked: home.s.busy ? home.s.disconnectHost() : home.pair()
            }
        }
        ZText {
            d: home.ui; muted: true; px: 12; wrap: true; Layout.fillWidth: true
            visible: home.manual && home.listen && !home.s.busy && !home.useService
            text: d.t("点「等待连接」，在 Windows 输入上方地址。","按「等候連線」，在 Windows 輸入上方位址。","Click Listen, then enter this address on Windows.")
        }
        DirectAccess {
            objectName: "usePairKey"
            visible: !home.s.busy && !home.useService && !on
        }
        ZText {
            d: home.ui; strong: true; color: home.s.busy ? d.accent : d.danger
            visible: !!text; wrap: true; Layout.fillWidth: true; text: d.notice
        }
        Rectangle {
            Layout.fillWidth: true
            color: home.ui.faint; radius: 9; implicitHeight: codes.implicitHeight + 18
            visible: !!home.ui.codes
            ZText {
                id: codes
                d: home.ui; font.family: "Menlo"; px: 17; strong: true
                width: parent.width - 24
                anchors.centerIn: parent; horizontalAlignment: Text.AlignHCenter
                text: d.codes; wrap: true
            }
        }
        RowLayout {
            Layout.fillWidth: true; visible: home.s.awaitingPairCode
            ZInput {
                id: pin; objectName: "nearbyPin"; d: home.ui; code: true
                Layout.fillWidth: true; maximumLength: 6
                font.pixelSize: 18
                inputMethodHints: Qt.ImhDigitsOnly | Qt.ImhNoPredictiveText | Qt.ImhSensitiveData
                validator: RegularExpressionValidator { regularExpression: /[0-9]{6}/ }
                placeholderText: d.t("6 位配对码","6 位配對碼","6-digit code")
                onVisibleChanged: {
                    clear()
                    if (visible) forceActiveFocus()
                }
                onAccepted: { if (acceptableInput) home.s.submitPairCode(text) }
            }
            ZButton {
                d: home.ui; primary: true; objectName: "confirmNearby"
                text: d.t("配对","配對","Pair")
                enabled: pin.acceptableInput
                onClicked: { home.s.submitPairCode(pin.text) }
            }
        }
        RowLayout {
            visible: home.s.checkCodes
            Layout.fillWidth: true
            ZText {
                d: home.ui; Layout.fillWidth: true; muted: true; wrap: true; px: 12
                text: (home.useService || (d.pref.lanKey && d.pref.rememberDevices)) ? "Mac  ·  " + home.s.localKey : d.t("仅本次授权","僅本次授權","One-time approval")
            }
            ZButton { d: home.ui; danger: true; text: d.t("不一致","不一致","Mismatch"); onClicked: home.s.disconnectHost() }
            ZButton { d: home.ui; primary: true; glyph: "tick"; text: d.t("两组代码一致","兩組代碼一致","Both codes match")
                objectName: "pairConfirm"; onClicked: home.s.confirmPeer() }
        }
    }

    Box {
        d: home.ui
        visible: home.s.connected
        RowLayout {
            PanelTitle { d: home.ui; text: d.t("会话详情","工作階段詳細資訊","Session details"); glyph: "link" }
            ZButton {
                d: home.ui; glyph: "pin"; small: true
                visible: !home.s.selfHosted
                text: d.t("设备名称与分组","裝置名稱和群組","Name & group")
                onClicked: {
                    home.editing = !home.editing
                    if (home.editing) {
                        deviceName.text = home.s.deviceName
                        group.text = home.s.deviceGroup
                        deviceName.forceActiveFocus()
                        deviceName.selectAll()
                    }
                }
            }
        }
        RowLayout {
            visible: home.editing
            ZInput { id: deviceName; d: home.ui; maximumLength: 48; placeholderText: d.t("设备名称","裝置名稱","Device name"); Layout.fillWidth: true }
            ZInput { id: group; d: home.ui; maximumLength: 42; placeholderText: d.t("分组","群組","Group"); Layout.fillWidth: true }
            ZButton { d: home.ui; primary: true; text: d.t("保存","儲存","Save"); enabled: !!deviceName.text.trim(); onClicked: { home.s.saveDevice(deviceName.text, group.text); home.editing = false } }
        }
        ZText {
            objectName: "connectionRoute"
            readonly property string summary: d.controlSummary(home.s.video, true)
            d: home.ui; text: d.routeSummary(home.s.routeKind) + (summary ? "    ·    " + summary : "")
            wrap: true; muted: true; px: 12; Layout.fillWidth: true
        }
        ZText {
            d: home.ui
            text: d.notice; visible: !!text && !d.focusHelp; wrap: true; color: d.warning; Layout.fillWidth: true
        }
        Repeater {
            model: home.s.monitors
            RowLayout {
                required property var modelData
                required property int index
                id: screenRow
                spacing: 10
                EntryIcon { d: home.ui; glyph: "pc"; size: 35 }
                ColumnLayout {
                    spacing: 3
                    ZText { d: home.ui; text: d.screen(screenRow.modelData, screenRow.index); strong: true }
                    ZText {
                        d: home.ui; text: screenRow.modelData.width + " × " + screenRow.modelData.height + "   ·   " + Math.round(screenRow.modelData.dpi / 96 * 100) + "%"
                        px: 12; muted: true; Layout.fillWidth: true
                    }
                }
                Item { Layout.fillWidth: true }
                ZButton {
                    d: home.ui; visible: home.s.fusion && d.allowed(1) && !home.s.inBackground
                    text: d.t("临时查看","暫時檢視","Preview"); small: true
                    onClicked: home.s.showDesktop(screenRow.modelData.display, true, false)
                }
                ZButton {
                    d: home.ui; visible: d.allowed(1) && !home.s.inBackground
                    selected: !home.s.allScreens && screenRow.modelData.display === home.s.selectedScreen && (!home.s.fusion || home.s.preview)
                    text: d.t("整屏","整個桌面","Desktop"); small: true; glyph: selected ? "tick" : "expand"
                    onClicked: home.s.showDesktop(screenRow.modelData.display, false, false)
                }
            }
        }
        Flow {
            Layout.fillWidth: true; Layout.preferredHeight: childrenRect.height; spacing: 7
            ZButton {
                d: home.ui; text: d.t("全部显示器","所有顯示器","All displays"); small: true; glyph: "devices"; selected: home.s.allScreens
                visible: home.s.monitors.length > 1 && d.allowed(1) && !home.s.inBackground
                onClicked: home.s.showDesktop("", home.s.fusion, true)
            }
            ZButton { d: home.ui; small: true; visible: home.s.preview; text: d.previewTitle; onClicked: home.s.hidePreview() }
            ZButton {
                d: home.ui; visible: !!home.s.layoutDisplay && d.allowed(65536); small: true; glyph: "back"
                text: d.t("还原高清窗口","還原高畫質視窗","Restore HD windows"); onClicked: home.s.restoreLayout()
            }
        }
    }
    RowLayout {
        objectName: "lanDevices"
        visible: home.localList
        PanelTitle {
            d: home.ui
            text: home.serverOnline ? d.t("其他局域网设备","其他區域網路裝置","Other LAN devices")
                                    : d.t("我的设备","我的裝置","My devices")
            hint: home.localDevices.length + ""
        }
        ZInput {
            id: deviceSearch; d: home.ui; visible: home.s.devices.length > 2; glyph: "search"
            placeholderText: d.t("搜索名称或分组","搜尋名稱或群組","Name or group")
            Layout.preferredWidth: 190; implicitHeight: 31; onTextEdited: home.search = text
        }
        ZButton {
            d: home.ui; small: true; glyph: d.pref.listMode ? "grid" : "panel"
            hint: d.t("切换列表密度","切換清單密度","Switch list density")
            onClicked: home.s.setPreference("listMode", !d.pref.listMode)
        }
    }
    Box {
        d: home.ui; visible: home.localList && !home.filtered.length
        RowLayout {
            spacing: 14
            EntryIcon { d: home.ui; size: 39; glyph: "pc" }
            ZText {
                d: home.ui; wrap: true; muted: true; Layout.fillWidth: true
                text: home.s.devices.length ? d.t("没有匹配的设备","沒有相符的裝置","No matching devices")
                    : d.t("首次配对后可保存设备。未建立信任时，每次连接都要确认。","首次配對後可儲存裝置。未建立信任時，每次連線都要確認。","Your paired devices appear here. Each session needs confirmation unless both devices agree to trust.")
            }
        }
    }
    Repeater {
        id: lanCards
        model: JSON.parse(home.cardActions)
        Box {
            id: device
            required property int index
            readonly property var modelData: home.filtered[index] || ({ key: "", name: "", last: 0 })
            d: home.ui
            inset: d.pref.listMode ? 10 : 16
            readonly property bool expanded: home.detailsKey === modelData.key
            readonly property bool idle: home.canBrowse && !home.s.connected
            readonly property string view: expanded && home.chosenView ? home.chosenView
                                           : modelData.view === "desktop" ? "desktop"
                                           : modelData.personal && modelData.view === "hd" ? "hd" : "standard"
            readonly property bool quickViews: !!modelData.personal && !!modelData.canInput && !!modelData.direct
            readonly property string alternate: view === "desktop" ? "standard" : "desktop"
            readonly property bool fresh: view === "hd" && !modelData.personal
            function reveal() {
                detailsButton.forceActiveFocus(Qt.TabFocusReason)
                home.contentY = Math.max(0, Math.min(y - 8, home.contentHeight - home.height))
            }
            function toggleDetails() {
                home.chosenView = ""
                home.removeKey = ""
                home.detailsKey = expanded ? "" : modelData.key
            }
            function connectTo(watch, freshPrompt) {
                if (!modelData.direct) {
                    home.listen = false
                    address.text = ""
                    home.adding = true
                    home.manual = false
                    home.contentY = 0
                    home.watchNew = watch
                    home.s.findHosts(true)
                    return
                }
                home.s.connectDevice(modelData.key, watch, view, freshPrompt)
            }
            DeviceRow {
                d: home.ui
                objectName: "lanDevice" + device.index
                title: device.modelData.name
                interactive: true
                onActivated: device.toggleDetails()
                subtitle: (device.modelData.online ? d.t("在线","線上","Online") :
                           device.modelData.group || "Windows") + "   ·   " +
                    (device.modelData.personal ? d.t("我的设备","我的裝置","My device") : device.modelData.saved ? d.t("已信任","已信任","Trusted") :
                                              d.t("需确认","需確認","Approval required")) +
                    "   ·   " + (device.view === "desktop" ? d.t("整屏","整個桌面","Desktop") :
                        device.view === "hd" ? d.t("高清融合","高畫質融合","HD Fusion") : d.t("标准融合","標準融合","Fusion"))
                ZButton {
                    id: detailsButton; d: home.ui; objectName: "deviceDetails"
                    glyph: device.expanded ? "down" : "info"
                    text: home.width > 650 && !device.quickViews ? (device.expanded ? d.t("收起","收合","Less") : d.t("详情","詳情","Details")) : ""
                    small: true; selected: device.expanded; quiet: !selected
                    hint: d.t("设备详情与视图","裝置詳細資料與檢視","Device details and view")
                    onClicked: device.toggleDetails()
                }
                ZButton {
                    d: home.ui; objectName: "watchDevice"; small: d.pref.listMode
                    enabled: device.idle; visible: !!device.modelData.direct
                    text: d.t("仅观看","僅觀看","View only")
                    onClicked: device.connectTo(true, false)
                }
                ZButton {
                    d: home.ui; objectName: "alternateView"; small: d.pref.listMode
                    visible: device.quickViews; enabled: device.idle
                    text: d.viewAction(device.alternate)
                    onClicked: home.s.connectDevice(device.modelData.key, false, device.alternate, false)
                }
                ZButton {
                    d: home.ui; objectName: "controlDevice"; small: d.pref.listMode
                    primary: true; enabled: device.idle && (!!device.modelData.direct || !home.serverOnline)
                    text: !device.modelData.direct ? d.t("查找设备","尋找裝置","Find device")
                           : device.fresh || !device.modelData.canInput ? d.t("申请控制","申請控制","Request control")
                           : device.quickViews ? d.viewAction(device.view) : d.t("远程控制","遠端控制","Control")
                    onClicked: device.connectTo(false, !device.modelData.canInput)
                }
            }
            ColumnLayout {
                visible: device.expanded
                Layout.fillWidth: true; spacing: 10
                Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: home.ui.line }
                RowLayout {
                    ZText {
                        d: home.ui; strong: true; Layout.fillWidth: true
                        text: d.t("连接视图","連線檢視","Start in")
                    }
                    ZChoice {
                        objectName: "deviceViews"; d: home.ui; current: device.view
                        options: [["standard", d.t("标准融合","標準融合","Fusion")],
                                  ["desktop", d.t("整屏","整個桌面","Desktop")],
                                  ["hd", d.t("高清融合","高畫質融合","HD Fusion")]]
                        onPicked: value => home.chosenView = value
                    }
                }
                ZText {
                    objectName: "deviceTrustLimit"
                    d: home.ui; muted: true; wrap: true; Layout.fillWidth: true
                    text: !device.modelData.direct ? d.t("这条记录来自旧版反向连接。在 Windows 选择「添加 Mac」，即可查找并重新配对。","這筆記錄來自舊版反向連線。在 Windows 選擇「新增 Mac」即可尋找並重新配對。","This is a previous reverse connection. Choose Add Mac on Windows to pair again.")
                        : device.modelData.personal && device.modelData.canInput ? d.t("我的设备  ·  长期有效","我的裝置  ·  長期有效","My device  ·  Until revoked") +
                          (device.modelData.agentAllowed ? d.t("  ·  已允许 AI Agent","  ·  已允許 AI Agent","  ·  AI Agent enabled") : "")
                        : device.fresh ? d.t("移动窗口到虚拟显示器需 Windows 本次同意。仅观看时使用标准融合。","移動視窗到虛擬顯示器需 Windows 本次同意。僅觀看時使用標準融合。","Moving windows to a virtual display requires Windows approval. View only uses standard Fusion.")
                        : !device.modelData.saved ? d.t("本次需在 Windows 确认。若无法连接，请先在 Windows 选择「添加 Mac」。","本次需在 Windows 確認。若無法連線，請先在 Windows 選擇「新增 Mac」。","Windows approval required. If the PC is unavailable, choose Add Mac on Windows first.")
                        : d.trustLabel(device.modelData.validUntil || 0)
                          + "   ·   " + (device.modelData.canInput ? d.t("允许控制","允許控制","Control allowed") : d.t("仅观看","僅觀看","View only"))
                }
                ZText {
                    objectName: "deviceSavedExtras"
                    d: home.ui; muted: true; wrap: true; px: 12; Layout.fillWidth: true
                    visible: !!device.modelData.saved && !device.modelData.personal && !!device.modelData.extraAccess
                    text: d.t("已记住的额外权限  ·  ","已記住的額外權限  ·  ","Saved extras  ·  ")
                          + d.savedExtras(device.modelData.extraAccess || 0)
                }
                ZText {
                    d: home.ui; muted: true; px: 12; wrap: true; Layout.fillWidth: true
                    visible: device.quickViews
                    text: device.modelData.agentAllowed ? d.t("上次连接时允许 AI Agent，可在 Windows 设备详情中关闭。","上次連線時允許 AI Agent，可在 Windows 裝置詳細資料中關閉。","AI Agent was allowed last time. Manage it in Windows device details.")
                          : d.t("AI Agent 默认关闭，可在 Windows 设备详情中开启。","AI Agent 預設關閉，可在 Windows 裝置詳細資料中開啟。","AI Agent is off by default. Enable it in Windows device details.")
                }
                ZText {
                    objectName: "previousHdHint"
                    d: home.ui; muted: true; px: 12; wrap: true; Layout.fillWidth: true
                    visible: !device.modelData.personal && device.modelData.view === "hd" && !home.chosenView && !!device.modelData.saved
                    text: d.previousHd
                }
                RowLayout {
                    visible: device.idle && !!device.modelData.fingerprint && !!home.ui.pref.rememberDevices
                    ZInput {
                        id: localName; d: home.ui; maximumLength: 48; Layout.fillWidth: true
                        placeholderText: device.modelData.name || d.t("设备名称","裝置名稱","Device name")
                    }
                    ZButton {
                        d: home.ui; small: true; enabled: !!localName.text.trim()
                        text: d.t("重命名","重新命名","Rename")
                        onClicked: {
                            home.s.editDevice(device.modelData.key, localName.text, !!device.modelData.pinned)
                            localName.clear()
                        }
                    }
                }
                DirectAccess {
                    objectName: "devicePairKey"
                    visible: device.idle && !!device.modelData.direct && !device.modelData.saved && !home.showPairing
                }
                ZText {
                    d: home.ui; muted: true; px: 12; wrap: true; Layout.fillWidth: true
                    text: d.t("上次连接 ","上次連線 ","Last connected ") + Qt.formatDateTime(new Date(device.modelData.last), "yyyy/MM/dd hh:mm")
                          + (!device.modelData.online && device.modelData.lastSeen ?
                             "   ·   " + d.t("上次在线 ","上次上線 ","Last seen ") +
                             Qt.formatDateTime(new Date(device.modelData.lastSeen), "MM/dd hh:mm") : "")
                          + (device.modelData.fingerprint ? "   ·   ID  " + device.modelData.fingerprint : "")
                }
                RowLayout {
                    ZButton {
                        d: home.ui; glyph: "shield"; small: true; enabled: device.idle
                        visible: !!device.modelData.saved && !device.modelData.personal && !!device.modelData.direct
                        text: d.t("申请本次额外权限","申請本次其他權限","Request extra permissions")
                        onClicked: device.connectTo(false, true)
                    }
                    ZButton {
                        d: home.ui; small: true; visible: !!device.modelData.listen
                        enabled: !home.s.busy; text: d.t("反向连接","反向連線","Reverse")
                        onClicked: home.s.reconnect(device.modelData.key)
                    }
                    Item { Layout.fillWidth: true }
                    ZButton {
                        d: home.ui; glyph: "pin"; small: true; selected: !!device.modelData.pinned; quiet: true
                        hint: selected ? d.t("取消固定","取消釘選","Unpin") : d.t("固定设备","釘選裝置","Pin device")
                        onClicked: home.s.pinDevice(device.modelData.key)
                    }
                    ZButton {
                        d: home.ui; glyph: "trash"; small: true; quiet: true; enabled: device.idle
                        hint: d.t("忘记设备","忘記裝置","Forget device")
                        onClicked: home.removeKey = device.modelData.key
                    }
                }
            }
            RowLayout {
                visible: home.removeKey === device.modelData.key
                ZText {
                    d: home.ui; wrap: true; Layout.fillWidth: true; text: d.t("移除本机记录和应用偏好？","移除本機記錄與應用程式偏好？","Remove this local record and its app preferences?")
                }
                ZButton { d: home.ui; small: true; text: d.t("取消","取消","Cancel"); onClicked: home.removeKey = "" }
                ZButton { d: home.ui; small: true; danger: true; text: d.t("移除","移除","Remove"); onClicked: { home.s.forget(home.removeKey); home.removeKey = "" } }
            }
        }
    }
}
