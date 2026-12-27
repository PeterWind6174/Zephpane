pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ColumnLayout {
    id: strip
    objectName: "recentApplications"
    required property Design d
    required property string device
    property string deviceId: ""
    property var devices: []
    signal switchDevice(string deviceId)
    required property var entries
    property bool hasWorkspace: false
    signal chosen(string key)
    signal allApps()
    signal chooseWorkspace()
    readonly property int columns: width < 570 ? 3 : width < 665 ? 4 : 6
    visible: entries.length > 0 || hasWorkspace
    spacing: 10
    Layout.fillWidth: true
    Layout.topMargin: 9
    AppDevicePicker {
        id: picker; d: strip.d
        choices: strip.devices
        currentDevice: strip.deviceId
        onPicked: deviceId => strip.switchDevice(deviceId)
        onChoicesChanged: if (visible && choices.length < 2) close()
    }
    onVisibleChanged: if (!visible && picker?.visible) picker.close()
    RowLayout {
        spacing: 9; Layout.fillWidth: true
        ZText {
            d: strip.d; strong: true; px: d.headingSize
            text: strip.entries.length ? d.t("最近使用的应用","最近使用的應用程式","Recent apps")
                                       : d.t("继续工作","繼續工作","Resume work")
        }
        ZText {
            d: strip.d; muted: true; px: 12; visible: strip.devices.length < 2
            Layout.fillWidth: true; Layout.minimumWidth: 0
            text: strip.device
        }
        ZButton {
            objectName: "chooseRecentDevice"
            visible: strip.devices.length > 1; d: strip.d; small: true; quiet: true
            Layout.minimumWidth: 54; Layout.maximumWidth: 220
            text: strip.device; trailingGlyph: "down"
            hint: d.t("切换设备","切換裝置","Switch device") + " · " + strip.device
            onClicked: picker.open()
        }
        Item { visible: strip.devices.length > 1; Layout.fillWidth: true }
        ZButton {
            objectName: "recentWorkspaces"
            d: strip.d; visible: strip.hasWorkspace
            quiet: true; small: true; glyph: "group"
            text: strip.entries.length ? d.t("工作区","工作區","Workspaces")
                                       : d.t("选择工作区","選取工作區","Choose workspace")
            hint: d.t("选择工作区，连接并恢复应用","選擇工作區，連線並還原應用程式","Choose a workspace to connect and restore apps")
            onClicked: strip.chooseWorkspace()
        }
        ZButton {
            objectName: "allRecentApps"
            d: strip.d; quiet: true; small: true; glyph: "chevron"
            text: d.t("全部应用","所有應用程式","All apps")
            onClicked: strip.allApps()
        }
    }
    Grid {
        visible: strip.entries.length > 0
        columns: strip.columns; spacing: 12
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        Layout.preferredHeight: implicitHeight
        Repeater {
            model: strip.entries
            AppTile {
                required property var modelData
                required property int index
                objectName: "recentLauncher" + index
                width: Math.floor((strip.width + 12) / strip.columns) - 12
                height: strip.width > 1110 ? 122 : 109
                compact: true; d: strip.d
                title: modelData.title; artwork: modelData.icon || ""
                action: d.hostSide ? d.t("应用设置","應用程式設定","App settings")
                                   : d.t("打开","開啟","Open")
                subtitle: strip.device
                onLaunch: strip.chosen(modelData.key)
            }
        }
    }
}

