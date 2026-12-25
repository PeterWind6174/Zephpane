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
    readonly property string query: field.text.trim()
    signal picked(string key)
    signal refresh()
    signal accepted()
    Layout.fillWidth: true
    spacing: 9

    function clear() {
        field.clear()
        searching = false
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
