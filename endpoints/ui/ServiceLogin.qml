pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

ColumnLayout {
    id: login
    objectName: "serviceLogin"
    required property Design d
    required property var target
    property string mode: "direct"
    property bool extended: false
    spacing: 10
    Layout.fillWidth: true
    onVisibleChanged: if (!visible) password.text = ""

    function focusAddress() { origin.forceActiveFocus() }
    function clearFields() {
        origin.clear()
        pin.clear()
        username.clear()
        password.text = ""
        node.clear()
        mode = "direct"
        extended = false
    }
    function submit() {
        if (!visible || !signIn.enabled) return
        const nodeId = mode === "direct" ? "" : node.text
        if (d.hostSide)
            target.signIn(origin.text, pin.text, username.text, password.text, mode, nodeId)
        else
            target.signIn(origin.text, pin.text, username.text, password.text, mode, nodeId, extended)
        password.text = ""
    }
    ZText {
        d: login.d; wrap: true; muted: true; Layout.fillWidth: true
        text: d.hostSide
            ? d.t("请核对服务地址与实例签名公钥。Windows 按服务和账号加密保存设备密钥，密码不保存。",
                  "請核對服務位址與執行個體簽章公鑰。Windows 依服務與帳號加密儲存裝置金鑰，密碼不儲存。",
                  "Verify the address and signing key. Windows encrypts a separate device identity for each account. Your password is not saved.")
            : d.t("请向管理员核对服务地址和实例签名公钥。此账号的设备密钥将存入钥匙串，密码不保存。","請向管理員核對服務位址及執行個體簽章公鑰。帳號裝置金鑰會存入鑰匙圈，密碼不儲存。","Verify the address and signing key with your administrator. Keychain stores the device identity for this login. Your password is not saved.")
    }
    ZInput { id: origin; d: login.d; Layout.fillWidth: true; placeholderText: "https://server.example.org"; maximumLength: 240; objectName: "serverUrl" }
    ZInput { id: pin; objectName: "serverPin"; d: login.d; code: true; Layout.fillWidth: true; placeholderText: d.t("实例签名公钥  ·  Base64URL","執行個體簽章公鑰  ·  Base64URL","Signing public key  ·  Base64URL"); maximumLength: 96 }
    RowLayout {
        ZInput { id: username; objectName: "serverLogin"; d: login.d; Layout.fillWidth: true; maximumLength: 48; placeholderText: d.t("账号","帳號","Account") }
        ZInput { id: password; objectName: "serverSecret"; d: login.d; Layout.fillWidth: true; maximumLength: 256; placeholderText: d.t("密码","密碼","Password"); echoMode: TextInput.Password
            inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoPredictiveText
            onAccepted: login.submit() }
    }
    ZChoice {
        d: login.d; current: login.mode
        options: [["direct",d.t("仅直连","僅直連","Direct only")],["auto",d.t("自动","自動","Automatic")],["relay",d.t("强制中继","強制中繼","Relay only")]]
        onPicked: value => login.mode = value
    }
    ZInput { id: node; objectName: "serverNode"; d: login.d; visible: login.mode !== "direct"; Layout.fillWidth: true
        maximumLength: 32; placeholderText: d.t("自建节点 ID","自建節點 ID","Self-hosted node ID") }
    ZToggle {
        objectName: "serverRights"; visible: !login.d.hostSide
        d: login.d; Layout.fillWidth: true; on: login.extended
        text: d.t("请求扩展权限","要求額外權限","Request additional access")
        caption: d.t("默认仅申请办公四项。扩展包括 Agent、高清、传输、声音和端口，需在 Windows 逐项允许。临时协助禁用 Agent。","預設僅要求辦公四項。擴充包括 Agent、高清、傳輸、音訊和連接埠，須在 Windows 逐項允許。臨時協助停用 Agent。","Default access covers desktop, fusion, input and launch. Windows must approve each additional right for Agent, HD, data, audio and ports. Temporary assistance excludes Agent.")
        onUpdateValue: value => login.extended = value
    }
    ZButton {
        id: signIn; objectName: "serverSubmit"; d: login.d; primary: true; text: d.t("登录自建服务","登入自建服務","Sign in")
        enabled: !!origin.text.trim() && pin.text.trim().length === 43 && !!username.text.trim() && !!password.text && (login.mode !== "relay" || !!node.text.trim())
        onClicked: login.submit()
    }
}
