pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls.Basic

PageFlow {
    id: home
    objectName: "dashboard"
    readonly property Design ui: d
    readonly property var s: ui.session
    property bool listen: false
    property bool manual: false
    property bool watchNew: false
    property bool justOnce: false
    property string directAddress: ""
    property string reverseAddress: ""
    property var macAddresses: []
    readonly property string suggestedMac: macAddresses[0] || ""
    property bool followMac: true
    function updateMacAddresses(values: var) {
        if (!canBrowse || !listen || address.inputMethodComposing) return
        if (values.join(",") === macAddresses.join(",")) return
        const replace = followMac && address.text === suggestedMac
        macAddresses = values
        if (replace) address.text = suggestedMac
    }
    Timer {
        interval: 3000; repeat: true
        running: home.listen && home.manual && home.canBrowse &&
                 home.visible && !!home.Window.window && home.Window.window.visible
        onTriggered: home.updateMacAddresses(home.s.localAddresses())
    }
    readonly property string enteredAddress: s.pairEndpoint(address.text)
    readonly property bool invalidAddress: manual && !!address.text.trim() && !enteredAddress
    readonly property bool missingAddress: !s.busy && !useService && s.needsLanAddress
    readonly property bool noLanResponse: !s.busy && !useService && s.failedStartup &&
                                          s.startup.unanswered !== undefined
    readonly property bool keyUnavailable: !s.busy && !useService && s.failedStartup &&
                                           s.startup.identityUnavailable !== undefined
    property var lastCard: null
    function connectCard(key: string, watch: bool, view: string, prompt: bool): void {
        s.connectDevice(key, watch, view, prompt)
    }
    function quickConnect(key: string, watch: bool): void {
        const device = localDevices.find(m => m.key === key)
        if (!device || !device.direct || !canBrowse || (!watch && !device.canInput)) return
        const chosen = preferences.get("lan/" + key, "view")
        const view = ui.initialView(ui.connectionViews(device), chosen, device, !!device.personal)
        connectCard(key, watch, view, view === "hd" && !device.personal && !watch)
    }
    function changeDirection(reverse: bool): void {
        if (listen === reverse) return
        if (listen) reverseAddress = followMac && address.text === suggestedMac ? "" : address.text
        else directAddress = address.text
        listen = reverse
        if (reverse) {
            macAddresses = s.localAddresses()
            followMac = !reverseAddress
        }
        address.text = reverse ? (reverseAddress || suggestedMac) : directAddress
        focusAddress()
    }
    function resetPairForm(): void {
        s.dismissStartup()
        listen = manual = justOnce = watchNew = false
        directAddress = reverseAddress = ""
        address.clear()
    }
    property string detailsKey: ""
    signal settings(string tab)
    property string filter: "all"
    ConnectionPreferences { id: preferences; remember: !!home.ui.pref.rememberDevices }
    function showAccount(): void { adding = false; settings("account") }
    function addDevice(): void {
        if (!canBrowse || adding) return
        resetPairForm()
        adding = true
    }
    readonly property bool disconnected: !s.connected && s.status === "已断开连接"
    onDisconnectedChanged: if (disconnected && visible) toast(d.t("已断开连接","已中斷連線","Disconnected"))
    readonly property bool useService: s.selfHosted
    readonly property bool picking: adding && !s.connected
    readonly property bool serverOnline: useService && s.account.state === "online"
    // Preserve the existing header height. Channel selection and connection
    // progress take priority over the one-line first-use advice.
    readonly property string readyHint: {
        if (s.startupIssue === "viewer")
            return ui.t("缺少远程窗口组件，请从安装包重新拷贝完整的 Zephpane。","缺少遠端視窗元件，請從安裝檔重新拷貝完整的 Zephpane。","Copy the complete Zephpane app again to restore the window viewer.")
        if (s.startupIssue === "menu")
            return ui.t("开始菜单不可用，仍可在「应用」中打开 Windows 应用。","開始功能表無法使用，仍可從「應用程式」開啟 Windows 應用程式。","Start is unavailable. You can still open Windows apps from Apps.")
        if (ui.shell.anotherViewer)
            return ui.t("有两个 Zephpane 正在运行。若搜不到设备，请先退出旧版。",
                        "有兩個 Zephpane 正在執行。若找不到裝置，請先結束舊版。",
                        "Two copies of Zephpane are open. Quit the older one if discovery fails.")
        if (s.account.state === "offline")
            return ui.t("账号服务暂时离线，仍可连接已配对的附近设备。","帳號服務暫時離線，仍可連線到已配對的附近裝置。","Server offline. Paired devices on this network are still available.")
        if (serverOnline)
            return ui.t("选择电脑即可连接。同一网络优先直连，跨网自动选路。","選擇電腦即可連線。同一網路優先直連，跨網自動選路。","Select a PC. Zephpane tries a local connection first.")
        if (useService)
            return ui.t("两台电脑登录同一个账号，就能在这里找到 Windows。","兩部電腦登入同一個帳號，就能在這裡找到 Windows。","Sign in with the same account on both computers to find your PC here.")
        if (!showPairing) {
            const ready = localDevices.filter(m => m.online && m.saved && m.canInput)
            if (ready.length === 1 && ready[0].name) {
                const display = ready[0].name + (ready[0].nameTag ? " · " + ready[0].nameTag : "")
                const name = Array.from(display)
                return ui.t("「%1」在线，选择这台电脑即可开始。","「%1」已上線，選擇這部電腦即可開始。","%1 is online. Select it to connect.")
                    .arg(name.length > 20 ? name.slice(0, 10).join("") + "…" + name.slice(-9).join("") : display)
            }
            if (ready.length)
                return ui.t("有 %1 台已配对的电脑在线，选择一台开始。","有 %1 部已配對的電腦上線，選擇一部開始。","%1 paired PCs are online. Choose one to connect.").arg(ready.length)
        }
        if (!s.localAddress)
            return ui.t("没有可用的局域网地址，请检查网络或选择账号连接。","沒有可用的區域網路位址，請檢查網路或選擇帳號連線。","No local network detected. Check your network or use your account.")
        if (!showPairing)
            return ui.t("Mac 已就绪，请确认 Windows 开着「允许本机被控」。","Mac 已就緒，請確認 Windows 已開啟「允許控制本機」。","Your Mac is ready. On Windows, check that Allow remote access is on.")
        if (s.nearby.length)
            return ui.t("已找到附近的电脑，选一台开始配对。","已找到附近的電腦，選一部開始配對。","Choose a nearby PC to pair.")
        return ui.t("Mac 已就绪，在同一网络的 Windows 上打开「允许本机被控」。","Mac 已就緒，在同一網路的 Windows 上開啟「允許控制本機」。","Your Mac is ready. On a PC on the same network, turn on Allow remote access.")
    }
    property bool editing: false
    function saveName() {
        if (!editing || !s.canSaveDevice || !deviceName.text.trim()) return
        if (s.saveDevice(deviceName.text, group.text)) editing = false
        else toast(ui.t("未保存，请检查分组名称和数量。","未儲存，請檢查群組名稱與數量。","Not saved. Check the group name and group limit."))
    }
    property bool adding: false
    readonly property bool showPairing: !s.connected && (adding || s.opening || s.checkCodes || s.awaitingPairCode)
    onAddingChanged: {
        if (adding && visible && canBrowse) picker.open()
        else if (picker.visible) picker.close()
    }
    onVisibleChanged: if (!visible) adding = false
    onCanBrowseChanged: if (!canBrowse) adding = false
    onShowPairingChanged: { if (showPairing) contentY = 0 }
    property string removeKey: ""
    readonly property string search: filters.query
    readonly property var localDevices: serverOnline ? s.deviceHome.local : s.devices
    readonly property bool localList: localDevices.length > 0 && !s.opening && !s.connected
    readonly property bool canBrowse: s.canBrowseLan && !s.connected
    // deviceHome has already merged authenticated LAN/account pairs.
    readonly property var accountRoster: serverOnline ? filters.ordered(s.deviceHome.remote || [], online) : []
    readonly property var accountDevices: accountRoster.filter(
        m => m.device !== s.account.device && m.state !== "revoked")
    readonly property var roster: accountDevices.concat(localDevices)
    DeviceGroupSheet {
        id: folders; d: home.ui; roster: home.roster
    }
    readonly property var grouped: folders.filtered ? roster.filter(m => folders.accepts(m)) : roster
    function nearby(m) { return m.device ? !!m.lan?.online : !!m.online }
    function online(m) { return !m.paused && (!m.device || m.state === "active") && (m.online || nearby(m)) }
    function matches(m) {
        if (!folders.accepts(m) || filter === "off" && online(m) ||
                filter === "pinned" && !m.pinned || filter === "on" && !online(m) ||
                filter === "near" && !nearby(m)) return false
        if (!search) return true
        return ui.match(search, [m.name, m.label, m.nameTag, folders.groupOf(m), m.lan?.name].filter(Boolean).join(" ")) ||
            [m.device, m.fingerprint, m.lan?.fingerprint].some(id => id && id.toLowerCase().includes(search.toLowerCase()))
    }
    readonly property var filtered: filters.ordered(localDevices.filter(m => matches(m)), online)
    readonly property var accountMatches: accountDevices.filter(m => matches(m))
    function clearSearch() {
        filter = "all"
        filters.clear()
    }
    onRosterChanged: if (!roster.length && (filter !== "all" || search)) Qt.callLater(function() {
        if (!home.roster.length && !home.s.connected && !home.s.opening) home.clearSearch()
    })
    // Recreate buttons only when their target or action changes. A status
    // update from a signed LAN beacon must not cancel a press or steal focus.
    readonly property string cardActions: !localList ? "[]" : JSON.stringify(
        filtered.map(m => [m.key, m.direct, m.canInput, m.saved, m.personal, m.view, m.listen, m.savedViews]))
    // Do not tear down a pressed tile when a presence beacon renews.
    property var recentDevice: null
    property var recentOptions: []
    property string recentSelection: ""
    readonly property bool showRecents: visible && canBrowse && !showPairing && !s.opening
    function clearRecent(): void {
        recentSelection = ""
        recentDevice = null
        if (recentOptions.length) recentOptions = []
    }
    function refreshRecent(): void {
        if (!showRecents) { clearRecent(); return }
        const local = new Set(filtered.filter(m => online(m)).map(m => m.key))
        const service = new Set(accountMatches.filter(m => online(m)).map(m => m.binding))
        if (!local.size && !service.size) { clearRecent(); return }
        const cards = s.libraryDevices(true).filter(card => {
            const parts = card.id.split("/")
            return parts[0] ? service.has(parts[0]) : local.has(parts[1])
        })
        if (!cards.length) { clearRecent(); return }
        cards.sort((a, b) => b.last - a.last)
        // Never repopulate the picker on a routine presence refresh.
        // Keep an explicit selection only while this exact card is visible.
        if (recentOptions.length !== cards.length || cards.some((row, i) =>
                    row.id !== recentOptions[i].id || row.name !== recentOptions[i].name))
            recentOptions = cards.map(row => ({ id: row.id, name: row.name }))
        const selected = ui.selectedCard(cards, recentSelection, recentDevice)
        recentSelection = selected?.id || ""
        const card = selected || cards[0]
        const previous = recentDevice
        if (!previous || previous.id !== card.id || previous.selection !== card.selection ||
                previous.name !== card.name || previous.workspace !== card.workspace ||
                previous.items.length !== card.items.length || card.items.some((app, i) =>
                    app.key !== previous.items[i].key || app.title !== previous.items[i].title))
            recentDevice = card
    }
    onShowRecentsChanged: Qt.callLater(refreshRecent)
    onFilteredChanged: if (showRecents) Qt.callLater(refreshRecent)
    onAccountMatchesChanged: if (showRecents) Qt.callLater(refreshRecent)
    Component.onCompleted: Qt.callLater(refreshRecent)
    // Listen once when the nearby picker appears. The viewer enforces
    // the same bounded scan and subnet checks as an explicit refresh.
    readonly property bool showNearby: visible && !!Window.window && Window.window.visible &&
        picking && !manual && canBrowse
    Timer {
        interval: 120; running: home.showNearby
        onTriggered: if (!home.s.finding && !home.s.failedStartup) home.s.findHosts(true)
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
            ? d.t("关闭时只连接本次。","關閉時只連線一次。","Off for a one-time connection.")
            : d.t("下次可从「我的设备」直接连接。","下次可從「我的裝置」直接連線。","Connect again from My devices.")
        on: !!d.pref.lanKey && !!d.pref.rememberDevices
        onUpdateValue: value => {
            if (value) home.s.setPreference("rememberDevices", true)
            home.s.setPreference("lanKey", value)
        }
    }
    signal page(int section)
    signal catalog(string device)
    signal chooseWorkspace()
    signal diagnostics()
    signal files(int tab)
    signal toast(string message)
    function showDevice(token: string) {
        if (!canBrowse || !s.devices.some(m => m.key === token)) return
        adding = false
        clearSearch()
        revealDevice(token)
    }
    function revealDevice(token: string) {
        removeKey = ""
        detailsKey = token
        Qt.callLater(function() {
            if (home.detailsKey !== token || !home.canBrowse || home.s.connected) return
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
        if (canBrowse && enteredAddress) {
            lastCard = null
            s.pairDevice((listen ? "listen@" : "") + enteredAddress, watchNew, justOnce)
        }
    }
    function copyAddress() {
        ui.shell.copyText(enteredAddress)
        toast(ui.t("已复制地址","已複製位址","Address copied"))
    }
    function focusAddress() {
        if (!canBrowse) return
        s.dismissStartup()
        s.findHosts(false)
        adding = manual = true
        contentY = 0
        address.forceActiveFocus()
        address.selectAll()
    }
    Connections {
        target: home.s
        // The entry can also come from the menu bar. Bind retry to the
        // actual card and mode, never to an earlier attempt in this view.
        function onConnectingToCard(key, watch, view, prompt) {
            home.lastCard = {key, watch, view, prompt}
        }
        function onChanged() {
            if (!home.s.canSaveDevice) home.editing = false
            if (home.s.opening || home.s.connected) home.adding = false
            if (home.s.connected) {
                home.lastCard = null
                if (home.manual || home.watchNew || address.text) home.resetPairForm()
                home.detailsKey = ""
            }
        }
    }

    LocalCard {
        d: home.ui; visible: !home.s.connected && !home.s.opening
        onAccess: home.settings("access")
        onCopied: home.toast(d.t("已复制地址","已複製位址","Address copied"))
    }
    DeviceBanner {
        visible: home.s.connected || home.s.opening
        objectName: "deviceBanner"
        d: home.ui
        glyph: home.s.connected ? "link" : "devices"
        wideActions: home.s.connected && d.lang === "en"
        eyebrow: home.s.connected || home.s.opening ? d.state() : home.useService
                 ? d.t("自建服务","自架服務","YOUR SERVER") : d.t("局域网","區域網路","LOCAL NETWORK")
        title: home.s.connected ? home.s.deviceName
                    : home.s.opening ? (home.s.awaitingPairCode ? d.t("配对 Windows 电脑","配對 Windows 電腦","Pair your Windows PC")
                                                                : d.t("正在连接 Windows","正在連線至 Windows","Connecting to Windows"))
                    : home.serverOnline || !home.showPairing ? d.t("我的设备","我的裝置","My devices")
                    : home.useService ? d.t("登录账号","登入帳號","Sign in")
                    : d.t("在 Mac 上使用 Windows","在 Mac 上使用 Windows","Use Windows on your Mac")
        summary: d.focusHelp ? d.focusAdvice(false) : home.s.connected ?
                    (home.s.transfersOnly ? d.t("画面已收起。仅保留获准的文件传输和端口转发。","畫面已收起。僅保留獲准的檔案傳輸和連接埠轉送。","The desktop is hidden. Only authorized file transfers and ports remain available.")
                    : home.s.inBackground ? d.t("画面已收起。获得授权的 Agent 仍可工作。","畫面已收起。已授權的 Agent 仍能工作。","Video is off. Authorized agents can still work.")
                    : (d.allowed(4) ? d.t("共享当前桌面，本机键鼠优先","共享目前桌面，本機鍵盤和滑鼠優先","Shared session · Local input takes priority")
                                   : d.t("仅查看 · Windows 未授权输入","僅檢視 · Windows 未授權輸入","View only · Input is disabled")))
                    : home.s.opening ? (home.s.needsHostApproval ? d.t("这台电脑要求每次连接都在本机确认。","這部電腦要求每次連線都在本機確認。","This PC asks for approval each time.")
                                       : home.s.awaitingPairCode ? d.t("输入 Windows 上的 6 位码，或在那台电脑点「允许」。","輸入 Windows 上的 6 位碼，或在那部電腦按「允許」。","Enter the six digits shown on Windows or click Allow on the PC.")
                                       : home.s.checkCodes ? d.t("请核对两端显示的代码。","請核對兩端顯示的代碼。","Compare the codes on both devices.")
                                       : d.t("接通后会自动打开远程画面。","接通後會自動開啟遠端畫面。","Your windows will open automatically."))
                    : home.readyHint
        RowLayout {
            visible: home.s.connected
            spacing: 8
            ZButton { d: home.ui; visible: home.s.inBackground; text: home.s.transfersOnly ? d.t("重新显示桌面","重新顯示桌面","Show desktop") : d.t("接管并显示","接管並顯示","Take over"); primary: true; glyph: "play"; onClicked: home.s.setBackground(false) }
            ZButton { d: home.ui; visible: d.allowed(3) && !home.s.inBackground; text: d.modeTitle; glyph: home.s.fusion ? "pc" : "fusion"; primary: true; onClicked: home.s.switchMode() }
            ZButton { d: home.ui; visible: home.s.fusion && !home.s.inBackground; text: d.t("应用","應用程式","Apps"); glyph: "grid"; onClicked: home.page(1) }
            ZButton { d: home.ui; text: d.stopTitle; danger: true; glyph: "off"; onClicked: home.s.endSession() }
        }
    }
    ZText {
        objectName: "idleNotice"
        d: home.ui; visible: !home.s.busy && !home.ui.accountProgress && !home.ui.codes && !home.showPairing && !home.serverOnline && !home.noLanResponse && !home.missingAddress && !home.keyUnavailable && !!text && !home.disconnected
        Layout.fillWidth: true; wrap: true; text: d.notice; color: d.warning
    }
    Box {
        id: opening
        d: home.ui
        objectName: "openingStatus"
        visible: home.s.opening && home.s.busy
        readonly property var times: home.s.startup || ({})
        readonly property real totalElapsed: elapsed + (times.priorMs || 0)
        property real elapsed: 0
        property var retryInfo: ({})
        readonly property bool readingIdentity: times.identity !== undefined && times.peer === undefined
        readonly property bool lanSetup: !home.s.selfHosted && !routed && !verified && !granted && times.peer !== undefined
        readonly property bool verified: times.verified !== undefined
        readonly property bool granted: times.granted !== undefined
        readonly property bool routed: times.route !== undefined
        // Count from approval, not from time spent typing a code. The
        // monitor list can be populated even when every window is closed.
        readonly property bool waiting: granted && home.s.connected && home.s.fusion &&
                !home.s.preview && !home.s.secureDesktop && !home.s.paused &&
                !home.s.inBackground && !home.s.hasFusionWindow && elapsed - times.granted >= 2000
        Timer {
            interval: 200; repeat: true; triggeredOnStart: true
            running: opening.visible
            onTriggered: {
                opening.elapsed = home.s.openingTime()
                opening.retryInfo = opening.times.reconnect === undefined ? ({}) : home.s.reconnectProgress()
            }
        }
        RowLayout {
            ColumnLayout {
                Layout.fillWidth: true; spacing: 4
                ZText {
                    objectName: "openingStage"
                    d: home.ui; strong: true; wrap: true; Layout.fillWidth: true
                    text: home.s.needsHostApproval ? d.t("请在 Windows 点「允许」","請在 Windows 按「允許」","Click Allow on the PC")
                        : home.s.awaitingPairCode ? d.t("等待 6 位配对码","等候 6 位配對碼","Waiting for your six-digit code")
                        : home.s.checkCodes ? d.t("等待确认","等候確認","Waiting for confirmation")
                        : opening.readingIdentity ? d.t("正在读取这台 Mac 的配对身份","正在讀取這部 Mac 的配對身分","Reading this Mac’s pairing identity")
                        : opening.retryInfo.waiting ? d.t("正在等待网络恢复","正在等待網路恢復","Waiting for a network")
                        : opening.retryInfo.offline ? d.t("已联网，正在等待 Windows 上线","已連網，正在等待 Windows 上線","Network ready. Waiting for the PC to come online.")
                        : opening.retryInfo.viaLan && opening.times.peer === undefined
                          ? d.t("已在附近发现原设备，正在核验","已在附近發現原裝置，正在驗證","Verifying the same PC on this network")
                        : opening.retryInfo.viaAccount && opening.times.peer === undefined
                          ? d.t("正在通过账号重新连接","正在透過帳號重新連線","Reconnecting through your account")
                        : opening.times.reconnect !== undefined && opening.times.peer === undefined
                          ? d.t("正在重新连接","正在重新連線","Reconnecting")
                        : home.s.secureDesktop ? d.t("正在显示 Windows 系统界面","正在顯示 Windows 系統介面","Opening the Windows system screen")
                        : home.s.requestedApp && home.s.requestedApp !== "@start"
                          ? d.t("正在连接并打开 %1","正在連線並開啟 %1","Connecting to open %1").arg(home.s.requestedApp)
                        : opening.times.decoded !== undefined ? d.t("正在显示画面","正在顯示畫面","Opening the first frame")
                        : opening.waiting ? d.t("已连接，暂无可显示的窗口","已連線，尚無可顯示的視窗","Connected. No windows to show yet.")
                        : opening.granted ? d.t("正在接收画面","正在接收畫面","Receiving video")
                        : opening.verified && !home.s.verifyingSaved ? (d.notice || d.t("等待 Windows 允许连接","等候 Windows 允許連線","Waiting for Windows"))
                        : opening.routed ? d.t("正在连接这台电脑","正在連線至這部電腦","Connecting to the PC")
                        : opening.lanSetup && !!home.s.reverseEndpoint ? d.t("等待 Windows 连到这台 Mac","等候 Windows 連到這部 Mac","Waiting for Windows to connect to this Mac")
                        : opening.lanSetup ? d.t("正在连接局域网电脑","正在連線至區域網路電腦","Connecting to the local PC")
                        : opening.times.peer !== undefined ? d.t("正在选择连接方式","正在選擇連線方式","Finding the best connection")
                        : d.t("正在查找设备","正在尋找裝置","Finding your PC")
                }
                ZText {
                    d: home.ui; muted: true; px: 12; Layout.fillWidth: true
                    readonly property string path: opening.routed ? d.connectionPath(home.s.routeKind) : ""
                    wrap: true
                    text: opening.waiting
                        ? (d.allowed(8) ? d.t("从开始菜单选择一个 Windows 应用。","從開始功能表選擇 Windows 應用程式。","Choose a Windows app from Start.")
                           : d.allowed(1) ? d.t("可切到整屏查看 Windows 桌面。","可切到整個桌面查看 Windows。","Switch to Desktop to see Windows.")
                           : d.t("请在 Windows 打开要查看的窗口。","請在 Windows 開啟要檢視的視窗。","Open a window on the PC to see it here."))
                        : opening.readingIdentity && opening.elapsed > 1500
                        ? d.t("请查看是否有 macOS 钥匙串提示。取消后也可以手动连接一次。","請查看是否有 macOS 鑰匙圈提示。取消後也可以手動連線一次。","Check for a macOS Keychain prompt. You can cancel and make a one-time connection instead.")
                        : opening.retryInfo.waiting
                          ? d.t("网络恢复后会自动重试，最多再等 %1 秒。","網路恢復後會自動重試，最多再等 %1 秒。","Will retry when connected. Up to %1 s left.").arg(opening.retryInfo.seconds)
                        : opening.retryInfo.attempt > 1 && !opening.routed
                          ? d.t("第 %1 次尝试，只恢复原设备的连接。","第 %1 次嘗試，只恢復原裝置的連線。","Attempt %1. Reconnecting to the same device.").arg(opening.retryInfo.attempt)
                        : opening.lanSetup && !!home.s.reverseEndpoint
                          ? d.t("在 Windows 手动连接中选「由 Windows 发起」，输入 %1。","在 Windows 手動連線中選「由 Windows 發起」，輸入 %1。","Under manual connections on the PC, choose From Windows and enter %1.").arg(home.s.reverseEndpoint)
                        : opening.lanSetup && opening.elapsed - opening.times.peer > 3500
                          ? d.t("请检查 Windows 是否允许被控，公用网络可能会阻止附近连接。","請檢查 Windows 是否允許控制，公用網路可能會阻擋附近連線。","Check Allow remote access on Windows. Public networks may block nearby connections.")
                        : [path, opening.totalElapsed > 3000 ? d.t("已用 %1 秒","已用 %1 秒","%1 s elapsed").arg(Math.floor(opening.totalElapsed/1000)) : ""].filter(Boolean).join("  ·  ")
                    visible: !!text
                }
            }
            ZButton {
                d: home.ui; small: true; quiet: true; glyph: "copy"
                visible: opening.lanSetup && !!home.s.reverseEndpoint
                hint: d.t("复制 Mac 地址","複製 Mac 位址","Copy Mac address")
                onClicked: {
                    if (home.s.reverseEndpoint) {
                        home.ui.shell.copyText(home.s.reverseEndpoint)
                        home.toast(d.t("已复制地址","已複製位址","Address copied"))
                    }
                }
            }
            ZButton {
                objectName: "openFusionStart"; d: home.ui; small: true; primary: true
                visible: opening.waiting && d.allowed(8)
                glyph: "grid"; text: d.t("打开应用","開啟應用程式","Open app")
                onClicked: if (!home.s.showWindowsStart()) home.page(1)
            }
            ZButton {
                objectName: "cancelOpening"
                visible: !opening.waiting
                hint: home.s.connected ? "" : "Esc  /  ⌘."
                d: home.ui; small: true; text: d.t("取消","取消","Cancel")
                onClicked: home.s.cancelOpening()
            }
        }
        Rectangle {
            visible: !opening.waiting
            Layout.fillWidth: true; implicitHeight: 4; radius: 2
            color: home.ui.faint
            Rectangle {
                height: parent.height; radius: 2; color: home.ui.accent
                width: parent.width * (opening.times.decoded !== undefined ? 1 : opening.granted ? .82 :
                                        opening.verified ? .62 : opening.routed ? .44 : opening.times.peer !== undefined ? .25 : .10)
                Behavior on width { enabled: opening.visible && !home.ui.reduce; NumberAnimation { duration: 155; easing.type: Easing.OutCubic } }
            }
        }
    }
    RowLayout {
        objectName: "failedStartup"
        visible: home.missingAddress || (!home.s.connected && !home.s.opening && home.s.failedStartup &&
                 (home.s.startup.unanswered === undefined || home.noLanResponse))
        ZText {
            d: home.ui; muted: true; wrap: true; Layout.fillWidth: true
            objectName: "failedStage"
            readonly property var last: home.s.startup || ({})
            readonly property string step: last.decoded !== undefined ? d.t("显示画面","顯示畫面","display")
                : last.granted !== undefined ? d.t("接收首帧","接收首幀","first frame")
                : last.verified !== undefined ? d.t("等待授权","等候授權","access approval")
                : last.route !== undefined ? d.t("核对身份","核對身分","identity check")
                : last.peer !== undefined ? d.t("建立网络连接","建立網路連線","network setup")
                : last.identity !== undefined ? d.t("读取配对身份","讀取配對身分","Keychain access")
                : last.request !== undefined ? d.t("等待设备响应","等候裝置回應","device response")
                : d.t("准备连接","準備連線","connection setup")
            text: home.s.incompatible ? d.t("协议不兼容。请查看两端版本并更新。","協定不相容。請檢查兩端版本並更新。","Incompatible protocol. Check the builds and update.")
                : home.missingAddress ? d.notice : home.keyUnavailable
                ? d.t("请先处理钥匙串提示。临时连接需在 Windows 重新确认。","請先處理鑰匙圈提示。暫時連線需在 Windows 重新確認。","Check the Keychain prompt. A one-time connection needs fresh approval on Windows.")
                : home.noLanResponse
                ? d.t("Windows 未响应，请检查被控开关和网络，或选择账号连接。","Windows 未回應，請檢查允許控制開關及網路，或選擇帳號連線。","No reply from Windows. Check remote access and the network, or use your account.")
                : d.t("连接在「%1」阶段结束，用时 %2 秒。可重试或导出脱敏诊断。",
                      "連線在「%1」階段結束，耗時 %2 秒。可重試或匯出去識別診斷。",
                      "Connection ended during %1 after %2 s. Retry or export a redacted report.")
                   .arg(step).arg(((last.stopped || 0) / 1000).toFixed(1))
        }
        ZButton {
            d: home.ui; small: true; objectName: "checkAfterFailure"
            text: d.t("连接体检","連線檢查","Connection check")
            onClicked: home.s.checkConnection()
        }
        ZButton {
            d: home.ui; small: true; primary: true
            objectName: "prepareOnce"
            text: d.t("设置单次连接","設定單次連線","Set up one-time access")
            visible: home.keyUnavailable && !!d.pref.lanKey && !!d.pref.rememberDevices
            onClicked: {
                // Leave a reviewable form. Never reuse the saved card's grant
                // or silently dial an address with a different identity.
                if (home.lastCard) {
                    home.resetPairForm()
                    home.watchNew = home.lastCard.watch
                }
                home.justOnce = true
                home.focusAddress()
            }
        }
        ZButton {
            d: home.ui; small: true
            objectName: "tryAccount"
            text: d.t("改用账号","改用帳號","Use account")
            visible: home.noLanResponse || home.missingAddress
            onClicked: home.showAccount()
        }
        ZButton {
            d: home.ui; small: true; primary: true; objectName: "findOnCurrentNetwork"
            visible: home.missingAddress
            text: d.t("重新查找","重新搜尋","Search again")
            onClicked: {
                home.resetPairForm()
                home.adding = true
                home.contentY = 0
                home.s.findHosts(true)
            }
        }
        ZButton {
            objectName: "retryUnanswered"
            d: home.ui; small: true; primary: true
            text: d.t("重试","重試","Retry")
            visible: home.noLanResponse && !home.showPairing && !!home.lastCard &&
                     home.localDevices.some(m => m.key === home.lastCard.key && m.direct)
            onClicked: {
                const card = home.lastCard
                if (card) home.connectCard(card.key, card.watch, card.view, card.prompt)
            }
        }
        ZButton {
            d: home.ui; small: true; quiet: true
            visible: !home.keyUnavailable && !home.noLanResponse && !home.missingAddress
            text: d.t("导出诊断","匯出診斷","Export diagnostics")
            onClicked: home.toast(home.s.exportStats() ? d.t("诊断已导出","診斷已匯出","Diagnostics exported")
                                                     : d.t("导出失败","匯出失敗","Export failed"))
        }
    }
    ZPopup {
        id: picker; objectName: "addDeviceDialog"; anchors.centerIn: Overlay.overlay
        // A PageFlow child is parented to its content column. On an empty
        // or short device list that column can be smaller than the dialog.
        parent: Overlay.overlay
        width: Math.min(516, Math.max(0, parent.width - 40))
        height: Math.min(490, Math.max(0, parent.height - 40))
        modal: true; focus: true; padding: 24; topPadding: 20; bottomPadding: 16
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        popupDesign: home.ui
        onClosed: { home.adding = false; form.contentY = 0 }
        onOpened: if (home.manual) address.forceActiveFocus()
        Shortcut { sequence: "Ctrl+L"; enabled: picker.visible; onActivated: home.focusAddress() }
        contentItem: ColumnLayout {
            spacing: 16
            PanelTitle {
                d: home.ui; text: d.t("添加设备","新增裝置","Add device"); glyph: "devices"; framed: true
                ZButton { d: home.ui; small: true; quiet: true; glyph: "close"; hint: d.t("关闭","關閉","Close"); onClicked: picker.close() }
            }
            Rectangle {
                color: home.ui.rail; radius: 12; implicitHeight: 43; Layout.fillWidth: true
                RowLayout {
                    anchors.fill: parent; anchors.margins: 4; spacing: 2; uniformCellSizes: true
                    ZButton {
                        objectName: "nearbyPairingTab"; d: home.ui; segment: true
                        text: d.t("附近设备","附近裝置","Nearby")
                        selected: !home.manual; quiet: !selected; Layout.fillWidth: true
                        onClicked: {
                            if (home.listen) home.changeDirection(false)
                            home.manual = false
                            form.contentY = 0
                        }
                    }
                    ZButton {
                        objectName: "manualPairing"; d: home.ui; segment: true
                        text: d.t("手动连接","手動連線","Manual connection")
                        selected: home.manual; quiet: !selected; Layout.fillWidth: true
                        onClicked: { home.focusAddress(); form.contentY = 0 }
                    }
                }
            }
            PageFlow {
                id: form; objectName: "pairingBody"
                d: home.ui; inset: 2; Layout.fillHeight: true; Layout.fillWidth: true
                Layout.minimumHeight: 0
                ZToggle {
                    d: home.ui; Layout.fillWidth: true; visible: home.manual
                    text: d.t("由对方发起连接","由對方發起連線","Let the other computer connect")
                    caption: home.listen ? d.t("使用本机地址，在 Windows 上发起连接。","使用本機位址，在 Windows 上發起連線。","Use this Mac’s address on Windows.")
                                         : d.t("输入同一局域网内 Windows 电脑的地址。","輸入同一區域網路內 Windows 電腦的位址。","Enter the address of a Windows PC on this network.")
                    on: home.listen
                    onUpdateValue: value => home.changeDirection(value)
                }
                RowLayout {
                    visible: home.canBrowse && home.picking && !home.manual
                    ZText {
                        d: home.ui; Layout.fillWidth: true; wrap: true; muted: true
                        strong: true
                        text: home.s.nearby.length ? d.t("发现 %1 台电脑","發現 %1 部電腦","Computers found · %1").arg(home.s.nearby.length)
                            : d.t("局域网设备","區域網路裝置","Local network")
                    }
                    ZButton {
                        d: home.ui; small: true; glyph: "refresh"; visible: !home.listen
                        text: home.s.finding ? d.t("停止","停止","Stop") : d.t("重新查找","重新尋找","Scan again")
                        onClicked: {
                            home.s.dismissStartup()
                            home.s.findHosts(!home.s.finding)
                        }
                    }
                }
                ColumnLayout {
                    visible: home.picking && !home.manual && !home.s.nearby.length
                    Layout.fillWidth: true
                    Layout.topMargin: Math.max(6, Math.floor((form.height - implicitHeight - 59) / 2))
                    spacing: 10
                    Rectangle {
                        Layout.alignment: Qt.AlignHCenter
                        implicitWidth: 48; implicitHeight: 48; radius: 15; color: home.ui.active
                        Glyph { anchors.centerIn: parent; name: home.s.finding ? "search" : "devices"; ink: home.ui.accent; size: 24 }
                    }
                    ZText {
                        d: home.ui; Layout.alignment: Qt.AlignHCenter; strong: true; px: 15
                        text: home.s.finding ? d.t("正在查找附近设备…","正在搜尋附近裝置…","Looking for nearby devices…")
                                            : d.t("暂未发现设备","尚未找到裝置","No devices found")
                    }
                    ZText {
                        d: home.ui; muted: true; Layout.fillWidth: true; wrap: true
                        horizontalAlignment: Text.AlignHCenter
                        text: d.t("请确认两台电脑在同一局域网，并在 Windows 上点「添加设备」。","請確認兩部電腦在同一區域網路，並在 Windows 上點「新增裝置」。","On the same local network, choose Add device in Zephpane on Windows.")
                    }
                    ZButton {
                        d: home.ui; small: true; quiet: true; Layout.alignment: Qt.AlignHCenter
                        glyph: "link"; text: d.t("输入设备地址","輸入裝置位址","Enter address")
                        onClicked: { home.focusAddress(); form.contentY = 0 }
                    }
                }
                Repeater {
                    model: home.s.nearby
                    delegate: ZButton {
                        required property string modelData
                        d: home.ui; visible: !home.manual && home.canBrowse && home.picking
                        Layout.fillWidth: true; implicitHeight: 48; start: true
                        glyph: "pc"; text: modelData
                        detail: (home.watchNew
                            ? d.t("仅观看","僅觀看","View only")
                            : d.t("开始配对","開始配對","Pair"))
                        onClicked: {
                            address.text = modelData
                            home.pair()
                        }
                    }
                }
                RowLayout {
                    visible: home.manual && home.picking && home.canBrowse
                    spacing: 8
                    ZInput {
                        id: address
                        objectName: "pairAddress"; visible: home.manual
                        d: home.ui; glyph: "link"; code: true
                        Layout.fillWidth: true
                        enabled: home.canBrowse
                        maximumLength: 128
                        placeholderText: home.listen ? d.t("这台 Mac 的局域网地址","這部 Mac 的區域網路位址","This Mac’s LAN address")
                                                     : d.t("Windows 地址，可省略端口","Windows 位址，可省略連接埠","Windows address, port optional")
                        onTextEdited: {
                            if (home.listen) home.followMac = false
                            home.s.dismissStartup()
                        }
                        onAccepted: home.pair()
                    }
                    ZButton {
                        objectName: "restoreMacAddress"
                        d: home.ui; glyph: "refresh"; small: true
                        visible: home.listen && !!home.suggestedMac && home.enteredAddress !== home.suggestedMac
                        hint: d.t("使用当前 Mac 地址","使用目前 Mac 位址","Use the current Mac address")
                        onClicked: {
                            home.followMac = true
                            address.text = home.suggestedMac
                            home.focusAddress()
                        }
                    }
                    ZButton { d: home.ui; glyph: "copy"; hint: d.t("复制本机地址","複製本機位址","Copy Mac address"); visible: home.listen; enabled: !!home.enteredAddress; onClicked: home.copyAddress() }
                }
                Flow {
                    Layout.fillWidth: true; spacing: 5
                    visible: home.manual && home.listen && home.canBrowse && home.picking && home.macAddresses.length > 1
                    Repeater {
                        model: home.macAddresses
                        ZButton {
                            required property string modelData
                            d: home.ui; small: true; text: modelData.split(":")[0]
                            selected: home.enteredAddress === modelData
                            hint: d.t("使用这个 Mac 地址","使用此 Mac 位址","Use this Mac address")
                            onClicked: {
                                home.followMac = modelData === home.suggestedMac
                                address.text = modelData
                                home.focusAddress()
                            }
                        }
                    }
                }
                ZText {
                    d: home.ui; muted: true; px: 12; wrap: true; Layout.fillWidth: true
                    visible: home.manual && (home.listen || home.invalidAddress) && home.canBrowse && home.picking
                    text: home.invalidAddress
                        ? d.t("请输入局域网地址，可省略默认端口 48730。跨网络请使用账号。","請輸入區域網路位址，可省略預設連接埠 48730。跨網路請使用帳號。","Enter a local IP address. Port 48730 is optional. Use your account across networks.")
                        : d.t("先点「等待连接」。在 Windows 的「允许本机被控」页展开手动连接，选「由 Windows 发起」并输入上方地址。",
                              "先按「等候連線」。在 Windows 的「允許控制本機」頁展開手動連線，選「由 Windows 發起」並輸入上方位址。",
                              "Click Listen. In Allow access on Windows, open manual connections, choose From Windows and enter this address.")
                }
                Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: home.ui.hairline; visible: once.visible || saveKey.visible }
                ZToggle {
                    id: once; objectName: "pairJustOnce"
                    d: home.ui; Layout.fillWidth: true
                    visible: (home.manual || home.justOnce || home.s.nearby.length > 0) &&
                             home.canBrowse && home.picking && !!d.pref.lanKey && !!d.pref.rememberDevices
                    text: d.t("仅连接这一次","僅連線這一次","Connect just once")
                    caption: d.t("这次不记住配对，需要在 Windows 上确认。","本次不記住配對，需要在 Windows 上確認。","Pair without saving this Mac. Confirm on Windows.")
                    on: home.justOnce
                    onUpdateValue: value => home.justOnce = value
                }
                DirectAccess {
                    id: saveKey; objectName: "usePairKey"
                    visible: home.canBrowse && home.picking && !on
                }
                ZButton {
                    d: home.ui; objectName: "connect"; primary: true
                    Layout.fillWidth: true; visible: home.manual
                    enabled: home.canBrowse && !!home.enteredAddress
                    text: home.listen ? d.t("等待连接","等候連線","Listen") : d.t("连接","連線","Connect")
                    glyph: "link"
                    onClicked: home.pair()
                }
            }
            Rectangle {
                Layout.fillWidth: true; implicitHeight: 1; color: home.ui.hairline
                Layout.leftMargin: -picker.leftPadding; Layout.rightMargin: -picker.rightPadding
            }
            RowLayout {
                ZChoice {
                    d: home.ui; current: home.watchNew; spread: true
                    Layout.preferredWidth: Math.min(210, picker.availableWidth - 106)
                    options: [[false, d.t("远程控制","遠端控制","Control")], [true, d.t("仅观看","僅觀看","View only")]]
                    onPicked: value => home.watchNew = value
                }
                Item { Layout.fillWidth: true }
                ZButton { objectName: "closePairing"; d: home.ui; text: d.t("取消","取消","Cancel"); onClicked: picker.close() }
            }
        }
    }
    Box {
        d: home.ui
        visible: !home.s.connected && (home.s.awaitingPairCode || home.s.checkCodes || !!home.ui.codes ||
            (!home.s.opening && home.s.busy && !home.serverOnline && !!home.ui.notice))
        ZText {
            objectName: "verificationNotice"
            d: home.ui; strong: true; color: home.s.busy ? d.accent : d.danger
            visible: !!text && !home.s.opening && !home.noLanResponse && !home.keyUnavailable
            wrap: true; Layout.fillWidth: true; text: d.notice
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
                Layout.fillWidth: true; maximumLength: 12
                font.pixelSize: 19; font.letterSpacing: text.length ? 5 : 0
                horizontalAlignment: TextInput.AlignHCenter
                // Submit only edits made in the field. Programmatic restoration
                // and focus changes must never send a saved or stale code.
                function submit(): void {
                    if (!visible || !acceptableInput || inputMethodComposing) return
                    // Windows displays two groups of three. A single optional
                    // separator and full-width digits are presentation only.
                    const digits = text.replace(/[-\s]/g, "")
                        .replace(/[０-９]/g, ch => String.fromCharCode(ch.charCodeAt(0) - 0xfee0))
                    if (/^[0-9]{6}$/.test(digits)) home.s.submitPairCode(digits)
                }
                onTextEdited: submit()
                inputMethodHints: Qt.ImhDigitsOnly | Qt.ImhNoPredictiveText | Qt.ImhSensitiveData
                validator: RegularExpressionValidator {
                    regularExpression: /[0-9０-９]{3}[-\s]?[0-9０-９]{3}/
                }
                placeholderText: d.t("6 位配对码","6 位配對碼","6-digit code")
                onVisibleChanged: {
                    clear()
                    if (visible) forceActiveFocus()
                }
                onAccepted: submit()
            }
            ZButton {
                d: home.ui; primary: true; objectName: "confirmNearby"
                text: d.t("配对","配對","Pair")
                enabled: pin.acceptableInput
                onClicked: pin.submit()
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

    SessionControls {
        d: home.ui
        onShowQuality: home.settings("general")
        onDiagnostics: home.diagnostics()
        onFiles: tab => home.files(tab)
        onToast: message => home.toast(message)
    }
    Box {
        d: home.ui
        visible: home.s.connected && !home.s.transfersOnly
        RowLayout {
            PanelTitle { d: home.ui; text: d.t("会话详情","工作階段詳細資訊","Session details"); glyph: "link" }
            ZButton {
                d: home.ui; glyph: "pin"; small: true
                objectName: "editDeviceName"
                visible: home.s.canSaveDevice
                text: home.editing ? d.t("取消","取消","Cancel") : d.t("设备名称与分组","裝置名稱和群組","Name & group")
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
            ZInput {
                id: deviceName; objectName: "sessionDeviceName"
                d: home.ui; maximumLength: 48; Layout.fillWidth: true
                placeholderText: d.t("设备名称","裝置名稱","Device name")
                onAccepted: home.saveName()
                Keys.onEscapePressed: home.editing = false
            }
            ZInput {
                id: group; d: home.ui; maximumLength: 42; Layout.fillWidth: true
                placeholderText: d.t("分组","群組","Group")
                onAccepted: home.saveName()
                Keys.onEscapePressed: home.editing = false
            }
            ZButton {
                d: home.ui; primary: true; text: d.t("保存","儲存","Save")
                enabled: !!deviceName.text.trim()
                onClicked: home.saveName()
            }
        }
        ZText {
            objectName: "connectionRoute"
            d: home.ui; text: home.s.connectionSummary
            wrap: true; strong: true; px: 13; Layout.fillWidth: true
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
                    Layout.fillWidth: true
                    ZText { d: home.ui; text: d.screen(screenRow.modelData, screenRow.index); strong: true; Layout.fillWidth: true }
                    ZText {
                        d: home.ui; text: d.screenStats(screenRow.modelData, false)
                        px: 12; muted: true; wrap: true; Layout.fillWidth: true
                    }
                }
                ZButton {
                    d: home.ui; visible: home.s.fusion && d.allowed(1) && !home.s.inBackground
                    text: d.t("临时查看","暫時檢視","Preview"); small: true
                    onClicked: home.s.showDesktop(screenRow.modelData.display, true, false)
                }
                ZButton {
                    d: home.ui; visible: d.allowed(1) && !home.s.inBackground
                    enabled: !home.s.layoutChanging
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
                enabled: !home.s.layoutChanging
                onClicked: home.s.showDesktop("", home.s.fusion, true)
            }
            ZButton {
                d: home.ui; glyph: "prefs"; small: true
                text: d.t("屏幕排列","螢幕排列","Display layout")
                visible: !!home.s.macScreens.length && !!home.s.monitors.length && d.allowed(1) &&
                         home.s.personalControl && !home.s.inBackground && !home.s.secureDesktop
                onClicked: home.screenLayout()
            }
            ZButton { d: home.ui; small: true; visible: home.s.preview; text: d.previewTitle; onClicked: home.s.hidePreview() }
            ZButton {
                d: home.ui; visible: d.allowed(2) && !home.s.inBackground && !home.s.secureDesktop
                enabled: !home.s.layoutChanging && !home.s.layoutPending
                small: true; glyph: "fusion"; selected: enabled && !!home.s.layoutDisplay && home.s.fusion
                text: d.t("高清融合","高畫質融合","HD Fusion") + (home.s.personalControl ?
                    "  ·  " + (home.s.hdScale ? home.s.hdScale + "%" : d.t("自动","自動","Auto")) : "")
                onClicked: home.s.planFusion(!home.s.fusion)
            }
            ZButton {
                d: home.ui; visible: (!!home.s.layoutDisplay || !!home.s.layoutPending) && d.allowed(65536)
                enabled: !home.s.layoutChanging; small: true; glyph: "back"
                text: home.s.layoutPending ? d.t("重试还原","重試還原","Retry restore") :
                      home.s.fusion ? d.t("切回标准融合","切回標準融合","Standard Fusion") :
                                     d.t("还原高清窗口","還原高畫質視窗","Restore HD windows")
                onClicked: home.s.fusion ? home.s.useStandardFusion() : home.s.restoreLayout()
            }
        }
        ZText {
            d: home.ui; visible: !!home.s.hdIssue
            color: home.s.layoutChanging ? d.accent : d.warning; wrap: true; px: 12; Layout.fillWidth: true
            text: home.s.hdIssue || ""
        }
        ZText {
            d: home.ui; visible: !!home.s.layoutDisplay && home.s.personalControl && !home.s.hdMatched
                                && !home.s.layoutChanging && !home.s.layoutPending
            muted: true; wrap: true; px: 12; Layout.fillWidth: true
            text: d.t("虚拟屏未能完全匹配所选档位，实际分辨率和缩放见上方。",
                      "虛擬螢幕未能完全符合所選選項，實際解析度和縮放見上方。",
                      "The virtual display could not match all settings. Its actual resolution and scale are shown above.")
        }
    }
    RunningWindows { d: home.ui; onApplications: home.page(1) }
    function screenLayout() {
        if (s.connected && s.personalControl && !s.secureDesktop && !s.inBackground &&
            s.macScreens.length && s.monitors.length && ui.allowed(1)) routes.open()
    }
    ScreenRoutes { id: routes; d: home.ui }
    RowLayout {
        visible: !home.s.opening && !home.s.connected
        Layout.fillWidth: true; spacing: 8
        ZText { d: home.ui; strong: true; px: d.headingSize; text: d.t("我的设备","我的裝置","My devices"); Layout.fillWidth: true }
        ZButton {
            objectName: "openAccount"; visible: !home.noLanResponse && !home.missingAddress; d: home.ui; quiet: true; small: true; glyph: "user"; trailingGlyph: "chevron"
            text: home.serverOnline ? d.t("账号在线","帳號上線","Signed in") : home.useService || d.accountProgress ? d.t("账号状态","帳號狀態","Account") : d.t("登录账号","登入帳號","Sign in")
            onClicked: home.showAccount()
        }
        ZButton {
            d: home.ui; small: true; quiet: true; glyph: "group"
            objectName: "manageDeviceGroups"; visible: !!d.pref.rememberDevices
            hint: d.t("设备分组","裝置群組","Device groups"); onClicked: folders.manage()
        }
    }
    DeviceFilterBar {
        id: filters
        groups: home.ui.pref.rememberDevices ? folders : null
        d: home.ui; current: home.filter
        visible: !home.s.opening && !home.s.connected && home.roster.length > 0
        pinnedSearch: home.roster.length > 2
        canRefresh: home.canBrowse
        refreshing: !!home.s.finding
        options: [
            ["all", d.t("全部","全部","All"), home.grouped.length],
            ["on", d.t("在线","線上","Online"), home.grouped.filter(m => home.online(m)).length],
            ["off", d.t("离线","離線","Offline"), home.grouped.filter(m => !home.online(m)).length],
            ["pinned", d.t("已固定","已固定","Pinned"), home.grouped.filter(m => !!m.pinned).length],
            ["near", d.t("附近","附近","Nearby"), home.grouped.filter(m => home.nearby(m)).length]
        ]
        onPicked: key => home.filter = key
        onRefresh: {
            home.s.refreshDeviceList()
            home.toast(d.t("已刷新设备列表","已重新整理裝置清單","Device list refreshed"))
        }
        onAccepted: {
            // Return reveals a unique match. Connecting still needs a click.
            if (home.accountMatches.length + home.filtered.length !== 1) return
            if (home.filtered.length && home.canBrowse) home.revealDevice(home.filtered[0].key)
            const row = home.accountMatches[0]
            if (row && row.state === "active") accountList.details = row.device + "/" + row.public_key
        }
    }
    ZText {
        d: home.ui; muted: true; wrap: true; Layout.fillWidth: true
        visible: !home.s.opening && !home.s.connected && (home.s.startupIssue || home.ui.shell.anotherViewer ||
            (!home.ui.accountProgress && ((!home.serverOnline && !home.localList) || home.s.account.state === "offline")))
        text: home.readyHint
    }
    AccountPane {
        id: accountList
        d: home.ui; choices: preferences; matches: home.accountMatches
        devices: home.accountRoster
        groups: folders
        hasLocal: home.localList
        onCheck: home.page(7)
        visible: home.serverOnline && !home.s.opening && !home.s.connected
    }
    Box {
        d: home.ui
        visible: !home.s.connected && !home.s.opening && !home.localList && !home.serverOnline && !home.ui.accountProgress
        PanelTitle { d: home.ui; glyph: "link"; text: d.t("连接你的第一台设备","連線到第一台裝置","Connect your first device") }
        ZText {
            d: home.ui; wrap: true; muted: true; Layout.fillWidth: true
            text: d.t("登录同一账号后设备会自动出现。也可以点击「添加设备」，在同一网络中配对。","登入同一帳號後會自動顯示裝置，也可在同一網路新增裝置。","Sign in on both devices or add a PC on the same network.")
        }
        ZButton { d: home.ui; glyph: "plus"; primary: true; visible: home.canBrowse; text: d.t("查找附近设备","尋找附近裝置","Find nearby devices"); onClicked: home.addDevice() }
    }
    PanelTitle {
        objectName: "lanDevices"; d: home.ui
        visible: home.serverOnline && home.localList && home.filtered.length > 0 && home.accountMatches.length > 0
        text: d.t("其他局域网设备","其他區域網路裝置","Other LAN devices")
        hint: home.filtered.length + ""
    }
    Box {
        d: home.ui; visible: filters.visible && !home.filtered.length && !home.accountMatches.length
        RowLayout {
            spacing: 14
            EntryIcon { d: home.ui; size: 39; glyph: "pc" }
            ZText {
                d: home.ui; wrap: true; muted: true; Layout.fillWidth: true
                text: home.search || folders.filtered ? d.t("没有匹配的设备","沒有相符的裝置","No matching devices")
                    : home.filter === "off" ? d.t("当前没有离线设备","目前沒有離線裝置","No devices offline")
                    : home.filter === "pinned" ? d.t("还没有固定的设备","尚未固定裝置","No pinned devices yet")
                    : home.filter === "near" ? d.t("附近暂未发现已配对的设备","附近尚未發現已配對的裝置","No paired devices nearby")
                    : d.t("当前没有在线设备","目前沒有線上裝置","No devices online")
            }
            ZButton {
                objectName: "resetDeviceFilter"
                d: home.ui; small: true
                text: d.t("显示全部","顯示全部","Show all")
                onClicked: home.clearSearch()
            }
        }
    }
    DeviceGrid {
        id: lanCards
        d: home.ui
        visible: count > 0
        model: JSON.parse(home.cardActions)
        card: Box {
            id: device
            required property int index
            readonly property var modelData: home.filtered[index] || ({ key: "", name: "", last: 0 })
            d: home.ui
            inset: d.pref.listMode && !d.pref.deviceGrid ? 10 : 16
            Layout.preferredWidth: 1
            Layout.minimumWidth: 0
            Layout.columnSpan: expanded || home.removeKey === modelData.key ? lanCards.columns : 1
            readonly property bool expanded: home.detailsKey === modelData.key
            readonly property bool idle: home.canBrowse && !home.s.connected
            readonly property var availableViews: home.ui.connectionViews(modelData)
            property bool permissions: false
            onExpandedChanged: if (!expanded) permissions = false
            readonly property string savedKey: "lan/" + modelData.key
            readonly property string chosenView: preferences.get(savedKey, "view")
            readonly property string view: home.ui.initialView(availableViews, chosenView,
                                                               modelData, !!modelData.personal)
            readonly property bool quickViews: !!modelData.personal && !!modelData.canInput && !!modelData.direct
            readonly property bool fresh: view === "hd" && !modelData.personal
            function reveal() {
                detailsButton.forceActiveFocus(Qt.TabFocusReason)
                home.contentY = Math.max(0, Math.min(mapToItem(home.contentItem, 0, 0).y - 8, home.contentHeight - home.height))
            }
            function toggleDetails() {
                home.removeKey = ""
                home.detailsKey = expanded ? "" : modelData.key
            }
            OneUseRequest {
                id: localRequest
                objectName: "lanRequest" + device.index
                d: home.ui; deviceName: device.modelData.name || ""
                target: device.modelData.key + "/" + device.view + "/" + device.modelData.canInput
                available: device.visible && device.idle && !!device.modelData.saved && !!device.modelData.direct
                hd: device.view === "hd"
                onSend: limit => home.s.connectDevice(device.modelData.key, false, device.view, true, limit)
            }
            function connectTo(watch, freshPrompt) {
                if (!modelData.direct) {
                    home.resetPairForm()
                    home.adding = true
                    home.contentY = 0
                    home.watchNew = watch
                    home.s.findHosts(true)
                    return
                }
                home.connectCard(modelData.key, watch, view, freshPrompt)
            }
            DeviceRow {
                d: home.ui
                objectName: "lanDevice" + device.index
                stacked: !!d.pref.deviceGrid && !device.expanded
                online: !!device.modelData.online
                title: device.modelData.name
                nameTag: [device.modelData.nameTag, folders.groupOf(device.modelData)].filter(Boolean).join(" · ")
                interactive: true
                onActivated: device.toggleDetails()
                onOptionsRequested: lanMenu.showMenu()
                subtitle: (device.modelData.online ? d.t("在线","線上","Online") :
                           (device.modelData.last
                            ? d.t("上次 ","上次 ","Last ") + Qt.formatDateTime(new Date(device.modelData.last), "MM/dd hh:mm")
                            : "Windows")) + "   ·   " +
                    (device.modelData.personal ? d.t("我的设备","我的裝置","My device") : device.modelData.saved ? d.t("已信任","已信任","Trusted") :
                                              d.t("需确认","需確認","Approval required")) +
                    "   ·   " + (device.view === "desktop" ? d.t("整屏","整個桌面","Desktop") :
                        device.view === "hd" ? d.t("高清融合","高畫質融合","HD Fusion") : d.t("标准融合","標準融合","Fusion"))
                ZButton {
                    id: detailsButton; d: home.ui; objectName: "deviceDetails"
                    trailingGlyph: device.expanded ? "caretUp" : "down"
                    text: d.t("连接设置","連線設定","Connection settings")
                    small: true; selected: device.expanded; quiet: !selected
                    hint: d.t("设备详情与视图","裝置詳細資料與檢視","Device details and view")
                    onClicked: device.toggleDetails()
                }
                ZButton {
                    d: home.ui; objectName: "watchDevice"; small: d.pref.listMode || !!d.pref.deviceGrid
                    enabled: device.idle; visible: !!device.modelData.direct
                    text: d.t("仅观看","僅觀看","View only")
                    onClicked: device.connectTo(true, false)
                }
                OfflineHelp {
                    d: home.ui; objectName: "localOffline" + device.index
                    identity: device.modelData.key; deviceName: device.modelData.name || ""
                    visible: !device.modelData.direct && home.serverOnline
                    enabled: device.idle; localOnly: true
                    onRefresh: home.s.refreshDeviceList()
                    onCheck: home.page(7)
                }
                RowLayout {
                    spacing: 1
                    visible: !!device.modelData.direct || !home.serverOnline
                    ZButton {
                        id: controlLocal
                        d: home.ui; objectName: "controlDevice"; small: d.pref.listMode || !!d.pref.deviceGrid
                        primary: true; enabled: device.idle && (!!device.modelData.direct || !home.serverOnline)
                        joinedRight: localModes.visible
                        hint: joinedRight ? d.viewAction(device.view) : ""
                        text: !device.modelData.direct ? d.t("查找设备","尋找裝置","Find device")
                            : device.fresh || !device.modelData.canInput ? d.t("申请控制","申請控制","Request control")
                            : d.t("控制","控制","Control")
                        onClicked: {
                            if (localRequest.available && !device.modelData.canInput) localRequest.present(true)
                            else device.connectTo(false, !device.modelData.canInput)
                        }
                    }
                    ConnectionModes {
                        id: localModes
                        objectName: "alternateView"; d: home.ui
                        target: device.modelData.key; current: device.view; available: device.availableViews
                        small: controlLocal.small; visible: device.quickViews && available.length > 1
                        enabled: device.idle
                        onChosen: view => home.connectCard(device.modelData.key, false, view, false)
                    }
                }
                DeviceActions {
                    id: lanMenu
                    d: home.ui; objectName: "lanMore" + device.index
                    identity: device.modelData.key; deviceName: device.modelData.name || ""
                    pinned: !!device.modelData.pinned
                    editable: device.idle && !!device.modelData.fingerprint && home.ui.pref.rememberDevices
                    removable: device.idle
                    onConfigure: {
                        home.removeKey = ""
                        home.detailsKey = identity
                        Qt.callLater(device.reveal)
                    }
                    onInspect: {
                        home.removeKey = ""
                        home.detailsKey = identity
                        device.permissions = true
                        Qt.callLater(() => { if (detailsToggle.visible) detailsToggle.forceActiveFocus(Qt.TabFocusReason) })
                    }
                    onRename: value => home.s.editDevice(identity, value, pinned)
                    onGroupRequested: folders.manage(device.modelData, deviceName)
                    onPin: home.s.pinDevice(identity)
                    onCheck: home.page(7)
                    onRemove: {
                        home.removeKey = identity
                        Qt.callLater(() => { if (cancelRemoval.visible) cancelRemoval.forceActiveFocus(Qt.TabFocusReason) })
                    }
                }
            }
            ColumnLayout {
                visible: device.expanded
                Layout.fillWidth: true; spacing: 10
                Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: home.ui.line }
                DeviceHistory { d: home.ui; cardKeys: folders.keys(device.modelData) }
                ConnectionChoices {
                    objectName: "deviceRoutes"; d: home.ui; routes: true; available: ["auto", "lan"]
                    current: preferences.get(device.savedKey, "route") === "lan" ? "lan" : "auto"
                    onPicked: value => { if (available.includes(value)) preferences.set(device.savedKey, "route", value) }
                }
                ConnectionChoices {
                    objectName: "deviceViews"; d: home.ui; routes: false; current: device.view
                    available: device.availableViews
                    onPicked: value => {
                        if (available.includes(value) && !home.s.selectDeviceView(device.modelData.key, value))
                            preferences.set(device.savedKey, "view", value)
                    }
                }
                ZButton {
                    id: detailsToggle; objectName: "devicePermissions"; d: home.ui; small: true; quiet: true
                    glyph: "shield"; trailingGlyph: device.permissions ? "caretUp" : "down"
                    text: d.t("权限与详情","權限與詳細資料","Permissions & details")
                    onClicked: device.permissions = !device.permissions
                }
                ZText {
                    objectName: "deviceTrustLimit"; visible: device.permissions || device.fresh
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
                    visible: device.permissions && !!device.modelData.saved && !device.modelData.personal && !!device.modelData.extraAccess
                    text: d.t("已记住的额外权限  ·  ","已記住的額外權限  ·  ","Saved extras  ·  ")
                          + d.savedExtras(device.modelData.extraAccess || 0)
                }
                ZText {
                    d: home.ui; muted: true; px: 12; wrap: true; Layout.fillWidth: true
                    visible: device.permissions && device.quickViews
                    text: device.modelData.agentAllowed ? d.t("上次连接时允许 AI Agent，可在 Windows 设备详情中关闭。","上次連線時允許 AI Agent，可在 Windows 裝置詳細資料中關閉。","AI Agent was allowed last time. Manage it in Windows device details.")
                          : d.t("AI Agent 默认关闭，可在 Windows 设备详情中开启。","AI Agent 預設關閉，可在 Windows 裝置詳細資料中開啟。","AI Agent is off by default. Enable it in Windows device details.")
                }
                ZText {
                    objectName: "previousHdHint"
                    d: home.ui; muted: true; px: 12; wrap: true; Layout.fillWidth: true
                    visible: !device.modelData.personal && device.modelData.view === "hd" && !device.chosenView && !!device.modelData.saved
                    text: d.previousHd
                }
                RowLayout {
                    visible: device.permissions && device.idle && !!device.modelData.fingerprint && !!home.ui.pref.rememberDevices
                    ZInput {
                        id: localName; d: home.ui; maximumLength: 48; Layout.fillWidth: true
                        placeholderText: device.modelData.name || d.t("设备名称","裝置名稱","Device name")
                        function rename() {
                            const name = text.trim()
                            if (!name) return
                            clear()
                            home.s.editDevice(device.modelData.key, name, !!device.modelData.pinned)
                        }
                        onAccepted: rename()
                        Keys.onEscapePressed: clear()
                    }
                    ZButton {
                        d: home.ui; small: true; enabled: !!localName.text.trim()
                        text: d.t("重命名","重新命名","Rename")
                        onClicked: localName.rename()
                    }
                }
                DirectAccess {
                    objectName: "devicePairKey"
                    visible: device.idle && !!device.modelData.direct && !device.modelData.saved && !home.showPairing
                }
                ZText {
                    d: home.ui; muted: true; px: 12; wrap: true; Layout.fillWidth: true
                    visible: device.permissions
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
                        objectName: "requestExtras"
                        onClicked: {
                            if (localRequest.available) localRequest.present(false)
                            else device.connectTo(false, true)
                        }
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
                ZButton { id: cancelRemoval; d: home.ui; small: true; text: d.t("取消","取消","Cancel"); onClicked: home.removeKey = "" }
                ZButton { d: home.ui; small: true; danger: true; text: d.t("移除","移除","Remove"); onClicked: { preferences.forget(device.savedKey); home.s.forget(home.removeKey); home.removeKey = "" } }
            }
        }
    }
    RecentApplications {
        d: home.ui
        device: home.recentDevice?.name || ""
        deviceId: home.recentDevice?.id || ""
        devices: home.recentOptions
        onSwitchDevice: deviceId => {
            if (!home.showRecents) return
            home.recentSelection = deviceId
            home.refreshRecent()
        }
        entries: home.showRecents && home.recentDevice ? home.recentDevice.items : []
        hasWorkspace: home.showRecents && !!home.recentDevice?.workspace
        onChooseWorkspace: {
            if (!home.recentDevice) return
            home.recentSelection = home.recentDevice.id
            home.chooseWorkspace()
        }
        onAllApps: if (home.recentDevice) home.catalog(home.recentDevice.id)
        onChosen: key => {
            const current = home.recentDevice
            if (!home.showRecents || !current) return
            if (!home.s.connectLibrary(current.id, key)) {
                if (!home.s.needsLanAddress)
                    home.toast(d.t("设备状态已变，请重新选择。","裝置狀態已變更，請重新選擇。","Device status changed. Choose the device again."))
                home.refreshRecent()
            }
        }
    }
}
