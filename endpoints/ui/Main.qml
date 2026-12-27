pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ApplicationWindow {
    id: root
    required property var session
    required property var shell
    width: 1036; height: 706; minimumWidth: 812; minimumHeight: 555
    visible: true
    title: "Zephpane"
    color: design.canvas
    property int section: 0
    property bool autoTucked: false
    // Both launchers use the same signed LAN announcements. A shared timer
    // keeps a tab change from stopping discovery under the other page.
    Timer {
        interval: 1000; repeat: true; triggeredOnStart: true
        running: root.visible && root.visibility !== Window.Minimized &&
                 (dashboard.visible || apps.visible) && dashboard.canBrowse && root.session.devices.length > 0
        onTriggered: root.session.observeDevices(true)
        onRunningChanged: if (!running && root.session) root.session.observeDevices(false)
    }
    readonly property bool overlayActive: dashboard.adding || unavailable.visible || commands.visible || shelf.visible || chooser.visible ||
                                          review.visible || clipboard.visible || sessionInspector.visible || apps.workspaceVisible ||
                                          incomingFiles.containsDrag || root.session.drops.hovering
    onVisibilityChanged: {
        if (root.visibility !== Window.Hidden && root.visibility !== Window.Minimized)
            autoTucked = false
    }
    function tuckWorkspace() {
        autoTucked = true
        if (design.pref.keepMenu && shell.available) hide()
        else showMinimized()
    }
    Connections {
        target: root.session
        function onDesktopDestination(target: string) {
            if (target === "keyboard" || target === "display") root.settings(target)
            if (target === "routes" && !root.overlayActive) dashboard.screenLayout()
            if (target === "details" && !root.overlayActive) sessionInspector.show(0)
            if (target === "queue" || target === "clipboard" || target === "sound") {
                dataPage.tab = target === "queue" ? 1 : target === "clipboard" ? 2 : 4
                root.section = 4
            }
        }
        function onFirstPicture() {
            if (!root.session.connected || !design.pref.hideOnShare || !root.visible
                || root.visibility !== Window.Windowed || root.section !== 0
                || root.overlayActive) return
            root.tuckWorkspace()
        }
        function onChanged() {
            if (!root.autoTucked || root.session.connected) return
            root.autoTucked = false
            root.showNormal()
        }
    }
    readonly property bool compact: design.pref.compact || width < 920
    readonly property var pages: design.pages
    Design { id: design; session: root.session; shell: root.shell }
    UpdateSheet { d: design }
    DesktopReturnWindow { d: design }
    TransferProgressWindow {
        id: transferCard
        d: design
        info: root.session.transfers.state
        workspace: root
        // A background window or another Files tab cannot stand in for the
        // progress card. Only an explicit click may raise us.
        suppress: root.active && root.visible && root.visibility !== Window.Minimized &&
                  dataPage.inlineProgressVisible
        onOpenQueue: {
            root.shell.reveal()
            dataPage.tab = 1
            root.section = 4
        }
        onLocateLatest: seq => {
            if (!dataPage.f.locateReceipt(seq)) {
                root.toast(design.t("无法定位，请在传输队列查看。","無法定位，請在傳輸佇列查看。","Check the transfer queue for this file."))
                return
            }
            transferCard.dismiss()
            root.shell.reveal()
            root.navigate(4)
        }
    }
    function settings(tab: string) {
        prefs.tab = tab
        navigate(3)
    }
    function navigate(page: int) {
        if (page === 10) { commands.open(); return }
        if (page < 0 || page >= pages.length) return
        if (page === 5) { settings("access"); return }
        if (page === 7 && !session.connectionCheck.running) session.checkConnection()
        if (page === 4) dataPage.tab = 0
        section = page
        if (page === 1 && session.fusion) apps.focusQuery()
    }
    function toast(message: string) {
        notification.showMessage(message)
    }
    Connections {
        target: root.shell
        function onNavigate(section: int) { root.navigate(section) }
        function onOpenDevicePicker() { if (!root.overlayActive) dashboard.addDevice() }
        function onOpenFileTab(tab: int) { dataPage.tab = tab }
    }
    Shortcut {
        sequences: ["Escape", "Ctrl+."]
        enabled: dashboard.visible && !root.overlayActive && root.session.opening &&
                 root.session.busy && !root.session.connected
        autoRepeat: false
        onActivated: root.session.cancelOpening()
    }
    Shortcut { sequence: "Ctrl+K"; onActivated: commands.open() }
    Shortcut { sequence: "Ctrl+Q"; onActivated: root.shell.exitApp() }
    Shortcut { sequence: "Ctrl+W"; onActivated: root.close() }
    Shortcut { sequence: "Ctrl+,"; onActivated: root.navigate(3) }
    Shortcut { sequence: "Ctrl+1"; onActivated: root.navigate(0) }
    Shortcut { sequence: "Ctrl+2"; onActivated: root.navigate(1) }
    Shortcut { sequence: "Ctrl+3"; onActivated: root.navigate(4) }
    Shortcut { sequence: "Ctrl+4"; onActivated: root.navigate(2) }
    Shortcut { sequence: "Ctrl+L"; enabled: !dashboard.adding; onActivated: { root.navigate(0); dashboard.focusAddress() } }
    Shortcut { sequence: "Ctrl+F"; onActivated: root.navigate(root.session.fusion ? 1 : 10) }
    Shortcut { sequence: "Ctrl+5"; onActivated: root.navigate(3) }
    Shortcut { sequence: "Ctrl+6"; enabled: !root.overlayActive; onActivated: root.navigate(6) }
    Shortcut { sequence: "Ctrl+7"; enabled: !root.overlayActive; onActivated: root.navigate(7) }
    RowLayout {
        anchors.fill: parent; spacing: 0
        WorkspaceSidebar {
            d: design; section: root.section; compact: root.compact; canExpand: root.width >= 920
            connected: root.session.connected
            sessionLabel: root.session.deviceName || design.state()
            onOpenAccount: root.settings("account")
            onNavigate: index => root.navigate(index)
            onStop: root.session.endSession()
            onToggle: root.session.setPreference("compact", !design.pref.compact)
        }
        ColumnLayout {
            Layout.fillWidth: true; Layout.fillHeight: true; spacing: 0
            WorkspaceHeader {
                d: design; section: root.section
                canAdd: dashboard.canBrowse
                onAdd: dashboard.addDevice()
                status: design.state()
                statusColor: root.session.paused ? design.warning : root.session.connected ? design.success : design.dim
                showShortcuts: root.session.shortcuts.length > 0
                onManageShortcuts: shelf.openFor("")
                onBack: root.navigate(0)
                onSearch: commands.open()
            }
            StackLayout {
                currentIndex: root.section
                Layout.fillWidth: true; Layout.fillHeight: true
                Dashboard {
                    id: dashboard; d: design
                    onCatalog: device => { root.navigate(1); apps.openCatalog(device) }
                    onChooseWorkspace: apps.openRecentWorkspaces()
                    onSettings: tab => root.settings(tab)
                    onPage: value => root.navigate(value)
                    onToast: message => root.toast(message)
                    onDiagnostics: sessionInspector.show(0)
                    onFiles: tab => { dataPage.tab = tab; root.section = 4 }
                }
                AppLibrary {
                    id: apps; d: design
                    homeCard: dashboard.showRecents ? dashboard.recentDevice : null
                    onShortcuts: key => shelf.openFor(key)
                    onPage: value => root.navigate(value)
                    onToast: message => root.toast(message)
                }
                AgentCenter { d: design; onToast: message => root.toast(message) }
                Preferences {
                    id: prefs; d: design; onPage: value => root.navigate(value)
                    onToast: message => root.toast(message)
                    onSoundPanel: { dataPage.tab = 4; root.section = 4 }
                    onDiagnostics: page => sessionInspector.show(page)
                }
                DataCenter {
                    id: dataPage; d: design
                    onDevices: root.navigate(0)
                    onToast: message => root.toast(message)
                    onFloatProgress: {
                        if (!transferCard.running || root.overlayActive) return
                        root.tuckWorkspace()
                        transferCard.reopen()
                    }
                }
                Item {} // Slot 5 is reserved for the native Windows access shortcut.
                Assistance {
                    d: design; onAccountSettings: root.settings("account")
                    onAccessSettings: root.settings("access"); onDevices: root.navigate(0)
                }
                Checkup {
                    d: design; onStarted: root.section = 7
                    onRepair: issue => {
                        if (issue === "account") root.settings("account")
                        else if (issue === "access") root.settings("access")
                        else if (issue === "devices") root.navigate(0)
                        else if (issue === "diagnostics") sessionInspector.show(0)
                        else { root.navigate(0); dashboard.addDevice() }
                    }
                }
            }
        }
    }
    SessionDetails { id: sessionInspector; d: design }
    FusionChoice {
        id: chooser; d: design
        property int priorVisibility: Window.Windowed
        property bool wasTucked: false
        onPresenting: {
            // The menu-bar action borrows this window for the picker only.
            priorVisibility = root.visibility
            wasTucked = root.autoTucked
            root.shell.reveal()
        }
        onClosed: {
            if (!root.session.connected || root.overlayActive) return
            if (priorVisibility === Window.Hidden) root.hide()
            else if (priorVisibility === Window.Minimized) root.showMinimized()
            if (!root.visible || root.visibility === Window.Minimized)
                root.autoTucked = wasTucked
        }
        onCheckConnection: {
            priorVisibility = Window.Windowed
            close()
            root.navigate(7)
        }
    }
    DocumentReview { id: review; d: design }
    ClipboardDrop { id: clipboard; d: design; onToast: message => root.toast(message) }
    DropArea {
        id: incomingFiles
        anchors.fill: parent
        readonly property bool filesView: dataPage.visible && dataPage.tab === 0 && !!dataPage.info.open
        property bool intoFolder: false
        property string ticket: ""
        property string destination: ""
        onEntered: drag => {
            intoFolder = filesView
            ticket = intoFolder ? root.session.documents.folderTicket() : ""
            destination = intoFolder ? design.windowsPath(dataPage.info.remote || "") : ""
            drag.accepted = drag.hasUrls && !!(drag.supportedActions & Qt.CopyAction) && (!intoFolder || !!ticket)
        }
        onDropped: drop => {
            if (!drop.hasUrls || !(drop.supportedActions & Qt.CopyAction)) { drop.accepted = false; return }
            const documents = root.session.documents
            if (intoFolder !== filesView || (intoFolder && (!ticket || documents.folderTicket() !== ticket))) {
                drop.accepted = false
                root.toast(design.t("目标目录已变化，请重新拖入。","目標目錄已變更，請重新拖入。","The destination changed. Drop the files again."))
                return
            }
            if (intoFolder ? documents.copyHere(drop.urls, ticket) : documents.preview(drop.urls))
                drop.accept(Qt.CopyAction)
            else drop.accepted = false
        }
        Rectangle {
            visible: incomingFiles.containsDrag || !!root.session.drops.hovering; anchors.fill: parent; anchors.margins: 7
            radius: 13; color: "transparent"; border.color: design.focus; border.width: 3
            Rectangle {
                visible: incomingFiles.containsDrag && incomingFiles.intoFolder
                anchors.top: parent.top; anchors.horizontalCenter: parent.horizontalCenter; anchors.topMargin: 12
                width: Math.min(parent.width - 32, folderLabel.implicitWidth + 32)
                height: 38; radius: 10; color: design.panel; border.color: design.focus
                ZText {
                    id: folderLabel; d: design; strong: true; elide: Text.ElideMiddle
                    width: parent.width - 28; anchors.centerIn: parent
                    text: design.t("复制到 Windows · ","複製到 Windows · ","Copy to Windows · ") + incomingFiles.destination
                }
            }
        }
    }
    ShortcutShelf {
        id: shelf; d: design
        onAdd: {
            root.navigate(1)
            apps.filter = "all"
            apps.query.clear()
            root.toast(design.t("选中应用，在应用设置中创建快捷应用。","選取應用程式，在設定中建立捷徑。","Choose an app and create a shortcut in its settings."))
        }
    }
    CommandPalette {
        id: commands; objectName: "viewerCommands"; d: design; pages: root.pages
        onGo: value => root.navigate(value)
        onShowDevice: token => dashboard.showDevice(token)
        onOpenSettings: tab => root.settings(tab)
        onOpenFiles: tab => { dataPage.tab = tab; root.section = 4 }
        onConnectCard: (token, watch) => dashboard.quickConnect(token, watch)
    }
    Unavailable { id: unavailable; d: design }
    WorkspaceNotice { id: notification; objectName: "workspaceNotice"; d: design }
}
