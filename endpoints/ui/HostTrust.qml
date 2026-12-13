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
        return list.join("  ·  ")
    }
    function review(device: var) {
        if (!device.ticket || d.session.busy) return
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
        ZText { d: trust.d; strong: true; text: trust.choice.name || ""; Layout.fillWidth: true; wrap: true }
        ZText {
            d: trust.d; visible: !trust.confirming; wrap: true; Layout.fillWidth: true
            text: trust.rights ? trust.permissions : d.t("信任已过期","信任已到期","Trust expired")
            color: trust.rights ? d.accent : d.warning
        }
        ZText {
            d: trust.d; wrap: true; muted: true; Layout.fillWidth: true
            text: trust.confirming || !trust.rights
                ? d.t("下次连接时，两台设备需要重新核对代码。","下次連線時，兩部裝置需重新核對代碼。","Both devices must verify their codes on the next connection.")
                : d.t("只有这台电脑在等待连接，且双方身份验证通过时，才可免确认。文件、剪贴板、声音和 Agent 仍需单独授权。",
                      "這部電腦須在等候連線且雙方身分驗證通過時，才可免確認。檔案、剪貼簿、聲音和 Agent 仍須另外授權。",
                      "Quick connect works only while this PC is waiting and both identities match. Files, clipboard, audio and agent access require separate approval.")
        }
        RowLayout {
            Layout.fillWidth: true; spacing: 9
            ZButton {
                objectName: "trustConfirm"; d: trust.d; danger: true; visible: trust.confirming
                enabled: visible && !d.session.busy && !!trust.choice.ticket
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
                enabled: visible && !d.session.busy && !!trust.choice.ticket
                text: d.t("撤销信任","撤銷信任","Revoke trust")
                onClicked: {
                    trust.confirming = true
                    cancel.forceActiveFocus()
                }
            }
        }
    }
}
