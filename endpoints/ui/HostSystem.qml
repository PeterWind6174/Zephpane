pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

Box {
    id: box
    readonly property Design ui: d
    readonly property var diagnostic: d.session.connectionCheck
    readonly property var report: diagnostic.report
    readonly property string fallback: diagnostic.running ? d.t("检查中…","檢查中…","Checking…")
        : report.checkedAt ? d.t("未能确认","未能確認","Unknown") : d.t("尚未检查","尚未檢查","Not checked")
    property bool launchFailed: false
    signal checkRequested()
    onVisibleChanged: if (!visible) launchFailed = false

    RowLayout {
        Layout.fillWidth: true
        PanelTitle { d: box.ui; glyph: "pc"; text: d.t("系统服务","系統服務","System services") }
        ZButton {
            d: box.ui; small: true; quiet: true; glyph: "pulse"
            objectName: "accessCheck"
            text: d.t("连接体检","連線檢查","Connection check")
            onClicked: box.checkRequested()
        }
    }
    ZText {
        d: box.ui; px: 12; muted: true; wrap: true; Layout.fillWidth: true
        text: box.diagnostic.running ? box.fallback
            : box.report.checkedAt ? d.t("上次体检","上次檢查","Last checked") + "  ·  " +
                  Qt.formatDateTime(box.report.checkedAt, "yyyy-MM-dd HH:mm:ss")
            : d.t("运行连接体检后，可在这里查看服务与防火墙状态。","執行連線檢查後，可在這裡查看服務與防火牆狀態。",
                  "Run a connection check to see service and firewall status here.")
    }
    component Entry: RowLayout {
        id: entry
        required property string label
        required property string status
        required property string action
        required property string tag
        required property bool attention
        signal open()
        Layout.fillWidth: true; spacing: 16
        ColumnLayout {
            spacing: 4; Layout.fillWidth: true; Layout.minimumWidth: 0
            ZText { d: box.ui; text: entry.label; strong: true; Layout.fillWidth: true }
            ZText {
                d: box.ui; objectName: entry.tag + "Result"
                text: entry.status; color: entry.attention ? d.warning : d.quiet
                px: 12; wrap: true; Layout.fillWidth: true
            }
        }
        ZButton {
            d: box.ui; small: true; objectName: entry.tag + "Open"
            text: entry.action; onClicked: entry.open()
        }
    }
    Entry {
        tag: "accessService"
        label: box.d.t("Windows 后台服务","Windows 背景服務","Windows service")
        status: box.d.serviceResult(box.report.service, box.fallback)
        attention: box.report.service === 1
        action: box.d.t("管理服务","管理服務","Manage services")
        onOpen: box.launchFailed = !box.d.session.showServices()
    }
    Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: box.d.line }
    Entry {
        tag: "accessFirewall"
        label: box.d.t("Windows 防火墙","Windows 防火牆","Windows Firewall")
        status: box.d.firewallResult(box.report.firewall, box.fallback)
        attention: box.report.firewall === false
        action: box.d.t("打开防火墙","開啟防火牆","Open firewall")
        onOpen: box.launchFailed = !Qt.openUrlExternally("windowsdefender://network")
    }
    ZText {
        d: box.ui; color: d.warning; Layout.fillWidth: true; wrap: true; visible: box.launchFailed
        text: d.t("未能打开系统窗口，请在 Windows 开始菜单中搜索对应设置。",
                  "未能開啟系統視窗，請在 Windows 開始功能表中搜尋對應設定。",
                  "Couldn’t open the system window. Search Windows Start for this setting.")
    }
}
