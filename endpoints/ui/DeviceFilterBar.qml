pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

ColumnLayout {
    id: bar
    required property Design d
    required property var options
    required property string current
    property bool pinnedSearch: false
    property bool searching: false
    property bool canRefresh: true
    property bool refreshing: false
    property var groups: null
    readonly property string query: field.text.trim()
    readonly property var book: d.session.deviceGroups
    readonly property var sortChoices: [
        ["recent", d.hostSide ? d.t("最近授权","最近授權","Recently trusted") : d.t("最近连接","最近連線","Recently connected")],
        ["name", d.t("设备名称","裝置名稱","Device name")],
        ["online", d.t("在线优先","線上優先","Online first")],
        ["group", d.t("分组顺序","群組順序","Group order")]
    ].filter(item => !(item[0] === "online" && d.hostSide) && !(item[0] === "group" && !groups))
    readonly property string sortMode: sortChoices.some(item => item[0] === book.sortOrder) ? book.sortOrder : "recent"
    signal picked(string key)
    signal refresh()
    signal accepted()
    Layout.fillWidth: true
    spacing: 9

    // A sorted list only changes the presentation. Operations are bound to
    // the verified identity/ticket on the card, never to the visible index.
    function ordered(input, online = null) {
        const mode = sortMode
        if (mode === "recent" && !d.hostSide) return input
        const groupsByName = mode === "group" ? book.names : []
        const items = Array.from(input, (row, index) => {
            const group = mode === "group" ? groupsByName.indexOf(groups.groupOf(row)) : -1
            return {row, index, group: group < 0 ? groupsByName.length : group,
                    online: mode === "online" && !!online && !!online(row),
                    label: String(row.label || row.name || "").toLocaleLowerCase()}
        })
        items.sort((a,b) => {
            if (!!a.row.pinned !== !!b.row.pinned) return a.row.pinned ? -1 : 1
            if (a.online !== b.online) return a.online ? -1 : 1
            if (a.group !== b.group) return a.group - b.group
            if (mode === "name") return a.label.localeCompare(b.label) || a.index - b.index
            return (b.row.last || 0) - (a.row.last || 0) || a.index - b.index
        })
        return items.map(item => item.row)
    }
    function clear() {
        field.clear()
        searching = false
        if (groups) groups.resetFilter()
    }
    RowLayout {
        Layout.fillWidth: true
        spacing: 4
        LineTabs {
            d: bar.d; current: bar.current; options: bar.options
            prefix: "deviceFilter"
            onPicked: value => bar.picked(value)
        }
        ZButton {
            id: orderButton; objectName: "sortDeviceList"
            d: bar.d; small: true; quiet: true; glyph: "sort"
            selected: ordering.visible || bar.sortMode !== "recent"
            hint: d.t("设备排序","裝置排序","Sort devices") + " · " +
                  (bar.sortChoices.find(item => item[0] === bar.sortMode)?.[1] || "")
            onClicked: ordering.visible ? ordering.close() : ordering.open()
            AnchoredMenu {
                id: ordering; trigger: orderButton
                width: bar.d.lang === "en" ? 228 : 188
                contentItem: ColumnLayout {
                    spacing: 2
                    ZText {
                        d: bar.d; muted: true; px: 12; Layout.margins: 7
                        text: d.t("固定的设备始终在前","釘選的裝置一律在前","Pinned devices stay on top")
                    }
                    Repeater {
                        model: bar.sortChoices
                        ZButton {
                            required property var modelData
                            d: bar.d; menuRow: true; start: true; quiet: true
                            Layout.fillWidth: true; text: modelData[1]
                            objectName: "deviceOrder_" + modelData[0]
                            selected: bar.sortMode === modelData[0]
                            trailingGlyph: selected ? "tick" : ""
                            onClicked: {
                                ordering.close()
                                bar.book.setSortOrder(modelData[0])
                            }
                        }
                    }
                }
            }
        }
        ZButton {
            objectName: "findDevice"
            d: bar.d; small: true; quiet: true; glyph: "search"
            selected: field.visible && (field.activeFocus || !!bar.query)
            hint: d.t("查找设备","尋找裝置","Find a device")
            onClicked: {
                if (bar.searching && !bar.pinnedSearch && !field.text) bar.clear()
                else { bar.searching = true; field.forceActiveFocus(); field.selectAll() }
            }
        }
        ZButton {
            objectName: "refreshDeviceList"
            d: bar.d; small: true; quiet: true; glyph: "refresh"
            enabled: bar.canRefresh && !bar.refreshing
            hint: bar.refreshing ? d.t("正在刷新","正在重新整理","Refreshing")
                                 : d.t("刷新设备","重新整理裝置","Refresh devices")
            onClicked: bar.refresh()
        }
        ZButton {
            objectName: "toggleDeviceGrid"
            d: bar.d; small: true; quiet: true; glyph: d.pref.deviceGrid ? "list" : "grid"
            hint: d.pref.deviceGrid ? d.t("切换到列表视图","切換到列表檢視","List view")
                                    : d.t("切换到卡片视图","切換到卡片檢視","Card view")
            onClicked: d.session.setPreference("deviceGrid", !d.pref.deviceGrid)
        }
    }
    RowLayout {
        Layout.fillWidth: true
        visible: !!bar.groups && (bar.groups.filtered || bar.groups.book.names.length > 0)
        ZButton {
            d: bar.d; start: true; small: true; glyph: "group"; trailingGlyph: "down"
            selected: !!bar.groups?.filtered
            Layout.maximumWidth: Math.max(150, bar.width-76)
            text: bar.groups?.filterTitle || d.t("全部分组","全部群組","All groups")
            onClicked: bar.groups.manage()
        }
        ZButton {
            visible: !!bar.groups?.filtered; d: bar.d; small: true; quiet: true
            glyph: "close"; hint: d.t("清除分组筛选","清除群組篩選","Clear group filter")
            onClicked: bar.groups.resetFilter()
        }
        Item { Layout.fillWidth: true }
    }
    ZInput {
        id: field; objectName: "deviceSearch"; d: bar.d; glyph: "search"
        Layout.fillWidth: true
        visible: bar.pinnedSearch || bar.searching || !!text
        placeholderText: d.hostSide ? d.t("查找设备名称或标识片段","尋找裝置名稱或識別碼片段","Search by device name or visible ID")
                                    : d.t("按名称或设备 ID 查找","依名稱或裝置 ID 尋找","Search by name or device ID")
        onAccepted: if (!inputMethodComposing && bar.query) bar.accepted()
        Keys.onEscapePressed: event => {
            event.accepted = !inputMethodComposing && (!!text || bar.searching)
            if (event.accepted) bar.clear()
        }
        rightPadding: 36
        ZButton {
            objectName: "clearDeviceSearch"
            d: bar.d; small: true; quiet: true; glyph: "close"
            visible: !!field.text || (bar.searching && !bar.pinnedSearch)
            hint: d.t("清除搜索","清除搜尋","Clear search")
            anchors.right: parent.right; anchors.rightMargin: 4; anchors.verticalCenter: parent.verticalCenter
            width: 28; height: 27
            onClicked: { bar.clear(); if (field.visible) field.forceActiveFocus() }
        }
    }
}
