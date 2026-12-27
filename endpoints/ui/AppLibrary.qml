pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Item {
    id: apps
    objectName: "appLibraryRoot"
    required property Design d
    signal page(int section)
    signal shortcuts(string key)
    readonly property bool inScope: filter === "scope"
    readonly property var query: header.field
    signal toast(string message)
    readonly property var s: d.session
    property var homeCard: null
    readonly property bool workspaceVisible: sets.visible
    function openRecentWorkspaces() {
        if (sets.visible || s.connected || !homeCard || !s.workspaces(homeCard.id).length) {
            toast(d.t("设备状态已变，请重新选择。","裝置狀態已變更，請重新選擇。","Device status changed. Choose the device again."))
            return
        }
        sets.openFrom(true)
    }
    WorkspaceSheet {
        id: sets; d: apps.d
        property bool fromHome: false
        readonly property var selectedDevice: sets.fromHome ? apps.homeCard : saved.device
        deviceId: apps.s.connected ? "" : sets.selectedDevice?.id || ""
        cardToken: apps.s.connected ? "" : sets.selectedDevice?.selection || ""
        deviceName: sets.selectedDevice?.name || ""
        // Pick the source only on a user gesture. Closing here can run
        // while selectedDevice is being recomputed after a device leaves.
        function openFrom(home: bool) {
            if (visible) return
            fromHome = home
            manage()
        }
    }
    property string filter: "all"
    property bool reviewingShortcut: false
    property bool savingShortcut: false
    function saveShortcut(row) {
        if (!row || s.creatingShortcut) return
        reviewingShortcut = false
        const key = s.createShortcut(row.app)
        savingShortcut = !!key && s.creatingShortcut
        if (!s.creatingShortcut && !reviewingShortcut) shortcutResult(!!key)
    }
    function shortcutResult(saved: bool) {
        toast(saved ? d.t("已保存至 ~/Applications/Zephpane，可在顶部管理。","已存至 ~/Applications/Zephpane，可於頂部管理。","Saved in ~/Applications/Zephpane. Manage from the toolbar.")
                    : d.t("未保存快捷应用，请检查连接和应用目录。","未儲存捷徑，請檢查連線和應用程式目錄。","Shortcut not saved. Check the connection and Applications folder."))
    }
    Connections {
        target: apps.s
        function onMacWindowMoved(placed: bool) {
            apps.toast(placed
                ? apps.d.t("已移动此窗口","已移動此視窗","Window moved")
                : apps.d.t("请先结束拖动或退出全屏，再移动窗口。","請先結束拖曳或退出全螢幕，再移動視窗。","Finish dragging or exit full screen before moving the window."))
        }
        function onWorkspaceResult(total, skipped) {
            if (!skipped) apps.toast(d.t("已恢复 %1 个应用。","已還原 %1 個應用程式。","Restored %1 apps.").arg(total))
            else apps.toast(d.t("已恢复 %1 个应用，另有 %2 项未完成。可在工作区查看。","已還原 %1 個應用程式，另有 %2 項未完成。可在工作區查看。","Restored %1 apps. See Workspaces for %2 unfinished items.").arg(total - skipped).arg(skipped))
        }
        function onShortcutFinished(saved: bool) {
            if (!apps.savingShortcut) return
            apps.savingShortcut = false
            apps.shortcutResult(saved)
        }
        function onLibraryUnavailable() {
            apps.toast(apps.d.t("这次未能打开应用。请检查当前设备、应用列表与权限。","這次未能開啟應用程式。請檢查目前裝置、應用程式清單與權限。","Could not open this app. Check the device, app list and permissions."))
        }
        function onWindowPreferencesRequested(uid: string) {
            const row = apps.d.appCatalog.rows.find(x => x.uid === uid)
            if (row && apps.ready) apps.options(row)
            else apps.toast(apps.d.t("窗口已变化，请重新选择。","視窗已變更，請重新選取。","Window changed. Select it again."))
        }
        function onShortcutRequested(key: string) { apps.reviewingShortcut = !!key }
    }
    property string selectionKey: ""
    property string editingKey: ""
    readonly property bool ready: s.fusion && !s.inBackground
    readonly property bool viewOnly: ready && !d.allowed(4)
    // Browsing shows one tile per app. Search preserves individual documents
    // and the separate launch verb so a match never opens a different window.
    readonly property bool tiles: filter !== "open" && !query.text.trim()
    readonly property var items: {
        if (!ready || inScope) return []
        const matches = d.appCatalog.matches(query.text, filter)
        if (!tiles) return matches
        const picked = new Map()
        for (const row of matches) {
            const key = row.app || row.uid
            const first = picked.get(key)
            if (!first || (row.open && (!first.open || (first.owner && !row.owner))))
                picked.set(key, row)
        }
        return Array.from(picked.values())
    }
    // The automatic first result is already highlighted. One Down goes to
    // the next result. A vanished explicit choice never opens its neighbor.
    readonly property int active: selectionKey ? items.findIndex(x => x.uid === selectionKey)
                                              : items.length ? 0 : -1
    readonly property var current: active < 0 ? undefined : items[active]
    readonly property var editing: d.appCatalog.rows.find(x => x.uid === editingKey)
    readonly property var hd: s.monitors.filter(x => x.virtualScreen && !x.primary)
    component LiveIcon: EntryIcon {
        id: image
        required property string appKey
        d: apps.d
        function refresh() { sourceUrl = appKey ? apps.s.appIcon(appKey) : "" }
        Component.onCompleted: refresh()
        onAppKeyChanged: refresh()
        Connections {
            target: apps.s
            function onAppIconChanged(key) { if (key === image.appKey) image.refresh() }
        }
    }
    function openCatalog(device: string): void {
        filter = "all"
        query.clear()
        selectionKey = ""
        saved.selected = device
        saved.reload()
    }
    function focusQuery() { query.forceActiveFocus(); query.selectAll() }
    function step(by: int) {
        if (!items.length) return
        const n = Math.min(items.length - 1, Math.max(0, active + by))
        selectionKey = items[n].uid
        results.positionViewAtIndex(n, GridView.Contain)
    }
    function showItem(row) {
        if (!ready || s.paused || !row || !items.some(x => x.uid === row.uid)) return
        selectionKey = row.uid
        s.selectEntry(row)
    }
    function options(row) {
        selectionKey = row.uid
        editingKey = row.uid
        preferences.open()
    }
    function parkOrMove(row, screen) {
        if (!row) return
        if (!s.moveToDisplay(row.id, screen))
            toast(d.t("窗口已变化，请重新选择","視窗已變更，請重新選取","Window changed. Select it again."))
        preferences.close()
    }
    onEditingChanged: if (!editing && preferences.opened) preferences.close()

    ColumnLayout {
        id: column
        anchors.fill: parent
        anchors.leftMargin: apps.d.gutter(apps.width)
        anchors.rightMargin: anchors.leftMargin
        spacing: 14
        AppToolbar {
            id: header; d: apps.d; category: apps.filter
            windows: apps.ready ? apps.d.appCatalog.rows.filter(x => x.open).length : -1
            device: apps.s.connected ? apps.s.deviceName : saved.device?.name || d.t("我的设备","我的裝置","My devices")
            ready: apps.ready; preview: apps.s.preview
            context: apps.ready ? (apps.viewOnly ? d.t("仅观看","僅觀看","View only") : apps.s.connectionSummary)
                                : apps.s.opening ? d.t("正在连接…","正在連線…","Connecting…")
                    : saved.catalog.length ? d.t("上次应用 · 选择后自动连接","上次的應用程式 · 選取後自動連線","Previous apps · Select to connect")
                    : d.t("连接后显示远程应用","連線後顯示遠端應用程式","Connect to view remote apps")
            showDesktop: apps.ready && d.allowed(1)
            hasWorkspaces: apps.s.canSaveWorkspace || apps.s.canSwitchWorkspace || (!apps.s.connected && !!saved.device)
            restoring: !!apps.s.restoringWorkspace
            onWorkspace: sets.openFrom(false)
            onDevices: saved.showingApps ? saved.switchDevice() : apps.page(0)
            onStart: {
                if (!apps.ready) {
                    if (saved.device) saved.connectTo("@start")
                    else if (apps.s.connected && d.allowed(2)) apps.s.switchMode()
                    else apps.page(0)
                } else if (!apps.s.showWindowsStart()) {
                    apps.toast(d.t("请检查启动应用权限和当前连接。","請檢查啟動應用程式權限和目前的連線。","Check your connection and app launch permission."))
                }
            }
            onDesktop: apps.s.preview ? apps.s.hidePreview() : apps.s.showDesktop("", true, false)
            onPick: value => {
                apps.filter = value
                apps.selectionKey = ""
                results.positionViewAtBeginning()
            }
            onStep: by => apps.inScope ? localScope.step(by) : saved.visible ? saved.step(by) : apps.step(by)
            onSubmit: apps.inScope ? localScope.submit() : saved.visible ? saved.submit() : apps.showItem(apps.current)
            Connections {
                target: header.field
                function onTextChanged() {
                    apps.selectionKey = ""
                    results.positionViewAtBeginning()
                }
            }
        }
        Box {
            d: apps.d; visible: !apps.ready && !apps.inScope && !saved.device && !apps.s.opening
            Layout.alignment: Qt.AlignTop
            PanelTitle { d: apps.d; glyph: "fusion"; text: d.t("把 Windows 应用带到 Mac","將 Windows 應用程式帶到 Mac","Bring your apps to the Mac") }
            ZText {
                d: apps.d; Layout.fillWidth: true; wrap: true; muted: true
                text: apps.s.transfersOnly ? d.t("仅保留文件和端口。重新显示桌面后可切换视图。","僅保留檔案和連接埠。重新顯示桌面後可切換檢視。","Show the desktop to switch views. Only transfers and ports are active.")
                    : apps.s.inBackground ? d.t("当前只允许后台操作。接管后再显示窗口。","目前僅允許背景操作。接管後再顯示視窗。","Take over to show the windows again.")
                    : apps.s.connected && !d.allowed(2) ? d.t("请先在 Windows 上允许窗口融合。","請先在 Windows 上允許視窗融合。","Enable Fusion on Windows before using the launcher.")
                    : d.t("进入融合后可以搜索应用、切换窗口或打开临时桌面。应用会沿用 Windows 上的原图标。","進入融合後可搜尋應用程式、切換視窗或開啟臨時桌面。應用程式沿用 Windows 原圖示。","In Fusion, search apps, switch windows or take a quick look at the desktop. Each app keeps its Windows icon.")
            }
            ZButton {
                d: apps.d
                primary: true; glyph: "arrow"
                text: apps.s.transfersOnly ? d.t("显示桌面","顯示桌面","Show desktop") : apps.s.inBackground ? d.t("接管","接管","Take over") : d.allowed(2) ? d.modeTitle : d.t("查看设备","檢視裝置","View devices")
                onClicked: apps.s.inBackground ? apps.s.setBackground(false) : d.allowed(2) ? apps.s.switchMode() : apps.page(0)
            }
        }
        Box {
            d: apps.d; visible: !apps.inScope && (!!saved.pending || (apps.s.opening && !apps.s.connected))
            RowLayout {
                Layout.fillWidth: true
                Glyph { name: "link"; ink: apps.d.accent }
                ZText { d: apps.d; Layout.fillWidth: true; wrap: true
                    text: saved.pending ? d.t("正在连接并打开 %1…","正在連線並開啟 %1…","Connecting to open %1…").arg(saved.pending)
                                        : d.t("正在连接设备…","正在連線裝置…","Connecting…") }
                ZButton { d: apps.d; small: true; text: d.t("取消","取消","Cancel")
                    onClicked: { apps.s.cancelLibraryLaunch(); if (!apps.s.connected) apps.s.cancelOpening() } }
            }
        }
        ApplicationScope {
            id: localScope; objectName: "localAppBrowser"
            searching: header.field.activeFocus
            d: apps.d; query: apps.query.text
            visible: apps.inScope
            Layout.bottomMargin: 18
        }
        SavedApps {
            id: saved; d: apps.d
            showingApps: apps.visible && !apps.inScope && !apps.s.connected
            visible: showingApps && !apps.ready
            query: apps.query.text; category: apps.filter
            onDevices: apps.page(0)
            onShortcuts: key => apps.shortcuts(key)
            onToast: text => apps.toast(text)
            onAll: { apps.filter = "all"; apps.query.clear() }
        }
        Item { Layout.fillHeight: true; visible: !apps.inScope && !apps.ready && !saved.visible }
        Box {
            d: apps.d; inset: 13
            visible: apps.ready && !apps.inScope && !apps.s.paused && (apps.viewOnly || d.pref.firstLaunch)
            RowLayout {
                Glyph { name: "info"; ink: apps.d.accent }
                ZText {
                    objectName: "fusionGuide"
                    d: apps.d; wrap: true; px: 12; Layout.fillWidth: true
                    text: apps.viewOnly
                        ? d.t("仅查看。你可以在 Mac 上移动窗口。要操作、调整大小或关闭远端窗口，请在 Windows 端允许键盘和鼠标。","僅檢視。你可以在 Mac 上拖曳視窗。控制、調整大小及關閉遠端視窗需要 Windows 允許鍵盤和滑鼠。","View only. Drag to move windows on your Mac. To control, resize or close them, allow keyboard and mouse input on Windows.")
                        : d.t("⌘Q 默认只退出 Mac 代理，⌘W 会关闭 Windows 窗口。拖动标题栏只移动本地窗口，拖边会同步调整远端大小。","⌘Q 預設只結束 Mac 代理，⌘W 會關閉 Windows 視窗。拖曳標題列只移動本機視窗，拖曳邊緣會同步調整遠端大小。","By default ⌘Q closes the Mac proxy and ⌘W closes the Windows window. Moving stays local. Resizing changes the window on both computers.")
                }
                ZButton { d: apps.d; visible: !apps.viewOnly; glyph: "close"; small: true; quiet: true; hint: d.t("知道了","知道了","Got it"); onClicked: apps.s.setPreference("firstLaunch", false) }
            }
        }
        PendingDialogRow {
            d: apps.d; library: true; available: apps.ready && !apps.inScope
            onToast: message => apps.toast(message)
        }
        ZText {
            objectName: "emptyApps"
            d: apps.d; visible: apps.ready && !apps.inScope && !apps.items.length
            text: apps.filter === "launch" && !d.allowed(8)
                ? d.t("Windows 未授权启动应用。请在「窗口」中查看已打开的窗口。","Windows 未允許啟動應用程式。請在「視窗」中檢視已開啟的視窗。","App launches are disabled for this session. Choose “Windows” to see open windows.")
                : d.t("没有匹配的应用或窗口","沒有相符的應用程式或視窗","No matching apps or windows")
            muted: true; wrap: true; horizontalAlignment: Text.AlignHCenter
            Layout.fillWidth: true; Layout.topMargin: 34
        }
        GridView {
            id: results
            objectName: "libraryResults"
            Layout.fillHeight: true; Layout.fillWidth: true; Layout.bottomMargin: 16
            readonly property int columns: apps.tiles ? Math.max(1, Math.floor(width / 168)) : 1
            cellWidth: Math.max(1, Math.floor(width / columns))
            cellHeight: apps.tiles ? 145 : 72
            clip: true
            visible: apps.ready && !apps.inScope
            model: apps.items
            currentIndex: -1
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar {}
            onCountChanged: if (apps.selectionKey && apps.active >= 0) positionViewAtIndex(apps.active, GridView.Contain)
            delegate: apps.tiles ? card : windowRow
        }
        Component {
            id: card
            AppTile {
                id: tile
                required property var modelData
                required property int index
                d: apps.d; itemKey: String(index)
                title: modelData.name || modelData.title
                running: !!modelData.running
                subtitle: modelData.restricted ? d.t("仅查看","僅查看","View only")
                        : modelData.parked && running ? d.t("已收起","已收起","Hidden")
                        : running ? d.t("运行中","執行中","Running")
                        : d.t("已安装","已安裝","Installed")
                width: results.cellWidth; height: results.cellHeight
                action: d.openAction(modelData)
                canOpen: !apps.s.paused
                canPin: true; pinned: modelData.pinned; menuAvailable: true
                current: index === apps.active && (!!apps.selectionKey || apps.query.activeFocus)
                function loadArt() { artwork = apps.s.appIcon(modelData.app) }
                Component.onCompleted: loadArt()
                onModelDataChanged: if (modelData) loadArt()
                Connections {
                    target: apps.s
                    function onAppIconChanged(key) { if (key === tile.modelData.app) tile.loadArt() }
                }
                onLaunch: apps.showItem(modelData)
                onPin: { apps.selectionKey = modelData.uid; apps.s.pinApp(modelData.app) }
                onFocusItem: {
                    apps.selectionKey = modelData.uid
                    results.positionViewAtIndex(index, GridView.Contain)
                }
                onMore: location => {
                    apps.selectionKey = modelData.uid
                    context.openAt(modelData.uid, mapToItem(apps, location))
                }
            }
        }
        Component {
            id: windowRow
            Rectangle {
                id: row
                required property var modelData
                required property int index
                readonly property string scope: modelData.restricted ? apps.d.t("仅查看","僅檢視","View only") : ""
                readonly property bool highlighted: index === apps.active && (!!apps.selectionKey || apps.query.activeFocus)
                width: results.cellWidth - 12; height: 66; radius: 11
                HoverHandler { id: hover; blocking: false }
                TapHandler {
                    acceptedButtons: Qt.RightButton
                    onTapped: (eventPoint, button) => {
                        apps.selectionKey = row.modelData.uid
                        context.openAt(row.modelData.uid, row.mapToItem(apps, eventPoint.position))
                    }
                }
                color: highlighted ? apps.d.active : hover.hovered ? apps.d.faint : apps.d.panel
                border.color: highlighted ? apps.d.accent : apps.d.line
                RowLayout {
                    anchors.fill: parent; anchors.leftMargin: 13; anchors.rightMargin: 10; spacing: 7
                    AbstractButton {
                        id: action
                        enabled: !apps.s.paused
                        Layout.fillWidth: true; Layout.fillHeight: true
                        focusPolicy: Qt.StrongFocus
                        Accessible.name: apps.d.openAction(row.modelData) + " " + row.modelData.title
                        Accessible.description: row.modelData.name + (row.scope ? " · " + row.scope : "")
                        onClicked: apps.showItem(row.modelData)
                        onVisualFocusChanged: if (visualFocus) { apps.selectionKey = row.modelData.uid; results.positionViewAtIndex(row.index, GridView.Contain) }
                        Keys.onReturnPressed: click()
                        Keys.onDownPressed: { apps.selectionKey = row.modelData.uid; apps.step(1); apps.focusQuery() }
                        Keys.onUpPressed: { apps.selectionKey = row.modelData.uid; apps.step(-1); apps.focusQuery() }
                        ToolTip.visible: hovered && caption.truncated
                        ToolTip.text: row.modelData.title
                        ToolTip.delay: 480
                        contentItem: RowLayout {
                            spacing: 13
                            LiveIcon { objectName: "launcherArtwork" + row.index; appKey: row.modelData.app; size: 33 }
                            ColumnLayout {
                                Layout.fillWidth: true; spacing: 4
                                ZText {
                                    id: caption
                                    d: apps.d; text: row.modelData.title; strong: true
                                    Layout.fillWidth: true; Layout.minimumWidth: 0
                                }
                                ZText {
                                    d: apps.d; muted: true; px: 12; Layout.fillWidth: true; Layout.minimumWidth: 0
                                    text: row.modelData.open ? (row.scope ? row.scope + "  ·  " : "") + row.modelData.name
                                        + (row.modelData.parked ? d.t("  ·  已收起","  ·  已收起","  ·  Hidden") : "")
                                        + (row.modelData.migrated ? "  ·  HD" : "")
                                        + "  ·  " + row.modelData.width + " × " + row.modelData.height
                                        : d.t("已安装","已安裝","Installed")
                                }
                            }
                        }
                    }
                    ZButton {
                        objectName: "launcherPin" + row.index
                        d: apps.d; selected: row.modelData.pinned; quiet: true; glyph: "star"; small: true
                        hint: selected ? d.t("取消固定","取消釘選","Unpin") : d.t("固定到启动器","釘選到啟動器","Pin to launcher")
                        onClicked: { apps.selectionKey = row.modelData.uid; apps.s.pinApp(row.modelData.app) }
                    }
                    ZButton { d: apps.d; small: true; quiet: true; glyph: "prefs"; text: row.modelData.open && results.width >= 635 ? d.t("窗口设置","視窗設定","Window settings") : ""; hint: d.t("应用与高清设置","應用程式與高畫質設定","App & HD settings"); onClicked: apps.options(row.modelData) }
                    ZButton {
                        d: apps.d; small: true; quiet: true; glyph: "more"
                        hint: d.t("更多操作","更多操作","More actions")
                        onClicked: context.openAt(row.modelData.uid, mapToItem(apps, 0, height))
                    }
                }
            }
        }
        ZButton {
            d: apps.d; quiet: true; start: true; glyph: "grid"; trailingGlyph: "chevron"
            Layout.fillWidth: true; Layout.bottomMargin: 13
            visible: !apps.inScope && !apps.viewOnly && (apps.ready || saved.catalog.length > 0) && apps.height > 470
            text: d.t("Mac 快捷应用","Mac 快捷應用程式","Mac shortcuts")
            detail: d.t("从启动台或 Dock 打开 Windows 应用","從啟動台或 Dock 開啟 Windows 應用程式","Launch Windows apps from the Dock")
            onClicked: apps.shortcuts("")
        }
    }

    ZPopup {
        id: context
        objectName: "appContextMenu"
        modal: false; focus: true; width: 230; padding: 6
        property string uid: ""
        property string sessionId: ""
        readonly property var entry: apps.d.appCatalog.rows.find(row => row.uid === uid && row.session === sessionId)
        readonly property bool manyWindows: apps.tiles && !!entry?.open && apps.d.appCatalog.rows.some(
            row => row.open && row.app === entry.app && row.id !== entry.id)
        onEntryChanged: if (visible && !entry) close()
        function openAt(token, pos) {
            const target = apps.d.appCatalog.rows.find(row => row.uid === token)
            if (!target) return
            sessionId = target.session
            uid = token
            if (!entry) return
            x = Math.max(3, Math.min(pos.x, apps.width - width - 3))
            y = Math.max(3, Math.min(pos.y, apps.height - implicitHeight - 3))
            open()
        }
        popupDesign: apps.d; menuSurface: true
        component Command: ZButton {
            d: apps.d; Layout.fillWidth: true; start: true; menuRow: true; quiet: true; small: true
            enabled: !!context.entry
        }
        contentItem: ColumnLayout {
            spacing: 3
            Command {
                glyph: "star"; objectName: "appContextPin"
                text: context.entry?.pinned ? d.t("取消固定","取消釘選","Unpin") : d.t("固定","釘選","Pin")
                onClicked: { const row = context.entry; context.close(); if (row) apps.s.pinApp(row.app) }
            }
            Command {
                glyph: "grid"; text: context.entry ? d.openAction(context.entry) : ""
                enabled: !!context.entry && !apps.s.paused
                onClicked: { const row = context.entry; context.close(); apps.showItem(row) }
            }
            Command {
                objectName: "appContextOptions"
                glyph: "prefs"; text: context.entry?.open && !apps.tiles ? d.t("窗口设置","視窗設定","Window settings") : d.t("应用设置","應用程式設定","App settings")
                onClicked: { const row = context.entry; context.close(); if (row) apps.options(row) }
            }
            Command {
                objectName: "appCreateShortcut"
                glyph: "pin"; text: d.t("创建快捷应用","建立捷徑","Create shortcut")
                enabled: !!context.entry && !apps.s.creatingShortcut && !apps.s.paused
                onClicked: { const row = context.entry; context.close(); apps.saveShortcut(row) }
            }
            Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: apps.d.line; visible: admin.visible || !!context.entry?.open }
            Command {
                id: admin
                objectName: "appContextAdmin"
                visible: !!context.entry?.adminSession && !context.entry?.owner && !context.entry?.restricted
                enabled: visible && !apps.s.paused && apps.s.personalControl && !apps.s.preview
                glyph: "shield"; text: d.t("以管理员身份运行","以系統管理員身分執行","Run as administrator")
                onClicked: {
                    const row = context.entry
                    context.close()
                    if (row) apps.s.runAsAdministrator(row)
                }
            }
            Command {
                objectName: "appContextClose"
                visible: !!context.entry?.open
                enabled: visible && !apps.s.paused && (context.manyWindows || (!apps.viewOnly && !context.entry.restricted && !context.entry.parked))
                glyph: context.manyWindows ? "grid" : "close"
                text: context.manyWindows ? d.t("选择窗口…","選擇視窗…","Choose window…") : d.t("关闭窗口","關閉視窗","Close window")
                danger: !context.manyWindows
                onClicked: {
                    const row = context.entry, choose = context.manyWindows
                    context.close()
                    if (!row) return
                    if (choose) {
                        apps.filter = "open"
                        apps.query.text = row.name
                    } else if (!apps.s.closeEntry(row)) {
                        apps.toast(d.t("无法关闭此窗口，请检查连接和控制权限。","無法關閉此視窗，請檢查連線和控制權限。","Cannot close this window. Check your connection and control access."))
                    }
                }
            }
        }
    }

    ZSheet {
        id: preferences
        objectName: "appPreferencesSheet"
        d: apps.d; glyph: "prefs"; preferredWidth: 552
        title: row?.open && !apps.tiles ? d.t("窗口设置","視窗設定","Window settings") : d.t("应用设置","應用程式設定","App settings")
        property var values: ({})
        property bool savedLayout: false
        property bool showKeys: false
        property var row: apps.editing
        onAboutToShow: {
            showKeys = false
            appKeys.custom = false
            appKeys.clearDraft()
            savedLayout = !!row && apps.s.hasSavedWindowLayout(row.app)
            if (row) values = apps.s.appPreferences(row.app)
        }
        function update(key: string, value) {
            if (!row) return
            apps.s.appPreference(row.app, key, value)
            if (row) values = apps.s.appPreferences(row.app)
        }
        actions: [
            ZButton {
                d: apps.d; small: true; text: d.t("恢复应用默认值","還原應用程式預設值","Use global defaults")
                onClicked: {
                    if (!preferences.row) return
                    appKeys.clearDraft()
                    appKeys.custom = false
                    const app = preferences.row.app
                    apps.s.restoreAppDefaults(app)
                    preferences.values = apps.s.appPreferences(app)
                }
            },
            ZButton {
                d: apps.d; small: true; visible: preferences.savedLayout
                text: d.t("忘记窗口布局","忘記視窗佈局","Forget layout")
                hint: d.t("下次连接时自动摆放这个应用的窗口。","下次連線時自動排列這個應用程式的視窗。","Use automatic placement for this app next time.")
                onClicked: {
                    if (preferences.row && apps.s.forgetWindowLayout(preferences.row.app)) {
                        preferences.savedLayout = false
                        apps.toast(d.t("已忘记布局，当前窗口保持原位。","已忘記佈局，目前視窗保留原位。","Layout forgotten. Current windows stay in place."))
                    }
                }
            },
            Item { Layout.fillWidth: true },
            ZButton { d: apps.d; text: d.t("完成","完成","Done"); primary: true; onClicked: preferences.close() }
        ]
        ColumnLayout {
            Layout.fillWidth: true; spacing: 13
            RowLayout {
                spacing: 12
                LiveIcon { appKey: preferences.row?.app || ""; size: 42 }
                ColumnLayout {
                    Layout.fillWidth: true; spacing: 4
                    ZText { d: apps.d; text: preferences.row?.name || ""; strong: true; px: 16; Layout.fillWidth: true }
                    ZText {
                        d: apps.d; Layout.fillWidth: true; px: 12; muted: true
                        text: preferences.row?.open && preferences.row.title !== preferences.row.name
                              ? preferences.row.title : apps.s.deviceName || d.t("远程应用","遠端應用程式","Remote app")
                    }
                }
                ZButton {
                    d: apps.d; glyph: "pin"; small: true
                    enabled: !apps.s.creatingShortcut
                    text: apps.s.creatingShortcut ? d.t("正在创建…","正在建立…","Creating…")
                                                  : d.t("创建快捷应用","建立 Mac 快捷應用程式","Create shortcut")
                    hint: "~/Applications/Zephpane"
                    onClicked: {
                        const row = preferences.row
                        preferences.close()
                        apps.saveShortcut(row)
                    }
                }
                ZButton {
                    d: apps.d; small: true
                    text: preferences.row ? d.openAction(preferences.row) : ""
                    enabled: !!preferences.row && !apps.s.paused
                    onClicked: {
                        const target = preferences.row
                        preferences.close()
                        if (target) apps.s.selectEntry(target)
                    }
                }
            }
            ZText {
                objectName: "activeWindowPicture"
                d: apps.d; px: 12; muted: true; Layout.fillWidth: true
                visible: !!preferences.row?.open && !!preferences.row.videoTrack &&
                         !preferences.row.owner && !preferences.row.restricted && !apps.s.secureDesktop
                text: visible && preferences.visible && apps.ready
                    ? d.windowVideo(preferences.row, apps.s.video.rows || []) ||
                      d.t("等待此窗口的画面统计…","等待此視窗的畫面統計…","Waiting for this window’s video stats…") : ""
            }
            RowLayout {
                visible: !!preferences.row?.open
                ZButton { d: apps.d; text: d.t("适合屏幕","符合螢幕","Fit"); small: true; onClicked: apps.s.localAction("fit", preferences.row.id) }
                ZButton { d: apps.d; text: d.t("原始像素","原始像素","Actual pixels"); small: true; onClicked: apps.s.localAction("pixel", preferences.row.id) }
                ZButton { d: apps.d; text: d.t("重置放大","重設縮放","Reset zoom"); small: true; onClicked: apps.s.localAction("reset", preferences.row.id) }
            }
            ColumnLayout {
                Layout.fillWidth: true; spacing: 5
                visible: apps.ready && apps.s.personalControl && !!preferences.row?.open &&
                         !preferences.row.owner && !preferences.row.restricted && !preferences.row.parked &&
                         apps.s.macScreens.length > 1
                ZText {
                    d: apps.d; strong: true
                    text: d.t("把这个窗口移到","將此視窗移至","Move this window to")
                }
                Flow {
                    Layout.fillWidth: true; Layout.preferredHeight: childrenRect.height; spacing: 6
                    Repeater {
                        model: apps.s.macScreens
                        ZButton {
                            required property var modelData
                            required property int index
                            d: apps.d; small: true; enabled: !apps.s.paused
                            text: (index + 1) + " · " + modelData.name
                            hint: modelData.width + " × " + modelData.height
                            onClicked: {
                                if (!preferences.row || !apps.s.moveMacWindow(preferences.row, modelData.key))
                                    apps.toast(d.t("请确认窗口和显示器仍然可用。","請確認視窗與顯示器仍然可用。","Check that the window and display are still available."))
                                else preferences.close()
                            }
                        }
                    }
                }
            }
            ZToggle { d: apps.d; Layout.fillWidth: true; text: d.t("优先按原始像素显示","優先依原始像素顯示","Prefer actual pixels"); on: preferences.values.scaleMode === "pixel"; onUpdateValue: v => preferences.update("scaleMode", v ? "pixel" : "auto") }
            ZToggle {
                d: apps.d; Layout.fillWidth: true; text: d.t("高清融合时留在原屏","高畫質融合時留在原螢幕","Keep on original display in HD Fusion")
                on: !!preferences.values.skipHD; onUpdateValue: v => preferences.update("skipHD", v)
            }
            AppPresentation {
                d: apps.d; session: apps.s; values: preferences.values
                visible: !!apps.s.personalControl
                Layout.fillWidth: true
                onSetOption: (key, value) => preferences.update(key, value)
            }
            ZButton {
                objectName: "appKeyDetails"
                d: apps.d; glyph: "keyboard"; start: true; quiet: true
                Layout.fillWidth: true
                text: d.t("快捷键映射","快速鍵對應","Shortcut mapping")
                detail: preferences.values.usesGlobalKeys ? d.t("沿用全局映射","使用全域對應","Use global shortcuts")
                      : (preferences.values.keyProfile === "terminal" ? d.t("终端","終端機","Terminal")
                        : preferences.values.keyProfile === "developer" ? d.t("开发","開發","Developer")
                        : d.t("办公","辦公","Office")) +
                        (Object.keys(appKeys.bindings).length ? d.t(" · 含自定义"," · 含自訂"," · Custom") : "")
                trailingGlyph: preferences.showKeys ? "down" : "chevron"
                onClicked: preferences.showKeys = !preferences.showKeys
            }
            KeyBindings {
                id: appKeys; d: apps.d; values: preferences.values; perApp: true
                visible: preferences.showKeys
                onEdit: (key, value) => preferences.update(key,value)
            }
            ZToggle { d: apps.d; Layout.fillWidth: true; text: d.t("原样发送按键","原樣傳送按鍵","Raw keys"); on: !!preferences.values.rawKeys; onUpdateValue: v => preferences.update("rawKeys", v) }
            ZToggle { d: apps.d; Layout.fillWidth: true; text: d.t("显示 Dock 角标","顯示 Dock 角標","Dock badge"); on: !!preferences.values.badge; onUpdateValue: v => preferences.update("badge", v) }
            PanelTitle { d: apps.d; visible: !!preferences.row?.open; text: d.t("高清融合","高畫質融合","HD Fusion"); glyph: "pc" }
            ZText {
                d: apps.d; visible: !!preferences.row?.open; wrap: true; muted: true; px: 12; Layout.fillWidth: true
                text: !d.allowed(65536) ? d.t("Windows 需要明确允许调整布局。","Windows 需明確允許調整佈局。","Windows must grant permission to change the layout.")
                    : preferences.row?.owner ? d.t("请从主窗口移动，关联的对话框会跟随。","請從主視窗移動，關聯對話框會跟隨。","Move the parent window. Its dialogs follow it.")
                    : apps.s.monitors.some(m => m.nativeCanvas) ? d.t("窗口已在唯一在线的虚拟屏上。","視窗已在唯一上線的虛擬螢幕上。","Windows are already on the only connected virtual display.")
                    : !apps.hd.length ? d.t("未找到可用的虚拟屏。","找不到可用的虛擬螢幕。","No suitable virtual display found.")
                    : d.t("窗口会离开物理屏。Windows 主屏会显示已移动的应用，可随时还原。","視窗將離開實體螢幕。Windows 主螢幕會顯示移動清單，可隨時還原。","This moves the window off the physical display. Windows shows a list on the main screen. You can restore it at any time.")
            }
            Repeater {
                model: apps.hd
                ZButton {
                    required property var modelData
                    d: apps.d; glyph: "expand"; primary: true
                    visible: !apps.s.layoutLocked && d.allowed(65536) && !!preferences.row?.open && !preferences.row?.owner && !preferences.row?.migrated
                    enabled: !apps.s.paused
                    text: d.t("移到虚拟屏  ","移至虛擬螢幕  ","Move to virtual display  ") + modelData.width + " × " + modelData.height
                    onClicked: apps.parkOrMove(preferences.row, modelData.display)
                }
            }
            ZButton { d: apps.d; visible: !!preferences.row?.migrated; glyph: "back"; text: d.t("还原到原显示器","還原至原顯示器","Restore original display"); onClicked: apps.parkOrMove(preferences.row, "") }
        }
    }
}
