pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

ColumnLayout {
    id: account
    objectName: "assistanceRequest"
    signal requested()
    required property Design d
    readonly property var s: d.session
    readonly property var dataView: s.account || ({})
    readonly property bool online: dataView.state === "online"
    readonly property bool available: online && !dataView.submitting && !s.connected && !s.opening
    property bool badInvite: false
    property bool assistExtended: false
    property int assistRevision: 0
    function resetAssistScope() {
        badInvite = false
        assistExtended = false
        ++assistRevision
    }
    spacing: 11
    Layout.fillWidth: true
    onVisibleChanged: if (!visible) { hostId.clear(); code.clear() }
    readonly property string accountId: online ? dataView.device || "" : ""
    onAccountIdChanged: if (hostId && code) { hostId.clear(); code.clear(); resetAssistScope() }
    component DeviceButton: ZButton {
        required property string target
        property string pressedTarget: ""
        signal chosen()
        d: account.d
        onTargetChanged: pressedTarget = ""
        onEnabledChanged: if (!enabled) pressedTarget = ""
        onVisibleChanged: if (!visible) pressedTarget = ""
        onPressed: pressedTarget = target
        onCanceled: pressedTarget = ""
        onClicked: {
            const stillCurrent = visible && enabled && account.available && target && pressedTarget === target
            pressedTarget = ""
            if (stillCurrent) chosen()
        }
    }

    OneUseRequest {
        id: extraRequest
        d: account.d
        deviceName: hostId.text.trim()
        target: invitation.destination
        available: invitation.visible && invitation.ready
        onSend: limit => invitation.submit(false, limit)
    }
    // Read plain text on an explicit paste only. Do not request access,
    // keep the incoming invitation in a history, or pass it to a status label.
    TextInput {
        id: imported
        visible: false; maximumLength: 128; echoMode: TextInput.Password
        inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoPredictiveText
        Accessible.ignored: true
    }
    RowLayout {
        Layout.fillWidth: true
        visible: invitation.visible
        ZText {
            d: account.d; Layout.fillWidth: true; wrap: true; px: 12
            color: account.badInvite ? d.warning : d.quiet
            text: account.badInvite
                ? d.t("邀请无效。请复制对方的完整邀请，或分别填写两项。","邀請無效。請複製對方的完整邀請，或分別輸入兩項。",
                      "Invalid invitation. Copy the full invitation or enter both fields.")
                : d.t("收到完整邀请？粘贴后可直接填入两项。","收到完整邀請？貼上後可直接填入兩項。",
                      "Paste an invitation to fill both fields.")
        }
        DeviceButton {
            objectName: "pasteAssistInvite"
            target: account.accountId
            enabled: account.available && !!target
            text: d.t("粘贴邀请","貼上邀請","Paste invitation")
            glyph: "paste"; small: true
            onChosen: {
                imported.clear()
                imported.paste()
                const fields = /^Zephpane\s+ID\s+([A-Za-z0-9_-]{24})\s+CODE\s+([A-Za-z0-9_-]{16})$/.exec(imported.text.trim())
                imported.text = ""
                code.clear()
                account.resetAssistScope()
                if (!fields || fields[1] === account.accountId) {
                    account.badInvite = true
                    return
                }
                hostId.text = fields[1]
                code.text = fields[2]
            }
        }
    }
    RowLayout {
        id: invitation
        visible: account.online && !account.s.connected && !account.s.opening
        readonly property bool ready: account.available && !!account.dataView.device &&
                                      hostId.text.trim() !== account.dataView.device &&
                                      /^[A-Za-z0-9_-]{24}$/.test(hostId.text.trim()) &&
                                      /^[A-Za-z0-9_-]{16}$/.test(code.text.trim())
        // Cancel a held press on any edit without copying the code into a button.
        readonly property string destination: [account.dataView.device, account.dataView.extended,
                                               account.assistRevision, account.assistExtended].join("/")
        function submit(watch, limit = 0) {
            if (!ready) return
            const request = {op:"connect", host:hostId.text.trim(), code:code.text.trim(),
                             watch:watch, assistExtended:!watch && account.assistExtended, onceLimit:limit}
            code.text = ""
            account.s.accountCommand(request)
            if (account.s.opening || account.s.connected || account.dataView.submitting) account.requested()
        }
        ZInput {
            id: hostId; objectName: "assistHost"; d: account.d; Layout.fillWidth: true
            maximumLength: 36; placeholderText: d.t("主机 ID","主機 ID","Host ID")
            enabled: account.available
            onTextChanged: account.resetAssistScope()
        }
        ZInput {
            id: code; objectName: "assistCode"; d: account.d; Layout.fillWidth: true
            property bool revealed: false
            maximumLength: 36; echoMode: revealed ? TextInput.Normal : TextInput.Password; placeholderText: d.t("单次协助码","單次協助碼","One-use code")
            inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoPredictiveText
            enabled: account.available
            rightPadding: reveal.visible ? reveal.width + 6 : 10
            onTextChanged: {
                account.resetAssistScope()
                if (!text) revealed = false
            }
            onEnabledChanged: if (!enabled) text = ""
            onVisibleChanged: if (!visible) text = ""
            ZButton {
                id: reveal
                d: account.d; small: true; quiet: true
                objectName: "assistCodeReveal"
                anchors.right: parent.right; anchors.rightMargin: 3
                anchors.verticalCenter: parent.verticalCenter
                visible: !!code.text
                glyph: code.revealed ? "eyeOff" : "view"
                hint: code.revealed ? d.t("隐藏验证码","隱藏驗證碼","Hide code")
                                    : d.t("显示验证码","顯示驗證碼","Show code")
                onClicked: code.revealed = !code.revealed
            }
        }
        DeviceButton {
            objectName: "watchAssist"; target: "watch/" + invitation.destination
            text: d.t("仅观看","僅觀看","View only")
            hint: d.t("只请求画面，不申请控制或扩展权限。","只請求畫面，不申請控制或額外權限。","View the screen without requesting control or extra access.")
            enabled: invitation.ready
            onChosen: invitation.submit(true)
        }
        DeviceButton {
            objectName: "sendAssist"; primary: true; target: "control/" + invitation.destination
            text: d.t("申请控制","申請控制","Request control")
            enabled: invitation.ready
            onChosen: account.assistExtended || account.dataView.extended ? extraRequest.present(false) : invitation.submit(false)
        }
    }
    ZToggle {
        objectName: "assistExtended"; d: account.d; Layout.fillWidth: true
        visible: invitation.visible && !account.dataView.extended
        enabled: invitation.ready
        on: account.assistExtended
        text: d.t("本次申请扩展权限","本次申請額外權限","Request extra access this time")
        caption: d.t("仅在申请控制时生效。Windows 可逐项允许文件、剪贴板和声音等权限，断开后失效。",
                     "僅在申請控制時生效。Windows 可逐項允許檔案、剪貼簿和聲音等權限，中斷後失效。",
                     "Only when requesting control. Windows can approve files, clipboard and audio individually until disconnect.")
        onUpdateValue: value => account.assistExtended = value
    }
}
