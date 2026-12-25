pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

ZButton {
    id: help
    required property string identity
    required property string deviceName
    property double lastSeen: 0
    property bool paused: false
    property bool needsPairing: false
    property bool localOnly: false
    property string openedFor: ""
    signal check()
    signal configure()
    signal refresh()
    readonly property bool current: visible && enabled && !!identity && identity === openedFor
    onCurrentChanged: if (!current && helpSheet?.visible) helpSheet.close()
    small: true; glyph: "info"
    text: paused || needsPairing ? d.t("接入帮助","連入說明","Access help")
                               : d.t("离线帮助","離線說明","Offline help")
    onClicked: {
        openedFor = identity
        if (current) helpSheet.open()
    }
    ZSheet {
        id: helpSheet
        objectName: help.objectName + "Sheet"
        d: help.d; glyph: "off"
        title: help.paused ? d.t("已暂停接入","已暫停接入","Access paused")
            : help.needsPairing ? d.t("局域网尚未配对","尚未配對區域網路","LAN pairing required")
            : d.t("设备当前离线","裝置目前離線","Device offline")
        RowLayout {
            DeviceArt { Layout.preferredWidth: 54; Layout.preferredHeight: 38 }
            ColumnLayout {
                spacing: 3; Layout.fillWidth: true
                ZText { d: help.d; text: help.deviceName; strong: true; Layout.fillWidth: true }
                ZText {
                    d: help.d; visible: help.lastSeen > 0; muted: true; px: 12
                    text: d.t("上次在线 %1","上次上線 %1","Last online %1").arg(
                        Qt.formatDateTime(new Date(help.lastSeen), "yyyy/MM/dd hh:mm"))
                }
            }
        }
        ZText {
            d: help.d; Layout.fillWidth: true; wrap: true; muted: true
            text: help.paused
                ? d.t("请在 Windows 恢复接入，再刷新设备列表。","請在 Windows 恢復接入，再重新整理裝置清單。","Resume access on Windows, then refresh the device list.")
                : help.needsPairing
                ? d.t("当前选择了仅局域网连接。换成「自动」即可通过账号连接，也可在同一网络中添加设备。",
                      "目前僅使用區域網路。改為「自動」即可透過帳號連線，也可在同一網路中加入裝置。",
                      "This device is set to LAN only. Choose Automatic to use your account, or pair it on the same network.")
                : help.localOnly
                ? d.t("请确认两台电脑在同一网络，Windows 已开机并开启「允许本机被控」。",
                      "請確認兩台電腦在同一網路，Windows 已開機並開啟「允許本機被控」。",
                      "Make sure both computers are on the same network, Windows is awake and remote access is on.")
                : d.t("请确认 Windows 已开机、可以联网，并已开启「允许本机被控」。",
                      "請確認 Windows 已開機、已連上網路，並已開啟「允許本機被控」。",
                      "Make sure Windows is awake, online and allowing remote access.")
        }
        ZButton {
            d: help.d; glyph: "pulse"; start: true; quiet: true; trailingGlyph: "chevron"
            objectName: help.objectName + "Check"
            text: d.t("连接体检","連線檢查","Connection check")
            Layout.fillWidth: true
            onClicked: if (help.current) { helpSheet.close(); help.check() }
        }
        actions: [
            Item { Layout.fillWidth: true },
            ZButton { d: help.d; text: d.t("关闭","關閉","Close"); onClicked: helpSheet.close() },
            ZButton {
                d: help.d; primary: true
                text: help.needsPairing ? d.t("连接设置","連線設定","Connection settings")
                                        : d.t("刷新设备","重新整理裝置","Refresh devices")
                onClicked: if (help.current) {
                    helpSheet.close()
                    if (help.needsPairing) help.configure()
                    else help.refresh()
                }
            }
        ]
    }
}
