pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

PageFlow {
    id: access
    signal serverRequested()
    signal exitRequested()
    required property bool sharing
    required property string stateText
    readonly property Design ui: d
    readonly property var s: ui.session
    readonly property string phase: s.phase
    readonly property bool paused: phase === "paused"
    readonly property bool hosted: s.server.active && !!s.server.status.state
    readonly property bool occupied: s.busy || !!s.local.standby
    property bool listen: true
    property bool advanced: false
    property string macDraft: s.local.mac
    property string pcDraft: s.local.address
    readonly property string targetAddress: s.pairEndpoint(endpoint.text)
    readonly property bool invalidAddress: !s.busy && !!endpoint.text.trim() && !targetAddress
    readonly property string permissionHint: {
        if (s.local.trustFailed)
            return ui.t("读取授权记录失败，请在设备页刷新。","讀取授權記錄失敗，請在裝置頁重新整理。","Could not read permissions. Refresh the list in Devices.")
        if (s.local.confirmEach)
            return ui.t("每次连接都需要你在这里点允许。","每次連線都需要你在這裡點允許。","Each connection requires your confirmation here.")
        if (hosted && s.server.status.personalDevices)
            return ui.t("在 Mac 登录同一账号，选择这台电脑即可连接。","在 Mac 登入同一帳號，選擇這部電腦即可連線。","Sign in on your Mac with the same account and select this PC.")
        if (s.standby && s.local.nearby && !s.standbyGrants.control && !s.standbyGrants.watch)
            return ui.t("在 Mac 的附近设备里选中这台电脑，输入六位码或在这里点允许。","在 Mac 的附近裝置裡選取這部電腦，輸入六位碼或在這裡點允許。","Choose this PC in Nearby on your Mac. Enter the six digits or choose Allow here.")
        const control = s.standbyGrants.control
        const watch = s.standbyGrants.watch
        if (control > 0 && watch > 0)
            return ui.t("本机允许 %1 台 Mac 直接控制，另有 %2 台仅可观看。",
                        "本機允許 %1 部 Mac 直接控制，另有 %2 部僅可觀看。",
                        "Unattended access · Remote control %1 · View only %2").arg(control).arg(watch)
        if (control > 0)
            return ui.t("已配对 %1 台 Mac，可直接连接。",
                        "已配對 %1 部 Mac，可以直接連線。",
                        "%1 paired Mac(s) can connect directly.").arg(control)
        if (watch > 0)
            return ui.t("本机允许 %1 台 Mac 无人值守观看。远程控制仍需在这里确认。",
                        "本機允許 %1 部 Mac 無人值守觀看。遠端控制仍須在此確認。",
                        "View only · %1 authorized. Remote control still needs approval here.").arg(watch)
        return hosted
            ? ui.t("请在 Mac 上选择这台电脑，按提示确认。",
                   "請在 Mac 上選擇這部電腦，依提示確認。",
                   "Select this PC on your Mac and follow the prompts.")
            : ui.t("没有有效的局域网授权。请添加 Mac 并配对。",
                   "沒有有效的區域網路授權。請新增 Mac 並配對。",
                   "No current LAN access. Pair a Mac to get started.")
    }
    readonly property string guidance: {
        if (s.request.localOnly)
            return ui.t("已开启每次确认。请在这台电脑上允许或拒绝本次连接。",
                        "已開啟每次確認。請在這部電腦上允許或拒絕本次連線。",
                        "Confirmation is on. Allow or deny this connection on this PC.")
        if (s.request.pin)
            return ui.t("在 Mac 输入六位码，或在这台电脑上点「允许」。",
                        "在 Mac 輸入六位碼，或在這部電腦上按「允許」。",
                        "Enter the six-digit code on your Mac or click Allow on this PC.")
        if (s.agentStatus === 2)
            return ui.t("Agent 正在后台访问你允许的窗口。可在此暂停或结束本次连接。","Agent 正在背景存取你允許的視窗。可在此暫停或結束本次連線。","An agent is accessing approved windows in the background. Pause or end it here.")
        if (sharing && s.viewOnly)
            return ui.t("Mac 只能观看画面，不能控制键鼠或访问数据。","Mac 只能檢視畫面，不能控制鍵鼠或存取資料。","The Mac can only view the screen. Input and data access are off.")
        if (sharing && s.customAccess)
            return ui.t("远程键鼠已关闭。Mac 仍可使用你单独允许的功能。结束共享会收回本次所有权限。","遠端鍵鼠已關閉。Mac 仍可使用你另行允許的功能。結束分享會收回本次所有權限。","Remote input is off. The Mac still has the extra access you allowed. End sharing to stop all access for this session.")
        if (hosted && !sharing && occupied && !s.adding) {
            if (s.server.status.state === "offline")
                return s.idleStandby ? ui.t("正在重连账号，局域网仍可连接。","正在重新登入，區域網路仍可連線。","Reconnecting to your account. LAN access remains available.") : permissionHint
            if (s.server.status.pendingKey)
                return ui.t("有新设备申请加入账号。请核对公钥，批准后仍需单独授权远程控制。","有新裝置申請加入帳號。請核對公鑰，核准後仍須另外允許遠端控制。","A device wants to join your account. Check its key first. Remote access requires separate approval.")
            if (s.server.status.state === "online") return permissionHint
            if (s.server.status.state === "pending")
                return ui.t("请在已登录的设备上核对公钥并批准这台电脑。",
                            "請在已登入的裝置上核對公鑰並核准這部電腦。",
                            "Verify and approve this PC’s key on an already signed-in device.")
            if (s.server.status.state === "request")
                return ui.t("正在核对连接请求。请在「账号与协助」查看进度。",
                            "正在核對連線要求。請在「帳號與協助」檢視進度。",
                            "Checking a connection request. See Account & assistance for details.")
            return s.idleStandby ? permissionHint : ui.t("正在连接账号服务。","正在連線至帳號服務。","Connecting to the account service.")
        }
        switch (phase) {
        case "retrying": return ui.t("暂时不能接入。局域网恢复可用后会自动重试，你也可以暂停接入。","暫時無法接入。區域網路可用後會自動重試，你也可以暫停接入。","This PC is unavailable. Zephpane will retry automatically. You can suspend access at any time.")
        case "waiting": return s.adding
            ? ui.t("两分钟内可在附近设备找到此电脑。输入 6 位码，或在这里点允许。","兩分鐘內可在附近裝置找到這部電腦。輸入 6 位碼，或在此按允許。","Find this PC in Nearby within two minutes. Enter the six-digit code or click Allow here.")
            : s.standby
            ? permissionHint
            : !s.announcing
            ? ui.t("在 Mac 的「手动连接」输入下方地址。","在 Mac 的「手動連線」輸入下方位址。","Enter this address in Manual connection on your Mac.")
            : ui.t("在 Mac 查找附近设备，选择这台电脑。","在 Mac 尋找附近裝置，選取這部電腦。","Choose this PC in Nearby on your Mac.")
        case "connecting": return ui.t("请保持 Mac 上的 Zephpane 打开，等待连接。","請保持 Mac 上的 Zephpane 開啟，等候連線。","Keep Zephpane open on the Mac while connecting.")
        case "verify": return !s.request.codes
            ? ui.t("正在核对连接请求。","正在核對連線要求。","Checking the connection request.")
            : ui.t("请核对两端显示的代码，在本机的连接请求中选择本次权限。","請核對兩端顯示的代碼，在本機連線要求中選擇本次權限。","Check both codes, then choose permissions in the connection request on this PC.")
        case "desktopAway": return ui.t("画面与输入已暂停。请先回到 Windows 桌面。","畫面與輸入已暫停。請先回到 Windows 桌面。","Video and input are paused. Return to the Windows desktop to continue.")
        case "paused": return ui.t("远程输入已暂停，画面仍在共享。结束共享可断开连接。","遠端輸入已暫停，畫面仍在共享。結束共享可中斷連線。","Remote input is paused. The screen is still shared. End sharing to disconnect.")
        case "local": return ui.t("本机键鼠优先。停止操作后会自动交还远程控制。","本機鍵鼠優先。停止操作後將自動交回遠端控制。","Local input takes priority. Remote control resumes after you stop.")
        case "link": return ui.t("连接不稳定，已暂停远程输入。连接恢复后会丢弃之前的操作。","連線不穩定，已暫停遠端輸入。連線恢復後會捨棄之前的操作。","Remote input is on hold while the connection recovers. Older actions will be discarded.")
        case "sharing": return ui.t("Mac 正在使用已授权的功能。本机操作优先，你可以随时暂停或结束共享。","Mac 正在使用已授權的功能。本機操作優先，你可以隨時暫停或結束共享。","The Mac has the access you approved. Use this PC to take over, pause input or end sharing.")
        case "stopping": return ui.t("正在收回本次权限并关闭连接。","正在收回本次權限並關閉連線。","Ending access and closing the connection.")
        default: return ui.t("由 Mac 控制这台 Windows 电脑。两种连接方式都共享当前桌面，本机键鼠优先。","由 Mac 控制這部 Windows 電腦。兩種連線方式皆共享目前桌面，本機鍵鼠優先。","A Mac can control this PC using either connection method. You share the current desktop and local input takes priority.")
        }
    }
    signal scopeRequested()
    signal folderRequested()
    signal localPriorityRequested()
    signal checkRequested()
    function focusAddress() {
        if (!occupied) {
            advanced = true
            endpoint.forceActiveFocus()
            endpoint.selectAll()
        }
    }
    function addMac() {
        if (occupied && (!s.idleStandby || s.adding)) return
        contentY = 0
        listen = true
        pcDraft = s.local.address
        s.pairNearby()
    }
    function start() {
        if (!occupied && targetAddress) {
            if (s.share(listen, endpoint.text)) contentY = 0
        }
    }
    DeviceBanner {
        d: access.ui; glyph: "shield"; eyebrow: "WINDOWS"
        title: access.occupied ? access.stateText : d.t("共享这台电脑","共享這部電腦","Share this PC")
        summary: access.guidance
        ZButton {
            d: access.ui; objectName: "pauseRemote"
            visible: access.sharing && access.phase !== "desktopAway" && !access.s.viewOnly && !access.s.customAccess; glyph: access.paused ? "play" : "pause"
            text: access.paused ? d.t("恢复操作","恢復操作","Resume input") : d.t("暂停操作","暫停操作","Pause input")
            onClicked: access.s.pause(!access.paused)
        }
        ZButton {
            d: access.ui; visible: access.occupied; enabled: access.phase !== "stopping"
            glyph: "off"; danger: true; objectName: "stopRemote"
            text: access.sharing ? d.t("结束共享","結束共享","End sharing") : access.s.standby ? d.t("暂停接入","暫停接入","Suspend access") : d.t("停止连接","停止連線","Cancel")
            onClicked: access.s.stop()
        }
        ZButton {
            d: access.ui; primary: true; glyph: "play"; objectName: "readyRemote"
            visible: !access.occupied && access.s.resumable
            text: d.t("恢复接入","恢復接入","Resume access")
            onClicked: access.s.ready(true)
        }
        ZButton {
            d: access.ui; primary: !access.s.resumable; glyph: "plus"; objectName: "pairMac"
            visible: !access.occupied || access.s.idleStandby
            text: access.s.adding ? d.t("取消添加","取消新增","Cancel pairing") : d.t("添加 Mac","新增 Mac","Add a Mac")
            onClicked: {
                if (access.s.adding) { access.s.cancelPairing(); return }
                access.addMac()
            }
        }
    }
    Box {
        id: interruption
        d: access.ui
        inset: 14
        readonly property var report: access.s.lastInterruption
        visible: !!report.time && !access.sharing
        RowLayout {
            ZText {
                d: access.ui; wrap: true; Layout.fillWidth: true
                objectName: "lastInterruptionText"
                text: {
                    const info = interruption.report
                    if (!info.time) return ""
                    if (!info.restarted)
                        return d.t("%1  Windows 切换了桌面，上次共享已结束。完成本机确认或解锁后，可从 Mac 重新连接。",
                                   "%1  Windows 切換了桌面，上次分享已結束。完成本機確認或解鎖後，可從 Mac 重新連線。",
                                   "%1  Sharing ended when the Windows desktop became unavailable. Reconnect from the Mac after approval or unlock.").arg(info.time)
                    const reason = info.code ? " (" + info.code + ")" : ""
                    return d.t("%1  Zephpane 已从异常退出中恢复%2。上次连接的操作已清除。",
                               "%1  Zephpane 已從意外結束中復原%2。上次連線的操作已清除。",
                               "%1  Zephpane restarted after a crash%2. Previous input was discarded.").arg(info.time).arg(reason)
                }
            }
            ZButton {
                d: access.ui; quiet: true; small: true
                objectName: "dismissInterruption"
                text: d.t("知道了","知道了","Dismiss")
                onClicked: access.s.dismissInterruption()
            }
        }
    }
    Box {
        d: access.ui; visible: access.s.agentStatus === 1
        RowLayout {
            ZText {
                d: access.ui; wrap: true; Layout.fillWidth: true
                text: d.t("已允许这台 Mac 的 Agent 在 15 分钟内后台接入一次。","已允許這部 Mac 的 Agent 在 15 分鐘內背景接入一次。","One background agent invitation is open for up to 15 minutes.")
            }
            ZButton {
                d: access.ui; danger: true; small: true
                text: d.t("撤销接入","撤銷接入","Revoke invitation")
                onClicked: access.s.cancelAgentInvitation()
            }
        }
    }
    ZButton {
        d: access.ui; quiet: true; glyph: "prefs"; visible: !access.occupied
        text: access.advanced ? d.t("收起手动连接","收合手動連線","Hide manual connection") : d.t("手动连接与反向连接","手動連線與反向連線","Manual and reverse connections")
        onClicked: access.advanced = !access.advanced
    }
    Box {
        d: access.ui; visible: (access.advanced && !access.occupied) || (access.phase === "waiting" && (!access.s.standby || access.s.adding))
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
                maximumLength: 128
                text: access.listen ? (access.s.listeningAddress || access.pcDraft) : access.macDraft
                placeholderText: access.listen ? d.t("本机局域网地址","本機區域網路位址","This PC’s LAN address") : d.t("输入 Mac 的局域网地址","輸入 Mac 的區域網路位址","Mac LAN address")
                onTextEdited: { if (access.listen) access.pcDraft = text; else access.macDraft = text }
                onAccepted: access.start()
            }
            ZButton {
                d: access.ui; visible: access.listen; glyph: "copy"; enabled: !!access.targetAddress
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
                enabled: !access.invalidAddress
                hint: d.t("保存 Mac 地址","儲存 Mac 位址","Save Mac address")
                onClicked: if (access.s.saveMac(endpoint.text)) access.macDraft = access.s.local.mac
            }
            ZButton {
                d: access.ui; objectName: "startRemote"; visible: !access.s.busy
                primary: true; glyph: "arrow"; enabled: !!access.targetAddress
                text: access.listen ? d.t("等待连接","等候連線","Listen") : d.t("连接","連線","Connect")
                onClicked: access.start()
            }
        }
        ZText {
            d: access.ui; wrap: true; muted: true; Layout.fillWidth: true; visible: !access.s.busy
            color: access.invalidAddress ? d.warning : d.quiet
            text: access.invalidAddress
                ? d.t("请输入局域网 IPv4 地址，可省略端口。跨网络请使用账号。","請輸入區域網路 IPv4 位址，可省略連接埠。跨網路請使用帳號。","Enter a local IPv4 address. The port is optional. Use your account across networks.")
                : access.listen ? d.t("点「等待连接」，在 Mac 的「手动连接」输入上方地址。","按「等候連線」，在 Mac 的「手動連線」輸入上方位址。","Choose Listen, then enter this address under Manual connection on your Mac.")
                                : d.t("在 Mac 的「手动连接」选「反向连接」，点「等待连接」。在这里输入 Mac 地址，可省略端口。",
                                      "在 Mac 的「手動連線」選「反向連線」，按「等候連線」。在這裡輸入 Mac 位址，可省略連接埠。",
                                      "Under Manual connection on your Mac, choose Reverse and click Listen. Enter the Mac address here. The port is optional.")
        }
        ZToggle {
            d: access.ui; Layout.fillWidth: true; visible: access.phase === "waiting"
            text: d.t("等待时允许局域网发现","等候時允許區域網路探索","Discoverable while waiting")
            on: access.s.announcing
            onUpdateValue: value => access.s.discover(value)
        }
    }
    Box {
        d: access.ui; visible: !access.s.busy || access.s.idleStandby || access.phase === "retrying"
        DeviceRow {
            d: access.ui; glyph: "link"; objectName: "hostServer"
            interactive: !access.s.busy || access.s.idleStandby || access.phase === "retrying"
            onActivated: access.serverRequested()
            title: d.t("自建账号与临时协助","自建帳號與臨時協助","Self-hosted account & help")
            subtitle: access.hosted
                ? d.t("查看设备身份、批准申请或生成一次性协助码","檢視裝置身分、核准申請或產生單次協助碼","Review identities, approve devices or create a one-time code")
                : access.s.standby
                ? d.t("登录可跨网连接，同一网络仍优先直连。","登入可跨網連線，同一網路仍優先直連。","Sign in to connect over the internet. Local connections still take priority.")
                : d.t("使用自己的服务器或一次性协助码","使用自己的伺服器或單次協助碼","Use your server or a one-time code")
            ZButton {
                objectName: "openServer"; enabled: !access.s.busy || access.s.idleStandby || access.phase === "retrying"
                d: access.ui; text: d.t("打开","開啟","Open"); glyph: "arrow"
                onClicked: access.serverRequested()
            }
        }
    }
    Box {
        d: access.ui; visible: !access.s.busy || access.s.idleStandby || access.phase === "retrying"
        PanelTitle { d: access.ui; glyph: "shield"; text: d.t("无人值守","無人值守","Unattended access") }
        RemoteAccessSwitch {
            objectName: "accessAllowRemote"; d: access.ui; Layout.fillWidth: true
            caption: d.t("开启后等待连接，仍需账号或配对授权。","開啟後等待連線，仍需帳號或配對授權。",
                         "Accept requests from authorized accounts and paired devices.")
        }
        ZText {
            d: access.ui; Layout.fillWidth: true; muted: true; wrap: true
            text: access.s.server.hasLogin
                ? access.s.server.automatic
                  ? d.t("启动时会自动登录。能否连接取决于「允许本机被控」。","啟動時會自動登入。能否連線取決於「允許控制本機」。","Sign-in is automatic. The remote access switch controls connections.")
                  : d.t("登录已加密保存。打开自建服务即可恢复登录。","登入已加密儲存。開啟自建服務即可恢復登入。","Your sign-in is encrypted. Open Server to resume it.")
                : access.hosted
                ? d.t("本次登录期间有效。退出账号或退出 Zephpane 后需重新登录。","本次登入期間有效。登出帳號或結束 Zephpane 後須重新登入。","Sign in again after quitting Zephpane or signing out of your server.")
                : access.phase === "retrying"
                ? d.t("正在尝试恢复待命，当前无法连接。","正在嘗試恢復待命，目前無法連線。","Trying to resume standby. Connections are unavailable.")
                : access.s.standby
                ? d.t("已开启。可在「权限管理」中查看或撤销已保存的权限。","已啟用。可在「權限管理」中查看或撤銷已儲存的權限。","Enabled. Review or revoke saved access in Permissions.")
                : d.t("配对时保留「记住这台 Mac」，下次就能直接连接。","配對時保留「記住這部 Mac」，下次就能直接連線。","Keep this Mac remembered during pairing to connect directly next time.")
        }
        ZToggle {
            objectName: "allowPrivacy"
            d: access.ui; Layout.fillWidth: true
            enabled: !access.occupied || access.s.idleAccess
            text: d.t("允许本人设备开启隐私屏","允許本人裝置開啟隱私螢幕","Allow privacy screen for my devices")
            caption: d.t("只允许本人控制时手动遮挡实体屏。每次连接时默认不遮挡。",
                         "僅允許本人控制時手動遮蔽實體螢幕。每次連線時預設不遮蔽。",
                         "Only personal control sessions can blank the physical display. Each session starts with the display visible.")
            on: !!access.s.local.allowPrivacy
            onUpdateValue: value => access.s.setPreference("allowPrivacy", value)
        }
        ZToggle {
            objectName: "confirmEach"
            d: access.ui; Layout.fillWidth: true
            enabled: !access.occupied || access.s.idleAccess
            text: d.t("每次连接需在本机确认","每次連線需在本機確認","Confirm every connection on this PC")
            caption: d.t("适合共用电脑。我的设备也需要你在这里点允许。","適合共用電腦。我的裝置也需要你在這裡點允許。","For shared PCs. Even your own devices must be approved here.")
            on: !!access.s.local.confirmEach
            onUpdateValue: value => access.s.setPreference("confirmEach", value)
        }
        ZToggle {
            d: access.ui; visible: access.s.server.hasLogin; Layout.fillWidth: true
            enabled: !access.occupied || access.s.idleAccess
            text: d.t("启动时自动登录账号","啟動時自動登入帳號","Sign in at launch")
            objectName: "accountAtLaunch"; on: access.s.server.automatic
            onUpdateValue: value => access.s.server.loginOption("automatic", value)
        }
        ZToggle {
            d: access.ui; visible: access.s.server.hasLogin; Layout.fillWidth: true
            enabled: !access.occupied || access.s.idleAccess
            text: d.t("网络恢复后重新登录","網路恢復後重新登入","Sign back in when the network recovers")
            objectName: "accountRestore"; on: access.s.server.reconnect
            onUpdateValue: value => access.s.server.loginOption("retry", value)
        }
        ZToggle {
            d: access.ui; Layout.fillWidth: true; enabled: !access.occupied || access.s.idleAccess; visible: !!access.s.local.canLogin
            text: d.t("登录 Windows 后自动启动","登入 Windows 後自動啟動","Launch when I sign in to Windows")
            on: !!access.s.local.login
            onUpdateValue: value => access.s.setPreference("login", value)
        }
        ZToggle {
            d: access.ui; Layout.fillWidth: true; enabled: (!access.occupied || access.s.idleAccess) && !!access.s.local.tray
            text: d.t("异常退出后重新启动","意外結束後重新啟動","Restart after a crash")
            objectName: "recoverCrash"
            on: !!access.s.local.recoverCrash
            caption: access.s.recoveryStatus === "managed"
                ? d.t("本次登录期间最多尝试恢复一次。主动退出后不会重启。","此次登入期間最多嘗試復原一次。主動結束後不會重啟。","One recovery attempt per sign-in. Quitting prevents a restart.")
                : access.s.recoveryStatus === "armed"
                ? d.t("本次恢复进程正在运行。正常退出会一同关闭。","此次復原程序正在執行。正常結束會一同關閉。","Recovery helper running. Quitting closes both processes.")
                : access.s.recoveryStatus === "cooldown"
                ? d.t("已恢复，三分钟内不会重复重启。","已復原，三分鐘內不會重複啟動。","Recovered. Further restarts paused for three minutes.")
                : access.s.recoveryStatus === "failed"
                ? d.t("未能启用恢复，请关闭后重新开启。","未能啟用復原，請關閉後重新開啟。","Could not start recovery. Turn this option off and on to retry.")
                : d.t("需要开启自动待命。主动退出后不会重启。","需要開啟自動待命。主動結束後不會重啟。","Requires automatic standby. Quitting prevents a restart.")
            onUpdateValue: value => access.s.setPreference("recoverCrash", value)
        }
        ZToggle {
            d: access.ui; Layout.fillWidth: true; enabled: (!access.occupied || access.s.idleAccess) && !!access.s.local.tray
            text: d.t("关闭主窗口后留在托盘","關閉主視窗後留在系統匣","Keep running in the tray when closed")
            on: !!access.s.local.closeToTray && !!access.s.local.tray
            onUpdateValue: value => access.s.setPreference("closeToTray", value)
        }
        ZToggle {
            d: access.ui; Layout.fillWidth: true; enabled: !access.occupied || access.s.idleAccess
            text: d.t("开始共享时自动收起主窗口","開始分享時自動收合主視窗","Hide the main window when sharing starts")
            on: !!access.s.local.hideOnShare
            onUpdateValue: value => access.s.setPreference("hideOnShare", value)
        }
        ZButton {
            d: access.ui; small: true; quiet: true; glyph: "off"
            objectName: "quitWorkspace"; visible: !!access.s.local.tray
            text: d.t("退出 Zephpane","結束 Zephpane","Quit Zephpane")
            hint: d.t("彻底退出后，此电脑将不再接受连接。","完全結束後，這部電腦不再接受連線。","Quit completely and stop accepting connections.")
            onClicked: access.exitRequested()
        }
    }
    HostSystem {
        d: access.ui
        onCheckRequested: access.checkRequested()
    }
    RowLayout {
        visible: !access.occupied
        ZButton { d: access.ui; quiet: true; glyph: "grid"; text: d.t("应用范围","應用程式範圍","App scope"); onClicked: access.scopeRequested() }
        ZButton { d: access.ui; quiet: true; glyph: "folder"; text: d.windowsFolder; onClicked: access.folderRequested() }
        ZButton { d: access.ui; quiet: true; glyph: "prefs"; text: d.t("本机优先","本機優先","Local control"); onClicked: access.localPriorityRequested() }
    }
}
