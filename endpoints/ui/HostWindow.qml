pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ApplicationWindow {
    id: root
    required property var session
    width: 1036; height: 706; minimumWidth: 812; minimumHeight: 555
    visible: false; title: "Zephpane" // HostWorkspaceModel positions before showing.
    color: design.canvas
    property int section: 0
    property bool quitting: false
    readonly property bool compact: design.pref.compact || width < 920
    readonly property string phase: session.phase
    readonly property bool signedIn: session.server.active && !!session.server.status.state
    readonly property bool occupied: session.busy || signedIn
    readonly property bool managedWorkspace: !!session.local.managed
    readonly property bool serverOffline: signedIn && session.server.status.state === "offline"
    readonly property bool sharing: ["sharing", "local", "link", "paused", "desktopAway"].includes(phase)
    readonly property bool held: phase === "paused" || phase === "local" || phase === "link" || phase === "desktopAway"
    readonly property string readyHint: {
        // Installed, listening and authorized are independent states.
        if (sharing || session.request.pin || session.request.localOnly || session.agentStatus === 2)
            return access.guidance
        if (session.local.trustFailed || session.local.folderSelected)
            return access.permissionHint
        if (!occupied)
            return managedWorkspace
                ? design.t("后台服务已启动，打开「允许本机被控」即可接收连接。","背景服務已啟動，開啟「允許控制本機」即可接收連線。","The service is running. Turn on Allow remote access to receive connections.")
                : design.t("已打开便携版，开启「允许本机被控」后请保持应用运行。","已開啟可攜版，開啟「允許控制本機」後請讓應用程式繼續執行。","Portable mode. Turn on Allow remote access and keep Zephpane running.")
        if (signedIn || !session.idleStandby || session.adding || session.local.confirmEach)
            return access.guidance
        if (session.publicLan)
            return design.t("已开启接入。附近找不到这台电脑时，请选择「账号与协助」。","已開啟連線。附近找不到這部電腦時，請選擇「帳號與協助」。","Access is on. If this PC is missing in Nearby, choose Account & help.")
        const control = session.standbyGrants.control
        if (managedWorkspace && control > 0 && !session.standbyGrants.watch)
            return design.t("后台已就绪，可从已配对的 %1 台 Mac 直接连接。","背景已就緒，可從已配對的 %1 部 Mac 直接連線。","Ready in the background for %1 paired Mac(s).").arg(control)
        if (!control && !session.standbyGrants.watch && session.local.nearby)
            return design.t("可以配对了，在 Mac 的「附近设备」中选择这台电脑。","可以配對了，在 Mac 的「附近裝置」選擇這部電腦。","Ready to pair. Select this PC in Nearby on your Mac.")
        return access.guidance
    }
    readonly property string stateText: {
        if (sharing && session.viewOnly) return design.t("仅观看","僅檢視","View only")
        if (sharing && session.customAccess) return design.t("自定义共享","自訂分享","Custom sharing")
        if (signedIn && !sharing) {
            switch (session.server.status.state) {
            case "online": return design.t("自建服务在线","自建服務上線","Server online")
            case "pending": return design.t("等待批准","等候核准","Awaiting approval")
            case "offline": return design.t("正在重连","正在重新連線","Reconnecting")
            case "request": return session.server.waiting
                ? design.t("正在验证","正在驗證","Verifying")
                : design.t("有连接请求","有連線要求","Access request")
            default: return design.t("正在连接","正在連線","Connecting")
            }
        }
        switch (phase) {
        case "connecting": return design.t("正在连接","正在連線","Connecting")
        case "retrying": return design.t("正在恢复待命","正在恢復待命","Resuming standby")
        case "waiting": return session.adding ? design.t("正在添加 Mac","正在新增 Mac","Pairing a Mac") : session.standby ? design.t("已就绪","已就緒","Ready") : design.t("等待 Mac","等候 Mac","Listening")
        case "verify": return design.t("等待确认","等候確認","Awaiting approval")
        case "sharing": return design.t("正在共享","正在共享","Sharing")
        case "local": return design.t("本机操作中","本機操作中","Local control")
        case "link": return design.t("网络延迟","網路延遲","Slow connection")
        case "paused": return design.t("操作已暂停","操作已暫停","Input paused")
        case "desktopAway": return design.t("共享已暂停","分享已暫停","Sharing paused")
        case "stopping": return design.t("正在结束","正在結束","Stopping")
        default: return design.t("未连接","未連線","Disconnected")
        }
    }
    Design { id: design; session: root.session; shell: root.session; hostSide: true }
    function navigate(page: int) {
        if (page >= 0 && page < design.pages.length) section = page
    }
    function explain(code: string): string {
        switch (code) {
        case "recovered": return design.t("已从异常退出中重新启动。待命将重新核验，不会恢复上次操作。","已從意外結束中重新啟動。待命將重新驗證，不會重播上次操作。","Restarted after a crash. Standby requires fresh checks. Previous input was discarded.")
        case "recoveryError": return design.t("未能启动本次异常恢复辅助进程。","無法啟動此次異常復原輔助程序。","Could not start crash recovery for this run.")
        case "saved": return design.t("设置已保存","設定已儲存","Settings saved")
        case "address": return design.t("请输入有效的局域网 IPv4 地址和端口。","請輸入有效的區域網路 IPv4 位址與連接埠。","Enter a valid LAN IPv4 address and port.")
        case "settings": return design.t("未能保存本机设置，请检查本地目录。","無法儲存本機設定，請檢查本機目錄。","Could not save settings. Check your local folder.")
        case "conflict": return design.t("本机设置已更改，请核对后重试。","本機設定已變更，請核對後重試。","Local settings changed. Review them and try again.")
        case "trust": return design.t("无法读取或更新配对记录。","無法讀取或更新配對記錄。","Could not read or update device trust.")
        case "revoked": return design.t("已撤销信任，下次连接需重新配对。","已撤銷信任，下次連線需重新配對。","Trust revoked. Pair again next time.")
        case "folder": return design.t("目录未更改。请选择本地普通文件夹，避开系统、用户根目录和链接。","目錄未變更。請選擇本機一般資料夾，避開系統、使用者根目錄與連結。","Folder unchanged. Choose a local folder outside the system and profile roots, without links.")
        case "discovery": return design.t("附近发现不可用，请在 Mac 手动输入地址。","附近探索無法使用，請在 Mac 手動輸入位址。","Discovery unavailable. Enter the address on the Mac.")
        case "network": return design.t("局域网暂不可用，正在等待网络恢复。","區域網路暫不可用，正在等候網路恢復。","Waiting for a local network connection.")
        case "login": return design.t("无法更改登录启动项，请检查其他版本是否已经启用。","無法變更登入啟動項目，請檢查其他版本是否已啟用。","Cannot change the login item. Check for another installation.")
        case "copied": return design.t("已复制地址","已複製位址","Address copied")
        case "failed": return design.t("连接未完成，请检查两端的地址和版本。","連線未完成，請檢查兩端位址和版本。","Connection failed. Check both addresses and versions.")
        case "ended": return design.t("连接已结束","連線已結束","Session ended")
        default: return design.comingSoon
        }
    }
    Connections {
        target: root.session
        function onServerFormReady() { serverPanel.open() }
        function onNotice(code: string) { notification.showMessage(root.explain(code)) }
        function onSettingsChanged() {
            if (trusted.visible) trusted.close()
            if (limits.visible) limits.close()
        }
        function onActivityChanged() {
            if (!root.session.canReview) {
                trusted.close()
                limits.close()
            }
            if (root.quitting && !root.session.busy) Qt.callLater(root.close)
        }
    }
    // Only explicit user commands come here. A service stop still calls
    // the model's quit() directly, without waiting for a dialog.
    function requestQuit(): void {
        if (quitting) return
        if (managedWorkspace || occupied) confirmQuit.open()
        else session.quit()
    }
    onClosing: close => {
        if (consent.visible) {
            close.accepted = false
            consent.deny()
            return
        }
        if (!quitting && session.local.closeToTray && session.toTray()) {
            close.accepted = false
            return
        }
        if (root.occupied) {
            close.accepted = false
            if (!quitting) confirmQuit.open()
        }
    }
    component NavShortcut: Shortcut {
        enabled: !commands.visible && !appScope.visible && !trusted.visible && !limits.visible && !confirmQuit.visible && !serverPanel.visible && !consent.visible
    }
    NavShortcut { sequence: "Ctrl+Q"; onActivated: root.requestQuit() }
    NavShortcut { sequence: "Ctrl+K"; onActivated: commands.open() }
    NavShortcut { sequence: "Ctrl+,"; onActivated: root.navigate(3) }
    NavShortcut { sequence: "Ctrl+1"; onActivated: root.navigate(0) }
    NavShortcut { sequence: "Ctrl+2"; onActivated: root.navigate(1) }
    NavShortcut { sequence: "Ctrl+3"; onActivated: root.navigate(4) }
    NavShortcut { sequence: "Ctrl+4"; onActivated: root.navigate(2) }
    NavShortcut { sequence: "Ctrl+5"; onActivated: root.navigate(3) }
    NavShortcut { sequence: "Ctrl+L"; onActivated: { root.navigate(5); access.focusAddress() } }
    RowLayout {
        anchors.fill: parent; spacing: 0
        WorkspaceSidebar {
            d: design; section: root.section; compact: root.compact
            connected: root.occupied; canExpand: root.width >= 920 && (!root.occupied || root.session.idleAccess)
            stopLabel: root.signedIn ? design.t("退出账号","登出帳號","Sign out") : root.sharing ? design.t("结束共享","結束共享","End sharing") : root.session.standby ? design.t("暂停接入","暫停接入","Suspend access") : design.t("停止连接","停止連線","Cancel")
            onNavigate: index => root.navigate(index)
            onStop: root.session.stop()
            onToggle: root.session.setPreference("compact", !design.pref.compact)
        }
        ColumnLayout {
            Layout.fillWidth: true; Layout.fillHeight: true; spacing: 0
            WorkspaceHeader {
                d: design; section: root.section; status: root.stateText
                statusColor: root.held || root.serverOffline || root.phase === "retrying" ? design.warning : root.sharing ? design.success : root.occupied ? design.accent : design.dim
                onBack: root.navigate(0)
                onSearch: commands.open()
            }
            StackLayout {
                Layout.fillWidth: true; Layout.fillHeight: true
                currentIndex: root.section
                PageFlow {
                    d: design
                    DeviceBanner {
                        d: design; eyebrow: "WINDOWS  /  " + root.stateText
                        title: root.sharing ? d.t("正在共享此电脑","正在共享這部電腦","Sharing this PC") : d.t("在 Mac 上使用 Windows","在 Mac 上使用 Windows","Use Windows on your Mac")
                        summary: root.readyHint
                        wideActions: true
                        ZButton {
                            objectName: "accessPage"; d: design; glyph: "shield"
                            primary: root.signedIn || root.session.busy && !root.session.idleStandby
                            text: root.signedIn ? (root.session.server.status.pendingKey
                                    ? d.t("核对新设备","核對新裝置","Review device")
                                    : d.t("账号与协助","帳號與協助","Account & help"))
                                  : root.session.busy && !root.session.idleStandby ? d.t("查看连接","檢視連線","Session details") : d.t("接入设置","接入設定","Access settings")
                            onClicked: root.signedIn ? serverPanel.open() : root.navigate(5)
                        }
                        ZButton {
                            objectName: "openAccountFromDevices"; d: design; glyph: "link"; primary: true
                            visible: !root.signedIn && (!root.session.busy || root.session.idleStandby || root.phase === "retrying")
                            text: d.t("账号与协助","帳號與協助","Account & help")
                            onClicked: root.session.showServer()
                        }
                        ZButton {
                            objectName: "controlPreview"; d: design; glyph: "pc"
                            hint: d.t("控制其他设备","控制其他裝置","Control a device")
                            onClicked: notification.showMessage(design.comingSoon)
                        }
                    }
                    Box {
                        d: design; inset: 14
                        ZToggle {
                            objectName: "allowRemoteSwitch"
                            d: design; Layout.fillWidth: true
                            text: d.t("允许本机被控","允許控制本機","Allow remote access")
                            on: root.occupied && root.phase !== "stopping"
                            enabled: root.phase !== "stopping" && !root.session.local.trustFailed &&
                                     (!root.session.local.folderSelected || root.occupied)
                            caption: root.session.local.trustFailed ? root.explain("trust")
                              : root.session.local.folderSelected && !root.occupied
                              ? d.t("先在「文件」恢复默认文件夹，即可重新开启。","先在「檔案」還原預設資料夾，即可重新開啟。","Restore the default folder in Files to resume access.")
                              : root.session.local.confirmEach
                              ? d.t("每次连接都需在这台电脑上确认。","每次連線都需在這部電腦上確認。","Each connection requires local confirmation.")
                              : on ? d.t("关闭后暂停接入，已配对的设备会保留。","關閉後暫停連線，已配對的裝置會保留。","Turning this off pauses access and keeps paired devices.")
                              : d.t("关闭时暂停接入，保留登录和配对记录。","關閉時暫停接入，保留登入和配對記錄。","Access is paused. Sign-in and pairings are kept.")
                            onUpdateValue: value => root.session.allowRemote(value)
                        }
                        RowLayout {
                            visible: root.session.publicLan && !root.signedIn && (!root.occupied || root.phase === "waiting")
                            Layout.fillWidth: true; spacing: 8
                            ZText {
                                objectName: "publicLanHint"; d: design; px: 12
                                Layout.fillWidth: true; wrap: true; color: d.warning
                                text: d.t("Windows 将当前网络标为公用，附近连接可能受限。只在信任的网络下使用专用设置。",
                                          "Windows 將目前網路標為公用，附近連線可能受限。只在信任的網路使用私人設定。",
                                          "Nearby connections may be limited on this public network. Use Private only on networks you trust.")
                            }
                            ZButton {
                                objectName: "openNetworkSettings"; d: design
                                small: true; quiet: true; glyph: "prefs"
                                text: d.t("网络设置","網路設定","Network settings")
                                onClicked: {
                                    if (!Qt.openUrlExternally("ms-settings:network-status"))
                                        notification.showMessage(d.t("请在 Windows 设置中打开「网络和 Internet」。",
                                                                     "請在 Windows 設定中開啟「網路和網際網路」。",
                                                                     "Open Network & internet in Windows Settings."))
                                }
                            }
                        }
                        RowLayout {
                            visible: root.phase === "waiting" && !root.signedIn && !!root.session.listeningAddress
                            Layout.fillWidth: true; spacing: 8
                            ZText {
                                d: design; muted: true; px: 12
                                text: d.t("局域网地址","區域網路位址","LAN address")
                            }
                            ZText {
                                objectName: "standbyAddress"
                                d: design; strong: true; Layout.fillWidth: true
                                text: root.session.listeningAddress
                            }
                            ZButton {
                                d: design; quiet: true; small: true; glyph: "copy"
                                text: d.t("复制地址","複製位址","Copy address")
                                onClicked: root.session.copyEndpoint(root.session.listeningAddress)
                            }
                        }
                    }
                    PanelTitle {
                        d: design
                        text: d.t("受信任的设备","受信任的裝置","Trusted devices")
                        hint: String(root.session.devices.length)
                        ZButton {
                            objectName: "resumeFromDevices"
                            d: design; small: true; primary: true; glyph: "play"
                            visible: !root.occupied && root.session.resumable && !root.session.local.folderSelected
                            text: d.t("恢复接入","恢復接入","Resume access")
                            hint: d.t("允许已授权的 Mac 通过局域网连接","允許已授權的 Mac 透過區域網路連線","Allow trusted Macs to connect on the LAN")
                            onClicked: root.session.ready(true)
                        }
                        ZButton {
                            objectName: "addMacFromDevices"
                            d: design; small: true; glyph: "plus"; primary: !root.session.resumable
                            visible: !root.occupied || (root.session.idleStandby && !root.session.adding)
                            text: d.t("添加 Mac","新增 Mac","Add a Mac")
                            hint: d.t("在同一网络中用 6 位码或点一下允许完成配对","在同一網路用 6 位碼或按一下允許完成配對","Pair on this network using the six-digit code or Allow.")
                            onClicked: {
                                root.navigate(5)
                                access.addMac()
                            }
                        }
                        ZButton {
                            d: design; small: true; enabled: !root.occupied || root.session.idleAccess
                            text: d.t("刷新","重新整理","Refresh")
                            onClicked: root.session.refresh()
                        }
                    }
                    Box {
                        d: design; visible: root.session.devices.length === 0 && !root.session.local.trustFailed
                        RowLayout {
                            spacing: 14
                            EntryIcon { d: design; glyph: "devices"; size: 39 }
                            ZText {
                                d: design; Layout.fillWidth: true; muted: true; wrap: true
                                objectName: "connectionGuide"
                                text: root.session.local.trustFailed ? root.explain("trust") :
                                      root.session.request.localOnly || root.session.request.pin ? access.guidance :
                                      !root.occupied ? d.t("配对后，可以在这里管理每台 Mac 的权限。","配對後，可以在這裡管理每部 Mac 的權限。","Manage what each Mac can do here after pairing.") :
                                      d.t("记住的 Mac 会显示在这里，点设备名称即可管理权限。","已記住的 Mac 會顯示在這裡，按裝置名稱即可管理權限。","Paired Macs appear here. Select a name to manage access.")
                            }
                        }
                    }
                    Repeater {
                        model: root.session.devices
                        Box {
                            id: device
                            required property var modelData
                            required property int index
                            d: design
                            inset: d.pref.listMode ? 10 : 16
                            DeviceRow {
                                d: design; title: device.modelData.name
                                objectName: "trustedDevice" + device.index
                                interactive: root.session.canReview
                                onActivated: trusted.review(device.modelData)
                                readonly property string remaining: d.trustLabel(device.modelData.validUntil || 0)
                                subtitle: (device.modelData.account ? d.t("自建账号","自建帳號","Self-hosted") : d.t("局域网","區域網路","LAN")) + "  ·  " + remaining
                                ZButton {
                                    objectName: "trustDetails" + device.index
                                    d: design; enabled: root.session.canReview
                                    text: d.t("权限","權限","Permissions"); hint: device.modelData.name
                                    onClicked: trusted.review(device.modelData)
                                }
                                ZButton {
                                    d: design; glyph: "pc"; text: d.t("控制","控制","Control")
                                    onClicked: notification.showMessage(design.comingSoon)
                                }
                            }
                        }
                    }
                }
                HostOptionsPage { d: design; page: 1; onManageApps: appScope.edit(false) }
                HostOptionsPage { d: design; page: 2; onManageApps: appScope.edit(true) }
                HostOptionsPage {
                    d: design; page: 3
                    onAccessSettings: root.navigate(5)
                    onAccountSettings: root.signedIn ? serverPanel.open() : root.session.showServer()
                }
                HostOptionsPage { d: design; page: 4 }
                HostAccess {
                    id: access; objectName: "hostAccessPage"
                    d: design; sharing: root.sharing; stateText: root.stateText
                    onPage: value => root.navigate(value)
                    onServerRequested: root.session.showServer()
                    onExitRequested: root.requestQuit()
                }
            }
        }
    }
    CommandPalette { id: commands; objectName: "hostCommands"; d: design; pages: design.pages; onGo: value => root.navigate(value) }
    HostTrust {
        id: trusted; objectName: "trustDialog"; d: design
        onEditLimits: device => limits.review(device)
    }
    HostLimits {
        id: limits; objectName: "limitDialog"; d: design
        onManageApps: appScope.edit(false)
    }
    HostConsent { id: consent; objectName: "consentDialog"; d: design }
    HostAppScope { id: appScope; objectName: "appScopeDialog"; d: design }
    HostAccount {
        id: serverPanel; objectName: "accountDialog"; d: design
        guidance: access.guidance
        onBackToDevices: root.navigate(0)
        onAboutToShow: { commands.close(); trusted.close(); confirmQuit.close() }
    }
    WorkspaceNotice { id: notification; objectName: "workspaceNotice"; d: design }
    Popup {
        id: confirmQuit; objectName: "quitDialog"
        property bool trayFailed: false
        anchors.centerIn: Overlay.overlay
        width: root.managedWorkspace ? 444 : 388; padding: 20; modal: true; focus: true
        onAboutToShow: trayFailed = false
        onOpened: if (root.managedWorkspace) cancelExit.forceActiveFocus()
        background: Rectangle { radius: 15; color: design.panel; border.color: design.line }
        contentItem: ColumnLayout {
            spacing: 18
            ZText {
                d: design; strong: true; wrap: true; Layout.fillWidth: true; px: 16
                text: root.managedWorkspace ? d.t("退出 Zephpane？","結束 Zephpane？","Quit Zephpane?")
                    : root.signedIn ? d.t("停止接入并退出 Zephpane？","停止接入並結束 Zephpane？","Stop accepting connections and quit Zephpane?") : root.sharing ? d.t("结束共享并退出？","結束共享並離開？","End sharing and quit?") : d.t("停止连接并退出？","停止連線並離開？","Cancel the connection and quit?")
            }
            ZText {
                objectName: "managedQuitInfo"
                d: design; wrap: true; Layout.fillWidth: true
                visible: root.managedWorkspace
                text: (keepInTray.enabled
                       ? d.t("收起到托盘会保留当前接入状态。","收合至系統匣會保留目前的連線狀態。","Hiding to the tray keeps current connections and access settings unchanged. ")
                       : d.t("当前无法收起到托盘。","目前無法收合至系統匣。","Hiding to the tray is unavailable right now. ")) +
                      d.t("退出将停止接入。本次登录 Windows 期间，工作台不会自动重启。可请管理员重新启动工作台，或等到下次登录 Windows。",
                          "結束後將停止接入。本次登入 Windows 期間，工作台不會自動重新啟動。可請系統管理員重新啟動工作台，或等到下次登入 Windows。",
                          "Quitting stops remote access. The workspace won’t reopen automatically until your next Windows sign-in. An administrator can restart it sooner.")
            }
            ZText {
                d: design; wrap: true; Layout.fillWidth: true
                visible: root.session.server.hasLogin
                text: root.session.server.automatic
                      ? d.t("将保留登录。下次打开应用时会自动待命。","將保留登入。下次開啟應用程式時會自動待命。","You’ll stay signed in. Standby will resume the next time you open the app.")
                      : d.t("将保留登录。退出账号可以清除本机登录凭据。","將保留登入。登出帳號可清除本機登入憑證。","You’ll stay signed in. Sign out to remove the saved login from this PC.")
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                ZButton { id: cancelExit; objectName: "cancelExit"; d: design; text: d.t("取消","取消","Cancel"); onClicked: confirmQuit.close() }
                ZButton {
                    id: keepInTray; objectName: "keepInTray"; d: design
                    visible: root.managedWorkspace
                    enabled: !!root.session.local.tray && !consent.visible && !confirmQuit.trayFailed
                    text: d.t("收起到托盘","收合至系統匣","Hide to tray")
                    onClicked: {
                        if (root.session.toTray()) confirmQuit.close()
                        else confirmQuit.trayFailed = true
                    }
                }
                ZButton {
                    objectName: "confirmExit"; d: design; danger: true; text: d.t("结束并退出","結束並離開","End and quit")
                    onClicked: {
                        confirmQuit.close()
                        root.quitting = true
                        root.session.quit()
                    }
                }
            }
        }
    }
}
