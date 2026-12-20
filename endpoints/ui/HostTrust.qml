pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Popup {
    id: trust
    required property Design d
    signal editLimits(var device)
    property var choice: ({})
    property bool confirming: false
    readonly property int rights: Number(choice.grants || 0)
    readonly property string permissions: {
        const list = []
        if (rights & 1) list.push(d.t("整个桌面","整個桌面","Desktop"))
        if (rights & 2) list.push(d.t("窗口融合","視窗融合","Fusion"))
        if (rights & 4) list.push(d.t("键鼠","鍵鼠","Keyboard and mouse"))
        if (rights & 8) list.push(d.t("启动应用","啟動應用程式","Launch apps"))
        const extras = d.savedExtras(rights)
        if (extras) list.push(extras)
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
        ZToggle {
            objectName: "allowDeviceAgent"
            d: trust.d; Layout.fillWidth: true
            readonly property bool restricted: !on && (trust.rights & 6) !== 6
            visible: !trust.confirming && !!trust.choice.personal && !!trust.rights
            enabled: visible && d.session.canReview && !restricted
            text: d.t("允许 AI Agent 控制此电脑","允許 AI Agent 控制這部電腦","Allow AI Agent control of this PC")
            caption: restricted
                ? d.t("请先在「高级限制」中允许窗口融合和键盘鼠标操作。",
                      "請先在「進階限制」中允許視窗融合和鍵盤滑鼠操作。",
                      "First allow window fusion and keyboard and mouse input in Advanced limits.")
                : d.t("仅授权这台 Mac。更改会结束它的当前连接，重新连接后生效。","僅授權這部 Mac。變更會結束其目前連線，重新連線後生效。","Only for this Mac. A change ends its current session and applies on reconnect.")
            on: !!trust.choice.agentAllowed
            onUpdateValue: value => {
                if (!enabled) return
                const ticket = trust.choice.ticket
                trust.close()
                trust.d.session.grantAgent(ticket, value)
            }
        }
        ZText {
            d: trust.d; wrap: true; muted: true; Layout.fillWidth: true
            text: trust.confirming || !trust.rights
                ? d.t("这台 Mac 使用该授权的连接会立即断开。再次连接前，需在两端重新核对代码。",
                      "這部 Mac 使用該授權的連線會立即中斷。再次連線前，需在兩端重新核對代碼。",
                      "Any session using this grant ends immediately. Verify both codes again to reconnect.")
                : trust.choice.personal
                ? (trust.rights & 4
                    ? d.t("信任长期有效。可在高级限制中调整文件、高清融合和端口转发等权限。","信任長期有效。可在進階限制中調整檔案、高畫質融合和連接埠轉送等權限。","This Mac stays paired. Manage files, HD fusion and port forwarding in Advanced limits.")
                    : d.t("该设备只能观看，不能操作或访问文件。","該裝置只能檢視，不能操作或存取檔案。","This Mac can only view the screen. Input and files are unavailable."))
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
            ZButton {
                objectName: "deviceLimits"; d: trust.d
                visible: !trust.confirming && !!trust.choice.personal && !!trust.rights
                enabled: visible && d.session.canReview
                text: d.t("高级限制","進階限制","Advanced limits")
                onClicked: {
                    const item = trust.choice
                    trust.close()
                    trust.editLimits(item)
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
