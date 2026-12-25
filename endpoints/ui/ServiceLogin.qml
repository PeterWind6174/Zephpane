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
    property bool keep: true
    property bool saveAddress: true
    property bool automatic: true
    property bool retry: true
    readonly property bool setupLink: origin.text.trim().startsWith("zephpane://")
    property bool editServer: false
    property bool imported: false
    readonly property bool savedServer: hasAddress && saved.origin === origin.text.trim() && saved.pin === pin.text.trim()
    readonly property bool collapsed: !editServer && !changedPin && (savedServer || imported)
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
        automatic = saved.automatic !== false
        editServer = imported = false
        password.text = ""
    }
    function applyLink(value: string) {
        const cfg = target.importServer(value)
        invalid = !cfg.origin
        if (invalid) return
        // A link supplies routing and verification data only. Do not turn
        // "Stay signed in" back on if someone already turned it off.
        username.clear()
        password.clear()
        editServer = false
        origin.text = cfg.origin
        pin.text = cfg.pin
        mode = cfg.mode
        node.text = cfg.node
        imported = true
        if (changedPin) pin.forceActiveFocus()
        else username.forceActiveFocus()
    }

    function focusAddress() {
        if (!collapsed) origin.forceActiveFocus()
        else if (username.text.length) password.forceActiveFocus()
        else username.forceActiveFocus()
    }
    function clearFields() {
        origin.clear()
        pin.clear()
        username.clear()
        password.text = ""
        node.clear()
        mode = "auto"
        invalid = extended = advanced = editServer = imported = false
        automatic = keep = saveAddress = retry = true
    }
    function readyToLogin(): bool {
        // The host grants one editing lease on demand. Merely viewing
        // Settings must not pause LAN access or open a second dialog.
        return !d.hostSide || target.active || d.session.openServer()
    }
    function submit() {
        if (!visible || !signIn.enabled || !readyToLogin()) return
        const nodeId = mode === "direct" ? "" : node.text
        const options = {remember: keep, saveProfile: saveAddress, retry: retry,
                         automatic: keep && automatic}
        if (d.hostSide)
            target.signIn(origin.text.trim(), pin.text.trim(), username.text.trim(), password.text, mode, nodeId.trim(), options)
        else
            target.signIn(origin.text.trim(), pin.text.trim(), username.text.trim(), password.text, mode, nodeId.trim(), extended, options)
        password.text = ""
    }
    ZText {
        d: login.d; wrap: true; muted: true; Layout.fillWidth: true
        visible: !login.collapsed
        text: d.t("在已登录的设备上点「分享配置」，把链接粘贴到下方。也可以手动填写地址。",
                  "在已登入的裝置上按「分享設定」，將連結貼到下方。也可以手動填寫位址。",
                  "Choose Share setup on a signed-in device and paste its link here, or enter the address manually.")
    }
    RowLayout {
        visible: login.collapsed || login.hasAddress || login.target.hasLogin
        Layout.fillWidth: true
        ZText {
            objectName: "currentServer"; visible: login.collapsed
            d: login.d; strong: true; wrap: true; Layout.fillWidth: true
            text: origin.text
        }
        ZButton {
            d: login.d; small: true; quiet: true; visible: login.collapsed
            objectName: "editServer"
            text: d.t("更改","更改","Change")
            onClicked: { login.editServer = true; origin.forceActiveFocus(); origin.selectAll() }
        }
        ZButton {
            d: login.d; small: true; quiet: true; visible: login.hasAddress && !login.collapsed
            text: d.t("清除配置","清除設定","Forget setup")
            onClicked: { login.target.forgetServer(); login.clearFields() }
        }
        Item { Layout.fillWidth: true; visible: !login.collapsed }
        ZButton {
            d: login.d; small: true; visible: login.target.hasLogin
            objectName: "resumeLogin"
            text: d.t("恢复登录","恢復登入","Resume sign-in")
            onClicked: { if (login.readyToLogin()) login.target.resumeLogin(); password.clear() }
        }
    }
    ZText {
        visible: login.invalid || login.changedPin; Layout.fillWidth: true
        d: login.d; color: d.warning; wrap: true
        text: login.invalid
            ? d.t("请粘贴 Zephpane 导出的服务器配置。","請貼上 Zephpane 匯出的伺服器設定。","Paste a server link exported by Zephpane.")
            : d.t("该地址的签名公钥已变更。请与管理员核实，再清除旧配置。","此位址的簽章公鑰已變更。請向管理員核實，再清除舊設定。","The key for this server has changed. Verify it with your administrator before forgetting the old setup.")
    }
    ZInput {
        id: origin; d: login.d; Layout.fillWidth: true; objectName: "serverUrl"
        visible: !login.collapsed
        placeholderText: d.t("粘贴配置链接或输入服务器地址","貼上設定連結或輸入伺服器位址","Paste setup link or enter server address")
        maximumLength: 1025
        onTextEdited: {
            login.imported = login.invalid = false
            password.clear()
            // Edits start a fresh configuration. Do not carry a server key
            // or a typed password to a different destination.
            pin.clear()
            node.clear()
            if (login.setupLink) login.applyLink(text)
        }
        onAccepted: {
            if (text.trim().startsWith("zephpane://")) login.applyLink(text)
            else if (pin.visible) pin.forceActiveFocus()
        }
    }
    ZInput {
        id: pin; objectName: "serverPin"; d: login.d; code: true; Layout.fillWidth: true
        visible: !login.collapsed && !!origin.text.trim() && !login.setupLink
        placeholderText: d.t("服务器公钥","伺服器公鑰","Server public key"); maximumLength: 96
        onTextEdited: { login.imported = false; password.clear() }
        onAccepted: username.forceActiveFocus()
    }
    RowLayout {
        ZInput { id: username; objectName: "serverLogin"; d: login.d; Layout.fillWidth: true; maximumLength: 48; onAccepted: password.forceActiveFocus(); placeholderText: d.t("账号","帳號","Account") }
        ZInput { id: password; objectName: "serverSecret"; d: login.d; Layout.fillWidth: true; maximumLength: 256; placeholderText: d.t("密码","密碼","Password"); echoMode: TextInput.Password
            inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoPredictiveText
            onAccepted: login.submit() }
    }
    RowLayout {
        Layout.fillWidth: true
        ZToggle {
            d: login.d; Layout.fillWidth: true; on: login.keep
            objectName: "rememberLogin"
            text: d.t("在此设备上保持登录","在此裝置上保持登入","Stay signed in on this device")
            onUpdateValue: value => { login.keep = login.automatic = value; if (value) login.saveAddress = true }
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
        d: login.d; visible: login.advanced && login.keep && d.hostSide; Layout.fillWidth: true
        objectName: "automaticService"; on: login.automatic
        text: d.t("下次启动时自动待命","下次啟動時自動待命","Automatically go online at launch")
        caption: d.t("启动后自动登录并等待连接。可在设置中要求每次确认。","啟動後自動登入並等候連線。可在設定中要求每次確認。","Sign in and wait for connections at startup. You can require approval in Settings.")
        onUpdateValue: value => login.automatic = value
    }
    ZChoice {
        visible: login.advanced
        d: login.d; current: login.mode
        options: [["direct",d.t("仅直连","僅直連","Direct only")],["auto",d.t("自动","自動","Automatic")],["relay",d.t("强制中继","強制中繼","Relay only")]]
        onPicked: value => login.mode = value
    }
    ZInput { id: node; objectName: "serverNode"; d: login.d; visible: login.mode === "relay" || (login.advanced && login.mode === "auto"); Layout.fillWidth: true
        maximumLength: 32
        placeholderText: login.mode === "relay"
            ? d.t("中继节点 ID（必填）","中繼節點 ID（必填）","Relay node ID (required)")
            : d.t("中继节点 ID（留空自动选择）","中繼節點 ID（留空自動選擇）","Relay node ID (blank for automatic)")
    }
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
        objectName: "serverRights"; visible: login.advanced && !login.d.hostSide
        d: login.d; Layout.fillWidth: true; on: login.extended
        text: d.t("请求扩展权限","要求額外權限","Request additional access")
        caption: d.t("仅用于临时协助和旧版服务。由 Windows 选择本次授予的额外权限。","僅用於臨時協助和舊版服務。由 Windows 選擇本次授予的額外權限。","For temporary assistance and older servers. The PC chooses any extra permissions for this session.")
        onUpdateValue: value => login.extended = value
    }
    ZButton {
        id: signIn; objectName: "serverSubmit"; d: login.d; primary: true; text: d.t("登录自建服务","登入自建服務","Sign in")
        enabled: !login.setupLink && !login.invalid && !login.changedPin && !!origin.text.trim() && origin.text.trim().length <= 240 && pin.text.trim().length === 43 && !!username.text.trim() && !!password.text && (login.mode !== "relay" || !!node.text.trim())
        onClicked: login.submit()
    }
}
