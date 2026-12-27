pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ApplicationWindow {
    id: root
    required property var session
    DeviceGroupSheet { id: folders; d: design; roster: root.session.devices }
    width: 1036; height: 706; minimumWidth: 812; minimumHeight: 555
    visible: false; title: "Zephpane" // HostWorkspaceModel positions before showing.
    color: design.canvas
    property int section: 0
    property bool quitting: false
    readonly property bool compact: design.pref.compact || width < 920
    readonly property string phase: session.phase
    readonly property bool signedIn: session.server.active && !!session.server.status.state
    readonly property bool occupied: session.busy || !!session.local.standby
    readonly property bool managedWorkspace: !!session.local.managed
    readonly property bool serverOffline: signedIn && session.server.status.state === "offline"
    readonly property bool sharing: ["sharing", "local", "link", "paused", "desktopAway"].includes(phase)
    readonly property bool held: phase === "paused" || phase === "local" || phase === "link" || phase === "desktopAway"
    readonly property string readyHint: {
        // Installed, listening and authorized are independent states.
        if (sharing || session.request.pin || session.request.localOnly || session.agentStatus === 2)
            return access.guidance
        if (session.local.trustFailed)
            return access.permissionHint
        if (!occupied)
            return managedWorkspace
                ? design.t("后台服务已启动，打开「允许本机被控」即可接收连接。","背景服務已啟動，開啟「允許控制本機」即可接收連線。","The service is running. Turn on Allow remote access to receive connections.")
                : design.t("已打开便携版，开启「允许本机被控」后请保持应用运行。","已開啟可攜版，開啟「允許控制本機」後請讓應用程式繼續執行。","Portable mode. Turn on Allow remote access and keep Zephpane running.")
        if (signedIn || !session.idleStandby || session.adding || session.local.confirmEach)
            return access.guidance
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
        if (!occupied && signedIn) return design.t("已登录 · 接入已关闭","已登入 · 接入已關閉","Signed in · Access off")
        if (signedIn && !sharing && (session.server.status.state === "request" || !session.busy)) {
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
    UpdateSheet { d: design }
    HostTrayMenu { d: design; status: root.stateText }
    property string tab: "general"
    function settings(name: string) {
        if (name === "access") { navigate(5); return }
        tab = name
        navigate(3)
    }
    function trayAdd() {
        if (!root.occupied || (session.idleStandby && !session.adding)) {
            navigate(5)
            access.addMac()
        }
    }
    function trayCheck() { navigate(7) }
    function navigate(page: int) {
        if (page === 7 && !session.connectionCheck.running) session.checkConnection()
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
        case "exchangeMissing": return design.t("还不能打开交换目录。首次传输会自动创建该目录。","還不能開啟交換資料夾。首次傳輸會自動建立該資料夾。","Cannot open Exchange. It is created on first use.")
        case "folder": return design.t("目录未更改。请选择本地普通文件夹，避开系统、用户根目录和链接。","目錄未變更。請選擇本機一般資料夾，避開系統、使用者根目錄與連結。","Folder unchanged. Choose a local folder outside the system and profile roots, without links.")
        case "discovery": return design.t("附近发现不可用，请在 Mac 手动输入地址。","附近探索無法使用，請在 Mac 手動輸入位址。","Discovery unavailable. Enter the address on the Mac.")
        case "network": return design.t("局域网暂不可用，正在等待网络恢复。","區域網路暫不可用，正在等候網路恢復。","Waiting for a local network connection.")
        case "login": return design.t("无法更改登录启动项，请检查其他版本是否已经启用。","無法變更登入啟動項目，請檢查其他版本是否已啟用。","Cannot change the login item. Check for another installation.")
        case "copied": return design.t("已复制地址","已複製位址","Address copied")
        case "protocolMismatch": return design.t("两端协议不兼容。请更新较旧的一端。","兩端協定不相容。請更新較舊的一端。","Update the older app to use a compatible protocol.")
        case "failed": return design.t("连接未完成，请检查两端的地址和版本。","連線未完成，請檢查兩端位址和版本。","Connection failed. Check both addresses and versions.")
        case "ended": return design.t("连接已结束","連線已結束","Session ended")
        default: return design.t("操作未完成，请重试。","操作未完成，請重試。","Could not complete the action. Try again.")
        }
    }
    Connections {
        target: root.session
        function onServerFormReady() { serverPanel.open() }
        function onNotice(code: string) {
            notification.showMessage(root.explain(code), ["failed","protocolMismatch","address","network"].includes(code))
        }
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
        if (session.shutdownReady()) {
            close.accepted = true
            return
        }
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
        enabled: !unavailable.visible && !commands.visible && !appScope.visible && !trusted.visible && !limits.visible && !confirmQuit.visible && !serverPanel.visible && !consent.visible
    }
    NavShortcut { sequence: "Ctrl+Q"; onActivated: root.requestQuit() }
    NavShortcut { sequence: "Ctrl+K"; onActivated: commands.open() }
    NavShortcut { sequence: "Ctrl+,"; onActivated: root.navigate(3) }
    NavShortcut { sequence: "Ctrl+1"; onActivated: root.navigate(0) }
    NavShortcut { sequence: "Ctrl+2"; onActivated: root.navigate(1) }
    NavShortcut { sequence: "Ctrl+3"; onActivated: root.navigate(4) }
    NavShortcut { sequence: "Ctrl+4"; onActivated: root.navigate(2) }
    NavShortcut { sequence: "Ctrl+5"; onActivated: root.navigate(3) }
    NavShortcut { sequence: "Ctrl+6"; onActivated: root.navigate(6) }
    NavShortcut { sequence: "Ctrl+7"; onActivated: root.navigate(7) }
    NavShortcut { sequence: "Ctrl+L"; onActivated: { root.navigate(5); access.focusAddress() } }
    RowLayout {
        anchors.fill: parent; spacing: 0
        WorkspaceSidebar {
            d: design; section: root.section; compact: root.compact
            connected: root.sharing; canExpand: root.width >= 920 && (!root.occupied || root.session.idleAccess)
            sessionLabel: root.stateText
            stopLabel: d.t("结束共享","結束分享","Stop sharing")
            onOpenAccount: root.settings("account")
            onNavigate: index => root.navigate(index)
            onStop: root.session.stop()
            onToggle: root.session.setPreference("compact", !design.pref.compact)
        }
        ColumnLayout {
            Layout.fillWidth: true; Layout.fillHeight: true; spacing: 0
            WorkspaceHeader {
                d: design; section: root.section; status: root.stateText
                statusColor: root.held || root.serverOffline || root.phase === "retrying" ? design.warning : root.sharing ? design.success : root.occupied ? design.accent : design.dim
                canAdd: !root.occupied || (root.session.idleStandby && !root.session.adding)
                onAdd: root.trayAdd()
                onBack: root.navigate(0)
                onSearch: commands.open()
            }
            SettingsTabs {
                d: design; visible: root.section === 3 || root.section === 5
                current: root.section === 5 ? "access" : root.tab
                onPicked: value => root.settings(value)
            }
            StackLayout {
                Layout.fillWidth: true; Layout.fillHeight: true
                currentIndex: root.section
                PageFlow {
                    d: design
                    LocalCard {
                        d: design; status: root.stateText
                        onAccess: root.navigate(5)
                    }
                    ZText {
                        d: design; Layout.fillWidth: true; muted: true; wrap: true; px: 12
                        objectName: "publicLanHint"; visible: root.session.publicLan && root.phase === "waiting"
                        text: d.t("公用网络也可直连。只允许你认识的设备配对。","公用網路也可直連。只允許認識的裝置配對。","LAN connections work on public networks. Pair only devices you trust.")
                    }
                    RowLayout {
                        Layout.fillWidth: true; spacing: 8
                        ZText { d: design; px: d.headingSize; strong: true; Layout.fillWidth: true; text: d.t("我的设备","我的裝置","My devices") }
                        ZButton {
                            objectName: "resumeFromDevices"
                            d: design; small: true; primary: true; glyph: "play"
                            visible: !root.occupied && root.session.resumable
                            text: d.t("恢复接入","恢復接入","Resume access")
                            hint: d.t("允许已授权的 Mac 通过局域网连接","允許已授權的 Mac 透過區域網路連線","Allow trusted Macs to connect on the LAN")
                            onClicked: root.session.ready(true)
                        }
                        ZButton {
                            objectName: "openAccountFromDevices"; d: design; glyph: "user"; trailingGlyph: "chevron"
                            small: true; quiet: true
                            text: root.session.server.status.pendingKey ? d.t("核对新设备","核對新裝置","Review new device")
                                : root.signedIn ? d.t("账号设置","帳號設定","Account") : d.t("登录账号","登入帳號","Sign in")
                            onClicked: root.settings("account")
                        }
                        ZButton {
                            d: design; small: true; quiet: true; glyph: "group"
                            objectName: "manageDeviceGroups"
                            hint: d.t("设备分组","裝置群組","Device groups"); onClicked: folders.manage()
                        }
                        ZButton {
                            d: design; small: true; glyph: "refresh"; quiet: true
                            visible: !root.session.devices.length
                            enabled: !root.occupied || root.session.idleAccess
                            hint: d.t("刷新设备","重新整理裝置","Refresh devices"); onClicked: root.session.refresh()
                        }
                    }
                    Box {
                        d: design
                        visible: !root.session.devices.length || root.sharing || root.session.local.trustFailed || root.session.adding || root.held || root.phase === "retrying"
                        RowLayout {
                            spacing: 14
                            EntryIcon { d: design; glyph: "devices"; size: 39 }
                            ZText {
                                d: design; Layout.fillWidth: true; muted: true; wrap: true
                                objectName: "connectionGuide"; text: root.readyHint
                            }
                            ZButton {
                                d: design; small: true; text: d.t("接入设置","接入設定","Access")
                                onClicked: root.navigate(5)
                            }
                        }
                    }
                    DeviceFilterBar {
                        id: hostFilters
                        groups: folders
                        d: design
                        current: "all"
                        visible: root.session.devices.length > 0
                        canRefresh: !root.occupied || root.session.idleAccess
                        readonly property var rows: ordered(root.session.devices.map(peer => {
                            const card = book.localCards[peer.groupKey] || ({})
                            return Object.assign({}, peer, {label: card.label || "", pinned: !!card.pinned})
                        }))
                        readonly property int hosted: rows.filter(m => m.account).length
                        readonly property var matches: rows.map(m =>
                            (current === "all" || (current === "service") === !!m.account) &&
                            folders.accepts(m) && d.match(query, m.label + " " + m.name + " " + folders.groupOf(m)))
                        options: [
                            ["all", d.t("全部","全部","All"), rows.length],
                            ["lan", d.t("局域网","區域網路","LAN"), rows.length - hosted],
                            ["service", d.t("自建账号","自架帳號","Account"), hosted]
                        ]
                        onPicked: key => current = key
                        onRefresh: root.session.refresh()
                        onVisibleChanged: if (!visible && rows.length === 0) { current = "all"; clear() }
                        onAccepted: {
                            const i = matches.indexOf(true)
                            if (i >= 0 && i === matches.lastIndexOf(true)) {
                                const card = peerList.itemAt(i)
                                if (card) card.expanded = true
                            }
                        }
                    }
                    Box {
                        d: design; visible: hostFilters.visible && !hostFilters.matches.includes(true)
                        RowLayout {
                            spacing: 14
                            EntryIcon { d: design; size: 39; glyph: "pc" }
                            ZText {
                                d: design; wrap: true; muted: true; Layout.fillWidth: true
                                text: d.t("没有匹配的设备","沒有相符的裝置","No matching devices")
                            }
                            ZButton {
                                d: design; small: true; text: d.t("显示全部","顯示全部","Show all")
                                onClicked: { hostFilters.current = "all"; hostFilters.clear() }
                            }
                        }
                    }
                    DeviceGrid {
                        id: peerList
                        d: design
                        visible: hostFilters.visible && hostFilters.matches.includes(true)
                        model: hostFilters.rows
                        card: Box {
                            id: peer
                            visible: !!hostFilters.matches[index]
                            required property var modelData
                            required property int index
                            property bool expanded: false
                            d: design; inset: d.pref.listMode && !d.pref.deviceGrid ? 12 : 18
                            Layout.preferredWidth: 1
                            Layout.minimumWidth: 0
                            Layout.columnSpan: expanded ? peerList.columns : 1
                            DeviceRow {
                                stacked: !!design.pref.deviceGrid && !peer.expanded
                                d: design; title: peer.modelData.label || peer.modelData.name
                                nameTag: [peer.modelData.pinned ? d.t("已固定","已釘選","Pinned") : "", folders.groupOf(peer.modelData)].filter(Boolean).join(" · ")
                                objectName: "hostDevice" + peer.index; interactive: true
                                onActivated: peer.expanded = !peer.expanded
                                onOptionsRequested: hostMenu.showMenu()
                                subtitle: peer.modelData.account ? d.t("自建账号","自架帳號","Self-hosted") : d.t("局域网已配对","區網已配對","Paired on LAN")
                                ZButton {
                                    d: design; small: true; selected: peer.expanded
                                    trailingGlyph: selected ? "caretUp" : "down"
                                    text: d.t("连接设置","連線設定","Connection settings")
                                    onClicked: peer.expanded = !peer.expanded
                                }
                                ZButton { d: design; small: true; text: d.t("仅观看","僅觀看","View only"); onClicked: d.unavailable(d.t("从 Windows 观看","從 Windows 觀看","View from Windows")) }
                                ZButton { d: design; small: true; primary: true; text: d.t("控制","控制","Control"); onClicked: d.unavailable(d.t("从 Windows 控制","從 Windows 控制","Control from Windows")) }
                                DeviceActions {
                                    id: hostMenu
                                    d: design; objectName: "hostMore" + peer.index
                                    identity: String(peer.modelData.ticket || "")
                                    deviceName: peer.modelData.label || peer.modelData.name || ""
                                    pinned: peer.modelData.pinned
                                    onRename: value => folders.book.editPeer(peer.modelData.groupKey, value === peer.modelData.name ? "" : value, pinned)
                                    onPin: folders.book.editPeer(peer.modelData.groupKey, peer.modelData.label, !pinned)
                                    groupable: true
                                    onGroupRequested: folders.manage(peer.modelData, deviceName)
                                    reviewable: root.session.canReview
                                    removable: reviewable
                                    onConfigure: peer.expanded = true
                                    onInspect: trusted.review(peer.modelData)
                                    onCheck: root.navigate(7)
                                    onRemove: trusted.review(peer.modelData, true)
                                }
                            }
                            ColumnLayout {
                                visible: peer.expanded; Layout.fillWidth: true; spacing: 12
                                ConnectionChoices {
                                    d: design; routes: true; current: "auto"; remember: false; available: ["auto","lan","service"]
                                    onPicked: d.unavailable(d.t("从 Windows 连接","從 Windows 連線","Connect from Windows"))
                                }
                                ConnectionChoices {
                                    d: design; routes: false; current: ""; available: ["standard","desktop","hd"]
                                    onPicked: d.unavailable(d.t("从 Windows 连接","從 Windows 連線","Connect from Windows"))
                                }
                                ZButton {
                                    d: design; small: true; quiet: true; glyph: "shield"; enabled: root.session.canReview
                                    text: d.t("权限与详情","權限與詳細資料","Permissions & details")
                                    onClicked: trusted.review(peer.modelData)
                                }
                            }
                        }
                    }
                    RecentApplications {
                        d: design
                        device: (root.session.server.status.name && root.session.server.status.name !== "Windows"
                                 ? root.session.server.status.name : "") ||
                                root.session.localName || d.t("本机","本機","This PC")
                        entries: hostFilters.query ? [] : root.session.scope.recentApps
                        onAllApps: { root.navigate(1); hostApps.showCategory("all") }
                        onChosen: key => {
                            const row = entries.find(item => item.key === key)
                            if (!row) return
                            if (!root.session.busy && !root.session.server.active)
                                appScope.edit(false, row.title)
                            else {
                                root.navigate(1)
                                hostApps.showCategory("recent", row.title)
                            }
                        }
                    }
                }
                HostApplications {
                    id: hostApps; objectName: "hostAppsPage"
                    d: design; onDevices: root.navigate(0)
                    onEdit: label => appScope.edit(false, label)
                }
                HostAgent {
                    d: design; onEditScope: appScope.edit(true)
                    onReview: device => trusted.review(device)
                    onAccessSettings: root.navigate(5)
                }
                StackLayout {
                    currentIndex: root.tab === "account" ? 1 : root.tab === "permissions" ? 2 : 0
                    HostOptionsPage {
                        d: design; tab: root.tab
                        onAccessSettings: root.navigate(5)
                        onAccountSettings: root.settings("account")
                    }
                    PageFlow {
                        d: design
                        Loader {
                            Layout.fillWidth: true
                            active: root.section === 3 && root.tab === "account"
                            sourceComponent: AccountSettings {
                                d: design; onDevices: root.navigate(0); onAssist: root.navigate(6)
                            }
                        }
                    }
                    PageFlow {
                        d: design
                        PanelTitle { d: design; glyph: "shield"; text: d.t("受信任的设备","受信任的裝置","Trusted devices"); hint: String(root.session.devices.length) }
                        ZText {
                            d: design; wrap: true; muted: true; Layout.fillWidth: true
                            visible: !root.session.devices.length || !root.session.canReview
                            text: root.session.local.trustFailed ? root.explain("trust") : root.session.devices.length
                                ? d.t("当前无法编辑权限，结束连接后再试。","目前無法編輯權限，結束連線後再試。","End the current connection to edit permissions.")
                                : d.t("配对后可在这里限制权限或撤销信任。","配對後可在這裡限制權限或撤銷信任。","Pair a device to limit or revoke its permissions.")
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
                                }
                            }
                        }
                    }
                }
                HostFiles {
                    id: hostFiles; objectName: "hostFilesPage"
                    d: design; onReview: device => trusted.review(device)
                    onAccessSettings: root.settings("permissions")
                }
                HostAccess {
                    id: access; objectName: "hostAccessPage"
                    d: design; sharing: root.sharing; stateText: root.stateText
                    onScopeRequested: {
                        root.navigate(1)
                        hostApps.showCategory("scope")
                    }
                    onFolderRequested: {
                        root.navigate(4)
                        hostFiles.tab = 0
                        hostFiles.cancelFlick()
                        hostFiles.contentY = 0
                    }
                    onLocalPriorityRequested: root.settings("keyboard")
                    onCheckRequested: root.navigate(7)
                    onServerRequested: root.session.showServer()
                    onExitRequested: root.requestQuit()
                }
                Assistance {
                    d: design; onAccountSettings: root.settings("account")
                    onAccessSettings: root.navigate(5); onDevices: root.navigate(0)
                }
                Checkup {
                    onStarted: root.section = 7
                    d: design
                    onRepair: issue => {
                        if (issue === "account") root.settings("account")
                        else if (issue === "access") root.settings("access")
                        else if (issue === "network") Qt.openUrlExternally("ms-settings:network-status")
                        else if (issue === "firewall") Qt.openUrlExternally("windowsdefender://network")
                        else if (issue === "service") root.session.showServices()
                        else root.navigate(0)
                    }
                }
            }
        }
    }
    CommandPalette {
        id: commands; objectName: "hostCommands"; d: design; pages: design.pages
        onGo: value => root.navigate(value)
        onOpenSettings: tab => root.settings(tab)
        onOpenFiles: tab => { hostFiles.tab = tab; root.navigate(4) }
    }
    HostTrust {
        id: trusted; objectName: "trustDialog"; d: design
        onEditLimits: (device, draft) => limits.review(device, draft)
    }
    HostLimits {
        id: limits; objectName: "limitDialog"; d: design
        onBack: (device, draft) => trusted.review(device, false, draft)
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
    Unavailable { id: unavailable; d: design }
    WorkspaceNotice { id: notification; objectName: "workspaceNotice"; d: design }
    ZPopup {
        id: confirmQuit; objectName: "quitDialog"
        property bool trayFailed: false
        anchors.centerIn: Overlay.overlay
        width: root.managedWorkspace ? 444 : 388; padding: 20; modal: true; focus: true
        onAboutToShow: trayFailed = false
        onOpened: if (root.managedWorkspace) cancelExit.forceActiveFocus()
        popupDesign: design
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
