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
    readonly property bool occupied: s.busy || hosted
    property bool listen: true
    property bool advanced: false
    property string macDraft: s.local.mac
    property string pcDraft: s.local.address
    readonly property string permissionHint: {
        if (s.local.trustFailed)
            return ui.t("读取授权记录失败，请在设备页刷新。","讀取授權記錄失敗，請在裝置頁重新整理。","Could not read permissions. Refresh the list in Devices.")
        if (s.local.folderSelected)
            return ui.t("已为临时协助单独选择目录。恢复默认目录即可待命。",
                        "本次使用了個人目錄。還原預設交換目錄後才能無人值守。",
                        "Restore the default Exchange folder to enable unattended access.")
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
            return ui.t("本机允许 %1 台 Mac 无人值守控制。可在设备页查看或撤销授权。",
                        "本機允許 %1 部 Mac 無人值守控制。可在裝置頁檢視或撤銷授權。",
                        "Unattended control · %1 authorized. Manage access in Devices.").arg(control)
        if (watch > 0)
            return ui.t("本机允许 %1 台 Mac 无人值守观看。远程控制仍需在这里确认。",
                        "本機允許 %1 部 Mac 無人值守觀看。遠端控制仍須在此確認。",
                        "View only · %1 authorized. Remote control still needs approval here.").arg(watch)
        return hosted
            ? ui.t("此账号还没有无人值守授权。先在 Mac 发起连接，核对代码后在这里允许。",
                   "此帳號還沒有無人值守授權。先在 Mac 發起連線，核對代碼後在此允許。",
                   "No unattended access on this account. Connect from the Mac, compare codes and approve here.")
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
        if (hosted) {
            if (s.server.status.state === "offline")
                return ui.t("暂时无法接入。正在重连自建服务，局域网接入保持关闭。","暫時無法接入。正在重新連線至自建服務，區域網路接入維持關閉。","Reconnecting to your server. Direct LAN pairing stays off.")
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
            return ui.t("正在连接自建服务，暂时不能接入。","正在連線至自建服務，暫時無法接入。","Connecting to your server. Access is not available yet.")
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
        case "desktopAway": return ui.t("画面与输入已暂停。回到原桌面并在 Mac 确认后才能继续。","畫面與輸入已暫停。回到原桌面並在 Mac 確認後才能繼續。","Video and input are paused. Return to the same desktop and confirm on the Mac to continue.")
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
        if (!occupied && endpoint.text.trim()) {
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
            text: access.hosted ? d.t("退出账号","登出帳號","Sign out") : access.sharing ? d.t("结束共享","結束共享","End sharing") : access.s.standby ? d.t("暂停接入","暫停接入","Suspend access") : d.t("停止连接","停止連線","Cancel")
            onClicked: access.s.stop()
        }
        ZButton {
            d: access.ui; primary: true; glyph: "play"; objectName: "readyRemote"
            visible: !access.occupied && access.s.resumable
            enabled: !access.s.local.folderSelected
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
                maximumLength: 21
                text: access.listen ? (access.s.listeningAddress || access.pcDraft) : access.macDraft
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
        d: access.ui; visible: !access.s.busy || access.s.idleStandby || access.phase === "retrying"
        DeviceRow {
            d: access.ui; glyph: "link"; objectName: "hostServer"
            interactive: !access.s.busy || access.s.idleStandby || access.phase === "retrying"
            onActivated: access.serverRequested()
            title: d.t("自建服务与协助","自建服務與協助","Server & assistance")
            subtitle: access.hosted
                ? d.t("查看设备身份、批准申请或生成一次性协助码","檢視裝置身分、核准申請或產生單次協助碼","Review identities, approve devices or create a one-time code")
                : access.s.standby
                ? d.t("登录账号后可在外网连接，关闭登录页会返回局域网。","登入帳號後可從外網連線，關閉登入頁會返回區域網路。","Sign in for internet access. Close the form to return to LAN.")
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
        ZText {
            d: access.ui; Layout.fillWidth: true; muted: true; wrap: true
            text: access.s.server.hasLogin
                ? access.s.server.automatic
                  ? d.t("已开启自建服务自动待命。退出账号会清除登录凭据。","已開啟自建服務自動待命。登出帳號會清除登入憑證。","Server standby is on. Signing out removes the saved sign-in.")
                  : d.t("登录已加密保存。打开自建服务即可恢复登录。","登入已加密儲存。開啟自建服務即可恢復登入。","Your sign-in is encrypted. Open Server to resume it.")
                : access.hosted
                ? d.t("本次登录期间有效。退出账号或退出 Zephpane 后需重新登录。","本次登入期間有效。登出帳號或結束 Zephpane 後須重新登入。","Sign in again after quitting Zephpane or signing out of your server.")
                : access.phase === "retrying"
                ? d.t("正在尝试恢复待命，当前无法连接。","正在嘗試恢復待命，目前無法連線。","Trying to resume standby. Connections are unavailable.")
                : access.s.standby
                ? d.t("已开启。可在设备页查看或撤销已保存的权限。","已啟用。可在裝置頁查看或撤銷已儲存的權限。","Enabled. Review or revoke saved access in Devices.")
                : access.s.local.folderSelected
                ? d.t("临时协助选定的目录仅限本次。恢复默认目录即可待命。","個人目錄僅限本次使用。還原預設交換目錄後可待命。","Switch back to Exchange before enabling unattended access.")
                : d.t("配对时保留「记住这台 Mac」，下次就能直接连接。","配對時保留「記住這部 Mac」，下次就能直接連線。","Keep this Mac remembered during pairing to connect directly next time.")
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
            enabled: (!access.occupied || access.s.idleAccess) && !access.s.standby && !access.s.local.folderSelected
            text: d.t("启动后自动连接自建服务并待命","啟動後自動連線至自建服務並待命","Go online with my server at launch")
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
        ZText {
            objectName: "serviceState"
            d: access.ui; Layout.fillWidth: true; visible: !!access.s.local.managed
            wrap: true; maximumLineCount: 4
            text: d.t("Windows 服务已连接。只在你登录后运行，锁屏或出现系统授权窗口时暂停远程操作。",
                      "Windows 服務已連線。只在你登入後執行，鎖定螢幕或出現系統授權視窗時暫停遠端操作。",
                      "Windows service connected. Runs after sign-in. Remote control pauses on lock or a secure prompt.")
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
                ? d.t("Windows 服务会在本次登录期间尝试恢复一次。主动退出后不会重启。","Windows 服務會在此次登入期間嘗試復原一次。主動結束後不會重啟。","The Windows service can retry once per sign-in. Quitting prevents a restart.")
                : access.s.recoveryStatus === "armed"
                ? d.t("本次恢复进程正在运行。正常退出会一同关闭。","此次復原程序正在執行。正常結束會一同關閉。","Recovery helper running. Quitting closes both processes.")
                : access.s.recoveryStatus === "cooldown"
                ? d.t("已恢复，三分钟内不会重复重启。","已復原，三分鐘內不會重複啟動。","Recovered. Further restarts paused for three minutes.")
                : access.s.recoveryStatus === "failed"
                ? d.t("未启动恢复进程，请关闭后重新开启。","復原程序未啟動，請關閉後重新開啟。","Could not start recovery. Turn this option off and on to retry.")
                : d.t("启用自动待命后，本机辅助进程会在崩溃时重启应用。","啟用自動待命後，本機輔助程序會在當機時重新啟動應用程式。","With automatic standby enabled, a local helper restarts the app after a crash.")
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
    RowLayout {
        visible: !access.occupied
        ZButton { d: access.ui; quiet: true; glyph: "grid"; text: d.t("应用范围","應用程式範圍","App scope"); onClicked: access.page(1) }
        ZButton { d: access.ui; quiet: true; glyph: "folder"; text: d.windowsFolder; onClicked: access.page(4) }
        ZButton { d: access.ui; quiet: true; glyph: "prefs"; text: d.t("本机优先","本機優先","Local control"); onClicked: access.page(3) }
    }
}
