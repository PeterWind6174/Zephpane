pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls.Basic

ColumnLayout {
    id: scope
    required property Design d
    required property string query
    property string group: "scope"
    property bool searching: false
    property string selectedId: ""
    function identity(entry): string { return entry.iconKey || entry.label }
    readonly property int selectedIndex: {
        if (!searching || !matches.length) return -1
        if (selectedId) return matches.findIndex(row => identity(row) === selectedId)
        return query.trim() ? 0 : -1
    }
    function step(direction: int) {
        if (!matches.length || !searching) return
        const next = selectedIndex < 0 ? (direction < 0 ? matches.length - 1 : 0)
            : (selectedIndex + direction + matches.length) % matches.length
        selectedId = identity(matches[next])
    }
    function submit() {
        if (visible && !locked && !loading && selectedIndex >= 0)
            manage(matches[selectedIndex].label)
    }
    function revealSelection() {
        if (selectedIndex < 0) return
        const view = tiles ? cards : apps
        if (view && selectedIndex < view.count)
            view.positionViewAtIndex(selectedIndex, GridView.Contain)
    }
    onSelectedIndexChanged: Qt.callLater(revealSelection)
    onQueryChanged: {
        selectedId = ""
        if (cards && apps) {
            cards.positionViewAtBeginning()
            apps.positionViewAtBeginning()
        }
    }
    property bool agent: false
    signal edit(string label)
    readonly property bool host: d.hostSide
    readonly property bool locked: host && (d.session.busy || d.session.server.active)
    readonly property bool tiles: host && !agent && group !== "open" && group !== "scope"
    readonly property var pins: host ? d.session.scope.pinned : []
    property bool pinError: false
    function pin(key: string): void {
        pinError = !d.session.scope.togglePin(key)
    }
    onGroupChanged: { selectedId = ""; pinError = false; if (actions && actions.visible) actions.close() }
    readonly property bool loading: host && d.session.scope.scanning
    property var localApps: []
    readonly property var entries: host ? d.session.scope.library : localApps
    readonly property var matches: {
        const q = query.toLocaleLowerCase().trim()
        const order = group === "pin" ? pins : group === "recent" && host ? d.session.scope.recent : null
        const rows = entries.filter(row => (!q || row.label.toLocaleLowerCase().includes(q))
            && (group !== "open" || row.live) && (group !== "launch" || row.installed)
            && (!tiles || !!row.iconKey) && (!order || order.includes(row.iconKey)))
        return order ? rows.sort((a,b) => order.indexOf(a.iconKey) - order.indexOf(b.iconKey)) : rows
    }
    spacing: 10
    Layout.fillWidth: true; Layout.fillHeight: true
    function refresh() {
        if (!visible) return
        if (host) d.session.scope.browse()
        else localApps = d.shell.localApplications()
    }
    onVisibleChanged: {
        if (visible) Qt.callLater(refresh)
        else { selectedId = ""; localApps = [] }
    }
    Component.onCompleted: if (visible) Qt.callLater(refresh)
    Connections {
        target: scope.host ? scope.d.session.scope : null
        function onFinished(saved: bool) { if (saved) scope.refresh() }
    }
    function image(row): string {
        if (!row) return ""
        if (!host) return row.art || ""
        return row.iconKey ? d.session.scope.libraryIcon(row.iconKey) : ""
    }
    component LocalArt: EntryIcon {
        id: localIcon
        required property var entry
        d: scope.d
        glyph: entry.live ? "pc" : "grid"
        Connections {
            target: scope.host ? scope.d.session.scope : null
            function onArtworkChanged() { localIcon.sourceUrl = scope.image(localIcon.entry) }
        }
        onEntryChanged: sourceUrl = scope.image(entry)
        Component.onCompleted: sourceUrl = scope.image(entry)
    }
    function manage(label: string) {
        if (host) scope.edit(label)
        else d.unavailable(d.t("允许本机被控","允許控制本機","Allow remote access"))
    }
    function summary(row): string {
        if (!host) return d.t("本机运行中","本機執行中","Running locally")
        const states = [row.live ? d.t("运行中","執行中","Running") : d.t("已登记","已登記","Registered")]
        if (agent) {
            if (row.inspect) states.push(d.t("允许查询","允許查詢","Inspection"))
            if (row.capture) states.push(d.t("允许截图","允許截圖","Capture"))
            if (!row.inspect && !row.capture) states.push(d.t("未授权","未授權","Not allowed"))
        } else {
            if (row.hidden) states.push(d.t("不参与融合","不參與融合","Hidden from Fusion"))
            if (row.noLaunch || row.hidden) states.push(d.t("禁止远程启动","禁止遠端啟動","Remote launch off"))
        }
        return states.join("  ·  ")
    }
    RowLayout {
        Layout.fillWidth: true
        ZText {
            d: scope.d; strong: true; Layout.fillWidth: true
            text: scope.host ? d.t("本机应用","本機應用程式","Local applications") : d.t("这台 Mac 上的应用","此 Mac 的應用程式","Apps on this Mac")
        }
        ZButton {
            d: scope.d; glyph: "refresh"; quiet: true; small: true
            enabled: !scope.loading
            text: d.t("刷新应用","重新整理","Refresh")
            onClicked: scope.refresh()
        }
        ZButton {
            d: scope.d; primary: true; small: true; glyph: "prefs"
            objectName: scope.host ? (scope.agent ? "agentScopeButton" : "appScopeButton") : "localAppScope"
            text: d.t("管理应用范围","管理應用程式範圍","Manage apps")
            enabled: !scope.locked
            onClicked: scope.manage("")
        }
    }
    ZText {
        d: scope.d; wrap: true; muted: !scope.locked; Layout.fillWidth: true; px: 12
        text: !scope.host ? d.t("仅在本机列出运行中的应用。Mac 被控功能正在开发中。","僅在本機列出執行中的應用程式。Mac 被控功能開發中。","Running apps are shown locally. Remote access to this Mac is in development.")
            : scope.locked ? d.t("现在可以查看应用。暂停接入并关闭账号编辑窗口后可调整权限。","目前可以檢視。暫停連線並關閉帳號編輯視窗後可調整權限。","Pause access and close account editing before changing permissions.")
            : scope.agent ? d.t("在这里限制 Agent 可查询和截图的应用。连接时仍需授权。","限制 Agent 可查詢和截圖的應用程式。連線時仍需授權。","Control inspection and capture per app. Session approval is still required.")
            : d.t("设置哪些应用可参与融合或远程启动。共享整屏时，屏幕上的内容仍然可见。","設定可融合或遠端啟動的程式。分享整個桌面時仍會顯示螢幕內容。","Choose what can be shown in Fusion or launched remotely. The desktop still shows all visible content.")
    }
    ZText {
        d: scope.d; Layout.fillWidth: true; visible: scope.pinError; color: d.danger; wrap: true
        text: d.t("固定项无法保存。请检查本机设置，或先取消一项固定。","無法儲存釘選項目，請檢查本機設定或取消一項釘選。","Couldn’t save pins. Check your settings or unpin an item.")
    }
    GridView {
        id: cards
        visible: scope.tiles && count > 0
        Layout.fillWidth: true; Layout.fillHeight: true; Layout.minimumHeight: 78
        clip: true
        cellWidth: Math.max(1, Math.floor(width / Math.max(1, Math.floor(width / 168))))
        cellHeight: 145
        currentIndex: -1
        model: scope.tiles ? scope.matches : []
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar {}
        delegate: AppTile {
            id: localCard
            required property var modelData
            required property int index
            width: cards.cellWidth; height: cards.cellHeight
            d: scope.d; fallback: modelData.live ? "pc" : "grid"
            title: modelData.label; running: modelData.live
            itemKey: "Local" + index
            current: index === scope.selectedIndex
            canPin: !!modelData.iconKey
            pinned: scope.pins.includes(modelData.iconKey)
            menuAvailable: canPin
            onPin: scope.pin(modelData.iconKey)
            onMore: pos => actions.showFor(modelData, mapToItem(scope, pos.x, pos.y))
            Connections {
                target: scope.host ? scope.d.session.scope : null
                function onArtworkChanged() { localCard.artwork = scope.image(localCard.modelData) }
            }
            onModelDataChanged: artwork = scope.image(modelData)
            Component.onCompleted: artwork = scope.image(modelData)
            subtitle: scope.summary(modelData)
            action: d.t("管理应用","管理應用程式","Manage app")
            canOpen: !scope.locked
            onLaunch: scope.manage(modelData.label)
            onFocusItem: cards.positionViewAtIndex(index, GridView.Contain)
        }
    }
    Rectangle {
        visible: !scope.tiles || !cards.count
        Layout.fillWidth: true; Layout.fillHeight: true; Layout.minimumHeight: 78
        color: scope.d.panel; radius: scope.d.cardRadius; border.color: scope.d.line
        ListView {
            id: apps
            anchors.fill: parent; anchors.margins: 7
            clip: true; boundsBehavior: Flickable.StopAtBounds
            model: scope.tiles ? [] : scope.matches; currentIndex: -1; spacing: 3
            ScrollBar.vertical: ScrollBar {}
            delegate: AbstractButton {
                id: row
                required property int index
                required property var modelData
                width: apps.width-10; height: 55
                hoverEnabled: true; focusPolicy: Qt.StrongFocus
                Accessible.name: modelData.label
                Accessible.description: scope.summary(modelData)
                onClicked: if (!scope.locked) scope.manage(modelData.label)
                TapHandler {
                    acceptedButtons: Qt.RightButton; enabled: scope.host && !scope.agent && !!row.modelData.iconKey
                    onTapped: p => actions.showFor(row.modelData, row.mapToItem(scope, p.position.x, p.position.y))
                }
                Keys.onMenuPressed: if (scope.host && !scope.agent && modelData.iconKey)
                    actions.showFor(modelData, mapToItem(scope, width - 32, height / 2))
                background: Rectangle {
                    radius: 9
                    color: !scope.locked && row.hovered ? scope.d.faint : "transparent"
                    border.width: row.visualFocus ? 2 : row.index === scope.selectedIndex ? 1 : 0
                    border.color: scope.d.accent
                }
                contentItem: RowLayout {
                    spacing: 12
                    LocalArt { Layout.leftMargin: 10; entry: row.modelData; size: 30 }
                    ColumnLayout {
                        Layout.fillWidth: true; spacing: 3
                        ZText { d: scope.d; text: row.modelData.label; strong: true; Layout.fillWidth: true; Layout.minimumWidth: 0 }
                        ZText { d: scope.d; text: scope.summary(row.modelData); muted: true; px: 12; Layout.fillWidth: true; Layout.minimumWidth: 0 }
                    }
                    Glyph { name: "prefs"; ink: scope.d.quiet; visible: !scope.locked; Layout.rightMargin: 10; size: 16 }
                }
            }
        }
        ZText {
            anchors.centerIn: parent; d: scope.d; muted: true; visible: !apps.count; px: 13
            text: scope.loading ? d.t("正在读取应用…","正在讀取應用程式…","Reading apps…")
                : !scope.query && scope.group === "pin" ? d.t("在应用卡片上点图钉，即可固定到这里。","在應用程式卡片點圖釘即可釘選。","Pin an application from its card to see it here.")
                : !scope.query && scope.group === "recent" ? d.t("本次运行中通过 Zephpane 打开的应用会显示在这里。","本次透過 Zephpane 開啟的應用程式會顯示在這裡。","Apps opened via Zephpane this session appear here.")
                : d.t("没有匹配项","沒有相符項目","No matching apps")
        }
    }
    ZPopup {
        id: actions
        objectName: "localAppActions"
        implicitWidth: 238; padding: 6; focus: true
        property string key: ""
        property string label: ""
        property bool adminLaunch: false
        readonly property bool pinned: scope.pins.includes(key)
        function showFor(row, pos) {
            key = row.iconKey
            label = row.label
            adminLaunch = !!row.adminLaunch
            x = Math.max(0, Math.min(pos.x, scope.width - width))
            y = Math.max(0, Math.min(pos.y, scope.height - implicitHeight))
            open()
        }
        onClosed: { key = ""; label = "" }
        Connections {
            target: scope.host ? scope.d.session.scope : null
            function onLibraryChanged() { actions.close() }
        }
        popupDesign: scope.d; menuSurface: true
        contentItem: ColumnLayout {
            spacing: 3
            ZButton {
                d: scope.d; Layout.fillWidth: true; start: true; menuRow: true; quiet: true; small: true
                glyph: "pin"; text: actions.pinned ? d.t("取消固定","取消釘選","Unpin") : d.t("固定","釘選","Pin")
                onClicked: { const key = actions.key; actions.close(); scope.pin(key) }
            }
            ZButton {
                d: scope.d; Layout.fillWidth: true; start: true; menuRow: true; quiet: true; small: true
                glyph: "prefs"; enabled: !scope.locked
                text: d.t("应用设置","應用程式設定","App settings")
                onClicked: { const app = actions.label; actions.close(); scope.manage(app) }
            }
            ZButton {
                d: scope.d; Layout.fillWidth: true; start: true; menuRow: true; quiet: true; small: true
                objectName: "localAppAdmin"
                visible: scope.host && actions.adminLaunch
                enabled: visible && !scope.loading
                glyph: "shield"; text: d.t("以管理员身份运行","以系統管理員身分執行","Run as administrator")
                onClicked: {
                    const key = actions.key
                    actions.close()
                    scope.d.session.scope.runAsAdministrator(key)
                }
            }
        }
    }
}

