pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

ZSheet {
    id: trust
    signal editLimits(var device, var draft)
    property var choice: ({})
    property bool confirming: false
    property bool hasDraft: false
    property int draftScope: 0
    property int draftFlags: 0
    property bool draftAgent: false
    readonly property int baseScope: Number(choice.grants || 0) & d.personalRights
    readonly property int baseFlags: Number(choice.options || 0)
    readonly property bool baseAgent: !!choice.agentAllowed
    readonly property int rights: hasDraft ? draftScope : Number(choice.grants || 0)
    readonly property bool effectiveAgent: (hasDraft ? draftAgent : baseAgent) && (rights & 6) === 6
    readonly property bool dirty: !!choice.personal && hasDraft &&
                                  (draftScope !== baseScope || draftFlags !== baseFlags ||
                                   effectiveAgent !== baseAgent)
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
    function review(device: var, remove = false, draft = undefined) {
        if (!device.ticket || !d.session.canReview) return
        choice = device
        confirming = !!remove
        const pending = draft || ({})
        if (draft && device.personal) {
            hasDraft = true
            draftScope = pending.scope !== undefined ? pending.scope : (Number(device.grants || 0) & d.personalRights)
            draftFlags = pending.flags !== undefined ? pending.flags : Number(device.options || 0)
            draftAgent = pending.agent !== undefined ? !!pending.agent : !!device.agentAllowed
        } else {
            hasDraft = false
            draftScope = Number(device.grants || 0) & d.personalRights
            draftFlags = Number(device.options || 0)
            draftAgent = !!device.agentAllowed
        }
        open()
    }
    Connections {
        target: trust.d.session
        function onSettingsChanged() {
            if (!trust.visible || !trust.choice.ticket) return
            const list = trust.d.session.devices || []
            const stillPresent = list.some(item => item.ticket === trust.choice.ticket)
            if (!stillPresent) trust.close()
        }
    }
    preferredWidth: 524
    glyph: confirming ? "shield" : "devices"
    title: confirming ? d.t("撤销这台 Mac 的信任？","撤銷這部 Mac 的信任？","Revoke trust for this Mac?")
                      : d.t("受信任的设备","受信任的裝置","Trusted device")
    onOpened: cancel.forceActiveFocus()
    onClosed: { choice = ({}); confirming = false; hasDraft = false; draftScope = 0; draftFlags = 0; draftAgent = false }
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
            : d.t("仅授权这台 Mac。保存后会结束它的当前连接，重新连接后生效。","僅授權這部 Mac。儲存後會結束其目前連線，重新連線後生效。","Only for this Mac. Saving ends its current session and applies on reconnect.")
        on: trust.effectiveAgent
        onUpdateValue: value => {
            if (!enabled) return
            trust.hasDraft = true
            trust.draftAgent = value
        }
    }
    ZText {
        objectName: "trustDraftHint"
        d: trust.d; wrap: true; Layout.fillWidth: true
        visible: !trust.confirming && trust.dirty
        color: d.warning
        text: d.t("权限草稿尚未保存。点击「保存」会断开这台 Mac，重新连接后生效。",
                  "權限草稿尚未儲存。點按「儲存」會中斷這部 Mac，重新連線後生效。",
                  "Unsaved permission changes. Saving disconnects this Mac and takes effect on reconnect.")
    }
    ZText {
        d: trust.d; wrap: true; muted: true; Layout.fillWidth: true
        text: trust.confirming || !trust.rights
            ? d.t("这台 Mac 会立即断开。下次连接需要重新配对。",
                  "這部 Mac 會立即中斷連線。下次連線需要重新配對。",
                  "This Mac will disconnect immediately and must pair again to reconnect.")
            : trust.choice.personal
            ? (trust.rights & 4
                ? d.t("信任长期有效。可在高级限制中调整文件、高清融合和端口转发等权限。","信任長期有效。可在進階限制中調整檔案、高畫質融合和連接埠轉送等權限。","This Mac stays paired. Manage files, HD fusion and port forwarding in Advanced limits.")
                : d.t("该设备只能观看，不能操作或访问文件。","該裝置只能檢視，不能操作或存取檔案。","This Mac can only view the screen. Input and files are unavailable."))
            : d.t("本机待命且双方身份验证通过后，可免确认使用以上权限。Agent、端口、写回和移动到虚拟屏仍需本次授权。",
                  "本機待命且雙方身分驗證通過後，可免確認使用以上權限。Agent、連接埠、寫回和移至虛擬螢幕仍需本次授權。",
                  "While this PC is ready, both devices must verify their identities. Agent access, ports, write-back and moving windows to a virtual display require separate approval.")
    }
    actions: [
        ZButton {
            objectName: "trustConfirm"; d: trust.d; danger: true; visible: trust.confirming
            enabled: visible && d.session.canReview && !!trust.choice.ticket
            text: d.t("确认撤销","確認撤銷","Confirm revocation")
            onClicked: {
                const ticket = trust.choice.ticket
                trust.close()
                trust.d.session.revokeTrust(ticket)
            }
        },
        ZButton {
            objectName: "deviceLimits"; d: trust.d
            visible: !trust.confirming && !!trust.choice.personal && !!trust.rights
            enabled: visible && d.session.canReview
            text: d.t("高级限制","進階限制","Advanced limits")
            onClicked: {
                const item = trust.choice
                const draft = { scope: trust.draftScope, flags: trust.draftFlags, agent: trust.effectiveAgent }
                trust.close()
                trust.editLimits(item, draft)
            }
        },
        Item { Layout.fillWidth: true },
        ZButton {
            id: cancel
            objectName: "trustCancel"; d: trust.d
            text: trust.confirming || trust.dirty ? d.t("取消","取消","Cancel") : d.t("关闭","關閉","Close")
            onClicked: trust.close()
        },
        ZButton {
            objectName: "trustSave"; d: trust.d; primary: true
            visible: !trust.confirming && trust.dirty
            enabled: visible && d.session.canReview && !!trust.choice.ticket && !!(trust.rights & 3)
            text: d.t("保存","儲存","Save")
            onClicked: {
                if (trust.d.session.saveDevicePolicy(trust.choice.ticket, trust.draftScope, trust.draftFlags, trust.effectiveAgent))
                    trust.close()
            }
        },
        ZButton {
            objectName: "trustRevoke"; d: trust.d; danger: true; visible: !trust.confirming && !trust.dirty
            enabled: visible && d.session.canReview && !!trust.choice.ticket
            text: d.t("撤销信任","撤銷信任","Revoke trust")
            onClicked: {
                trust.confirming = true
                cancel.forceActiveFocus()
            }
        }
    ]
}
