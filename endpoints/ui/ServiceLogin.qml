pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

ColumnLayout {
    id: login
    objectName: "serviceLogin"
    required property Design d
    required property var target
    property string mode: "auto"
    property bool advanced: false
    property bool keep: false
    property bool saveAddress: true
    property bool automatic: false
    property bool retry: true
    property bool importing: false
    property bool invalid: false
    readonly property var saved: target.serviceProfile || ({})
    readonly property bool changedPin: saved.origin === origin.text.trim() && !!pin.text && saved.pin !== pin.text.trim()
    readonly property bool hasAddress: !!saved.origin
    property bool extended: false
    spacing: 10
    Layout.fillWidth: true
    onVisibleChanged: {
        if (!visible) password.text = ""
        else if (hasAddress && !origin.text && !pin.text) loadAddress()
    }
    Component.onCompleted: if (hasAddress) loadAddress()
    function loadAddress() {
        origin.text = saved.origin || ""
        pin.text = saved.pin || ""
        username.text = saved.login || ""
        mode = saved.mode || "auto"
        node.text = saved.node || ""
        retry = saved.retry !== false
        password.text = ""
    }
    function applyLink() {
        const cfg = target.importServer(linkInput.text)
        invalid = !cfg.origin
        if (invalid) return
        clearFields()
        origin.text = cfg.origin
        pin.text = cfg.pin
        mode = cfg.mode
        node.text = cfg.node
        username.forceActiveFocus()
    }

    function focusAddress() { origin.forceActiveFocus() }
    function clearFields() {
        origin.clear()
        pin.clear()
        username.clear()
        password.text = ""
        node.clear()
        linkInput.clear()
        mode = "auto"
        importing = invalid = extended = automatic = advanced = keep = false
        saveAddress = retry = true
    }
    function submit() {
        if (!visible || !signIn.enabled) return
        const nodeId = mode === "direct" ? "" : node.text
        const options = {remember: keep, saveProfile: saveAddress, retry: retry,
                         automatic: keep && automatic}
        if (d.hostSide)
            target.signIn(origin.text, pin.text, username.text, password.text, mode, nodeId, options)
        else
            target.signIn(origin.text, pin.text, username.text, password.text, mode, nodeId, extended, options)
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
    RowLayout {
        Layout.fillWidth: true
        ZButton {
            d: login.d; small: true; quiet: true; objectName: "importServer"
            text: login.importing ? d.t("收起","收合","Hide") : d.t("导入配置","匯入設定","Import setup")
            onClicked: {
                login.importing = !login.importing
                if (login.importing) linkInput.forceActiveFocus()
                else { linkInput.clear(); login.invalid = false }
            }
        }
        ZButton {
            d: login.d; small: true; quiet: true; visible: login.hasAddress
            text: d.t("清除配置","清除設定","Forget setup")
            onClicked: { login.target.forgetServer(); login.clearFields() }
        }
        Item { Layout.fillWidth: true }
        ZButton {
            d: login.d; small: true; visible: login.target.hasLogin
            objectName: "resumeLogin"
            text: d.t("恢复登录","恢復登入","Resume sign-in")
            onClicked: { login.target.resumeLogin(); password.clear() }
        }
    }
    RowLayout {
        visible: login.importing; Layout.fillWidth: true
        ZInput {
            id: linkInput; objectName: "serviceLink"; d: login.d
            maximumLength: 1025; Layout.fillWidth: true
            placeholderText: "zephpane://server?…"
            onAccepted: login.applyLink()
            onTextEdited: login.invalid = false
        }
        ZButton { d: login.d; text: d.t("填入","填入","Fill in"); onClicked: login.applyLink() }
    }
    ZText {
        visible: login.invalid || login.changedPin; Layout.fillWidth: true
        d: login.d; color: d.warning; wrap: true
        text: login.invalid
            ? d.t("请粘贴 Zephpane 导出的服务器配置。","請貼上 Zephpane 匯出的伺服器設定。","Paste a server link exported by Zephpane.")
            : d.t("该地址的签名公钥已变更。请与管理员核实，再清除旧配置。","此位址的簽章公鑰已變更。請向管理員核實，再清除舊設定。","The key for this server has changed. Verify it with your administrator before forgetting the old setup.")
    }
    ZInput { id: origin; d: login.d; Layout.fillWidth: true; placeholderText: "https://server.example.org"; maximumLength: 240; objectName: "serverUrl" }
    ZInput { id: pin; objectName: "serverPin"; d: login.d; code: true; Layout.fillWidth: true; placeholderText: d.t("实例签名公钥  ·  Base64URL","執行個體簽章公鑰  ·  Base64URL","Signing public key  ·  Base64URL"); maximumLength: 96 }
    RowLayout {
        ZInput { id: username; objectName: "serverLogin"; d: login.d; Layout.fillWidth: true; maximumLength: 48; placeholderText: d.t("账号","帳號","Account") }
        ZInput { id: password; objectName: "serverSecret"; d: login.d; Layout.fillWidth: true; maximumLength: 256; placeholderText: d.t("密码","密碼","Password"); echoMode: TextInput.Password
            inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoPredictiveText
            onAccepted: login.submit() }
    }
    RowLayout {
        Layout.fillWidth: true
        ZToggle {
            d: login.d; Layout.fillWidth: true; on: login.keep
            objectName: "rememberLogin"
            text: d.t("保持登录 30 天","保持登入 30 天","Stay signed in for 30 days")
            onUpdateValue: value => { login.keep = value; if (value) login.saveAddress = true; else login.automatic = false }
        }
        ZButton {
            d: login.d; quiet: true; small: true; objectName: "serviceAdvanced"
            text: login.advanced ? d.t("收起设置","收合設定","Less")
                 : login.mode === "auto" ? d.t("网络 · 自动","網路 · 自動","Network · Auto")
                 : login.mode === "relay" ? d.t("网络 · 中继","網路 · 中繼","Network · Relay")
                 : d.t("网络 · 直连","網路 · 直連","Network · Direct")
            onClicked: login.advanced = !login.advanced
        }
    }
    ZToggle {
        d: login.d; visible: login.keep && d.hostSide; Layout.fillWidth: true
        objectName: "automaticService"; on: login.automatic
        text: d.t("下次启动时自动待命","下次啟動時自動待命","Automatically go online at launch")
        caption: d.t("只有已授权的 Mac 可以直接控制。","只有已授權的 Mac 可以直接控制。","Only previously authorized Macs can control this PC directly.")
        onUpdateValue: value => login.automatic = value
    }
    ZChoice {
        visible: login.advanced
        d: login.d; current: login.mode
        options: [["direct",d.t("仅直连","僅直連","Direct only")],["auto",d.t("自动","自動","Automatic")],["relay",d.t("强制中继","強制中繼","Relay only")]]
        onPicked: value => login.mode = value
    }
    ZInput { id: node; objectName: "serverNode"; d: login.d; visible: login.mode === "relay" || (login.advanced && login.mode === "auto"); Layout.fillWidth: true
        maximumLength: 32; placeholderText: d.t("自建节点 ID","自建節點 ID","Self-hosted node ID") }
    ZToggle {
        d: login.d; visible: login.advanced && !login.keep; Layout.fillWidth: true
        on: login.saveAddress; text: d.t("记住已核验的服务器和账号","記住已核實的伺服器和帳號","Remember verified server and account")
        onUpdateValue: value => login.saveAddress = value
    }
    ZToggle {
        d: login.d; visible: login.advanced && login.keep; Layout.fillWidth: true
        objectName: "serviceRetry"; on: login.retry
        text: d.t("网络恢复后重新登录","網路恢復後重新登入","Sign back in after a network outage")
        onUpdateValue: value => login.retry = value
    }
    ZToggle {
        objectName: "serverRights"; visible: !login.d.hostSide
        d: login.d; Layout.fillWidth: true; on: login.extended
        text: d.t("请求扩展权限","要求額外權限","Request additional access")
        caption: d.t("默认仅申请办公四项。扩展包括 Agent、高清、传输、声音和端口，需在 Windows 逐项允许。临时协助禁用 Agent。","預設僅要求辦公四項。擴充包括 Agent、高清、傳輸、音訊和連接埠，須在 Windows 逐項允許。臨時協助停用 Agent。","Default access covers desktop, fusion, input and launch. Windows must approve each additional right for Agent, HD, data, audio and ports. Temporary assistance excludes Agent.")
        onUpdateValue: value => login.extended = value
    }
    ZButton {
        id: signIn; objectName: "serverSubmit"; d: login.d; primary: true; text: d.t("登录自建服务","登入自建服務","Sign in")
        enabled: !login.changedPin && !!origin.text.trim() && pin.text.trim().length === 43 && !!username.text.trim() && !!password.text && (login.mode !== "relay" || !!node.text.trim())
        onClicked: login.submit()
    }
}
