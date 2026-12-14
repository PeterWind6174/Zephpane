pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Popup {
    id: trust
    required property Design d
    property var choice: ({})
    property bool confirming: false
    readonly property int rights: Number(choice.grants || 0)
    readonly property string permissions: {
        const list = []
        if (rights & 1) list.push(d.t("整个桌面","整個桌面","Desktop"))
        if (rights & 2) list.push(d.t("窗口融合","視窗融合","Fusion"))
        if (rights & 4) list.push(d.t("键鼠","鍵鼠","Keyboard and mouse"))
        if (rights & 8) list.push(d.t("启动应用","啟動應用程式","Launch apps"))
        if (rights & 32768) list.push(d.t("声音","聲音","Audio"))
        if (rights & 512) list.push(d.t("剪贴板文字","剪貼簿文字","Clipboard text"))
        if (rights & 1024) list.push(d.t("剪贴板图片","剪貼簿圖片","Clipboard images"))
        if (rights & 2048) list.push(d.t("剪贴板文件","剪貼簿檔案","Clipboard files"))
        if (rights & 4096) list.push(d.t("读取交换目录","讀取交換目錄","Read Exchange"))
        if (rights & 8192) list.push(d.t("新建交换文件","新增交換檔案","Add to Exchange"))
        return list.join("  ·  ")
    }
    function review(device: var) {
        if (!device.ticket || !d.session.canReview) return
        choice = device
        confirming = false
        open()
    }
    anchors.centerIn: Overlay.overlay
    width: 448; padding: 23; modal: true; focus: true
    onOpened: cancel.forceActiveFocus()
    onClosed: { choice = ({}); confirming = false }
    background: Rectangle { radius: 15; color: trust.d.panel; border.color: trust.d.line }
    contentItem: ColumnLayout {
        spacing: 15
        PanelTitle {
            d: trust.d; glyph: "devices"
            text: trust.confirming ? d.t("撤销这台 Mac 的信任？","撤銷這部 Mac 的信任？","Revoke trust for this Mac?")
                                   : d.t("受信任的设备","受信任的裝置","Trusted device")
        }
        ZText { d: trust.d; strong: true; text: (trust.choice.account ? d.t("自建账号","自建帳號","Self-hosted") : d.t("局域网","區域網路","LAN")) + "  ·  " + (trust.choice.name || ""); Layout.fillWidth: true; wrap: true }
        ZText {
            d: trust.d; visible: !trust.confirming; wrap: true; Layout.fillWidth: true
            text: trust.rights ? trust.permissions : d.t("信任已过期","信任已到期","Trust expired")
            color: trust.rights ? d.accent : d.warning
        }
        ZText {
            d: trust.d; wrap: true; muted: true; Layout.fillWidth: true
            text: trust.confirming || !trust.rights
                ? d.t("这台 Mac 使用该授权的连接会立即断开。再次连接前，需在两端重新核对代码。",
                      "這部 Mac 使用該授權的連線會立即中斷。再次連線前，需在兩端重新核對代碼。",
                      "Any session using this grant ends immediately. Verify both codes again to reconnect.")
                : d.t("本机待命且双方身份验证通过后，可免确认使用以上权限。Agent、端口、写回和移动到虚拟屏仍需本次授权。",
                      "本機待命且雙方身分驗證通過後，可免確認使用以上權限。Agent、連接埠、寫回和移至虛擬螢幕仍需本次授權。",
                      "While this PC is ready, both devices must verify their identities. Agent access, ports, write-back and moving windows to a virtual display require separate approval.")
        }
        RowLayout {
            Layout.fillWidth: true; spacing: 9
            ZButton {
                objectName: "trustConfirm"; d: trust.d; danger: true; visible: trust.confirming
                enabled: visible && d.session.canReview && !!trust.choice.ticket
                text: d.t("确认撤销","確認撤銷","Confirm revocation")
                onClicked: {
                    const ticket = trust.choice.ticket
                    trust.close()
                    trust.d.session.revokeTrust(ticket)
                }
            }
            Item { Layout.fillWidth: true }
            ZButton {
                id: cancel
                objectName: "trustCancel"; d: trust.d
                text: trust.confirming ? d.t("取消","取消","Cancel") : d.t("关闭","關閉","Close")
                onClicked: trust.close()
            }
            ZButton {
                objectName: "trustRevoke"; d: trust.d; danger: true; visible: !trust.confirming
                enabled: visible && d.session.canReview && !!trust.choice.ticket
                text: d.t("撤销信任","撤銷信任","Revoke trust")
                onClicked: {
                    trust.confirming = true
                    cancel.forceActiveFocus()
                }
            }
        }
    }
}
