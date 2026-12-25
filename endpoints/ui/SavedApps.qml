pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ColumnLayout {
    id: saved
    required property Design d
    required property string category
    required property string query
    required property bool showingApps
    readonly property var s: d.session
    property var choices: []
    property string selected: ""
    readonly property var device: choices.find(x => x.id === selected)
    readonly property bool canBrowse: showingApps && !s.connected && !s.opening && s.canBrowseLan
    readonly property var catalog: canBrowse && device ? device.items : []
    readonly property var results: {
        if (category === "open" || category === "scope") return []
        const q = d.appCatalog.fold(query.trim())
        const matches = catalog.filter(row => (category !== "pin" || row.pinned) && (category !== "recent" || row.recent >= 0)
            && (!q || d.appCatalog.rank(q, d.appCatalog.fold(row.title + " " + row.terms)) >= 0))
        if (category === "recent") matches.sort((left, right) => left.recent - right.recent)
        return matches
    }
    readonly property string pending: s.requestedApp === "@start" ? d.t("开始菜单","開始功能表","Start menu") : s.requestedApp
    signal devices()
    signal shortcuts(string key)
    signal toast(string message)
    signal all()
    Layout.fillWidth: true; Layout.fillHeight: true; Layout.bottomMargin: 16
    spacing: 10

    function reload(): void {
        if (!canBrowse) {
            if (choices.length) choices = []
            if (picker.visible) picker.close()
            return
        }
        const next = s.libraryDevices()
        if (!next.some(card => card.id === selected))
            selected = next.length ? next[0].id : ""
        // A catalog only changes at session close, when choices are cleared.
        // Avoid serializing every icon on account and discovery updates.
        if (next.length !== choices.length || next.some((row, index) => {
            const old = choices[index]
            return row.id !== old.id || row.name !== old.name || row.last !== old.last
                || row.launch !== old.launch || row.items.length !== old.items.length
        })) choices = next
    }
    function switchDevice(): void {
        reload()
        if (canBrowse && choices.length) picker.open()
        else devices()
    }
    function connectTo(item: string): void {
        if (!canBrowse || !device) return
        if (item && !device.launch) {
            toast(d.t("需要 Windows 授权启动应用。","需要 Windows 授權啟動應用程式。","Allow app launch on Windows first."))
            return
        }
        if (!s.connectLibrary(device.id, item)) {
            if (s.needsLanAddress) { devices(); return }
            toast(d.t("设备状态已变，请重新选择。","裝置狀態已變，請重新選擇。","Device status changed. Choose the device again."))
        }
    }
    function step(delta: int): void {
        if (!list.count) return
        list.currentIndex = Math.min(list.count - 1, Math.max(0, list.currentIndex + delta))
        list.positionViewAtIndex(list.currentIndex, GridView.Contain)
    }
    function submit(): void {
        const row = results[list.currentIndex]
        if (row && list.currentItem?.modelData.key === row.key) connectTo(row.key)
    }
    // During disconnect the media, login and LAN cards settle separately.
    // Coalesce the notifications after all QML bindings have been updated.
    Component.onCompleted: Qt.callLater(reload)
    onCanBrowseChanged: {
        if (!canBrowse) {
            if (choices.length) choices = []
            if (picker && picker.visible) picker.close()
        } else Qt.callLater(reload)
    }
    onSelectedChanged: if (list) list.currentIndex = 0
    onResultsChanged: if (list) list.currentIndex = results.length ? 0 : -1
    Connections {
        target: saved.s
        function onHomeChanged() { if (saved.showingApps) Qt.callLater(saved.reload) }
        function onCodesReady() { if (saved.showingApps) saved.devices() }
        function onStartupChanged() { if (saved.showingApps) Qt.callLater(saved.reload) }
    }
    ZSheet {
        id: picker; d: saved.d; glyph: "devices"
        title: d.t("切换设备","切換裝置","Switch device")
        Repeater {
            model: saved.choices
            ZButton {
                required property var modelData
                d: saved.d; Layout.fillWidth: true; start: true
                selected: saved.selected === modelData.id
                glyph: selected ? "tick" : "pc"; text: modelData.name
                onClicked: { saved.selected = modelData.id; picker.close() }
            }
        }
        actions: [
            ZButton { d: saved.d; glyph: "devices"; quiet: true
                text: d.t("全部设备","所有裝置","All devices")
                onClicked: { picker.close(); saved.devices() } },
            Item { Layout.fillWidth: true },
            ZButton { d: saved.d; text: d.t("完成","完成","Done"); onClicked: picker.close() }
        ]
    }
    Box {
        d: saved.d; visible: !!saved.device && !saved.s.opening && !saved.results.length
        RowLayout {
            Layout.fillWidth: true; spacing: 14
            Rectangle {
                implicitWidth: 44; implicitHeight: 44; radius: 13; color: saved.d.active
                Glyph { anchors.centerIn: parent; name: saved.category === "open" ? "fusion" : "grid"; ink: saved.d.accent; size: 23 }
            }
            ColumnLayout {
                Layout.fillWidth: true; spacing: 4
                ZText {
                    d: saved.d; Layout.fillWidth: true; strong: true; wrap: true
                    text: saved.category === "open" ? d.t("连接后查看实时窗口","連線後查看即時視窗","Connect to see live windows")
                         : !saved.catalog.length ? d.t("连接后加载应用列表","連線後載入應用程式清單","Connect to load the app library")
                         : d.t("没有匹配的应用","沒有相符的應用程式","No matching apps")
                }
                ZText {
                    d: saved.d; Layout.fillWidth: true; muted: true; px: 12; wrap: true
                    text: saved.catalog.length && saved.category !== "open"
                        ? d.t("试试其他名称，或连接设备刷新列表。","試試其他名稱，或連線裝置重新整理清單。","Try another name or connect to refresh the list.")
                        : d.t("从这里进入融合，直接打开 Windows 应用。","從這裡進入融合，直接開啟 Windows 應用程式。","Enter Fusion to open Windows apps.")
                }
            }
            ZButton { d: saved.d; small: true; quiet: true; visible: saved.catalog.length > 0 && saved.category !== "open"
                text: d.t("全部","全部","All"); onClicked: saved.all() }
            ZButton { d: saved.d; primary: true; glyph: "link"; objectName: "libraryConnect"
                text: d.t("连接","連線","Connect"); onClicked: saved.connectTo("") }
        }
    }
    GridView {
        id: list
        objectName: "savedAppList"
        visible: !!saved.device && count > 0 && !saved.s.opening
        Layout.fillWidth: true; Layout.fillHeight: true; Layout.minimumHeight: 0
        model: saved.results; clip: true
        cellWidth: Math.max(1, Math.floor(width / Math.max(1, Math.floor(width / 168))))
        cellHeight: 145
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar {}
        delegate: AppTile {
            required property var modelData
            required property int index
            d: saved.d
            width: list.cellWidth; height: list.cellHeight
            title: modelData.title; artwork: modelData.icon || ""; pinned: modelData.pinned
            subtitle: d.t("连接并打开","連線並開啟","Connect and open")
            action: subtitle; current: GridView.isCurrentItem
            onFocusItem: list.currentIndex = index
            onLaunch: saved.connectTo(modelData.key)
        }
    }
    PanelTitle {
        d: saved.d; visible: saved.s.shortcuts.length && !list.visible && !saved.s.opening
        glyph: "pin"; text: d.t("Mac 快捷应用","Mac 捷徑應用程式","Mac shortcuts")
    }
    ListView {
        visible: !list.visible && !saved.s.opening && saved.s.shortcuts.length > 0
        Layout.fillWidth: true; Layout.fillHeight: true
        model: saved.s.shortcuts.filter(x => saved.d.match(saved.query, x.title + " " + x.deviceName))
        clip: true; spacing: 5; boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar {}
        delegate: ZButton {
            required property var modelData
            d: saved.d; width: ListView.view.width - 9; height: 42; start: true; glyph: "grid"
            text: modelData.title + "  ·  " + modelData.deviceName
            onClicked: saved.shortcuts(modelData.key)
        }
    }
    Item { Layout.fillHeight: true; visible: !list.visible && (!saved.s.shortcuts.length || saved.s.opening) }
}
