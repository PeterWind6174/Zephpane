pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

ColumnLayout {
    id: account
    required property Design d
    readonly property var s: d.session
    readonly property var dataView: s.account || ({})
    readonly property bool online: dataView.state === "online"
    property string mode: "direct"
    property bool extended: false
    property string confirmKey: ""
    spacing: 11
    Layout.fillWidth: true
    onVisibleChanged: if (!visible) { password.clear(); code.clear(); confirmKey = "" }

    function submit() {
        if (!s.busy && signIn.enabled) {
            s.signIn(origin.text, pin.text, username.text, password.text, mode, node.text, extended)
            password.clear()
        }
    }
    ColumnLayout {
        visible: !account.s.busy
        spacing: 10
        ZText {
            d: account.d; wrap: true; muted: true; Layout.fillWidth: true
            text: d.t("请向管理员核对服务地址和实例签名公钥。此账号的设备密钥将存入钥匙串，密码不保存。","請向管理員核對服務位址及執行個體簽章公鑰。帳號裝置金鑰會存入鑰匙圈，密碼不儲存。","Verify the address and signing key with your administrator. Keychain stores the device identity for this account. Your password is not saved.")
        }
        ZInput { id: origin; d: account.d; Layout.fillWidth: true; placeholderText: "https://server.example.org"; maximumLength: 240; objectName: "serverUrl" }
        ZInput { id: pin; d: account.d; code: true; Layout.fillWidth: true; placeholderText: d.t("实例签名公钥  ·  Base64URL","執行個體簽章公鑰  ·  Base64URL","Signing public key  ·  Base64URL"); maximumLength: 96 }
        RowLayout {
            ZInput { id: username; d: account.d; Layout.fillWidth: true; maximumLength: 48; placeholderText: d.t("账号","帳號","Account") }
            ZInput { id: password; d: account.d; Layout.fillWidth: true; maximumLength: 256; placeholderText: d.t("密码","密碼","Password"); echoMode: TextInput.Password
                inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoPredictiveText
                onAccepted: account.submit() }
        }
        ZChoice {
            d: account.d; current: account.mode
            options: [["direct",d.t("仅直连","僅直連","Direct only")],["auto",d.t("自动","自動","Automatic")],["relay",d.t("强制中继","強制中繼","Relay only")]]
            onPicked: value => account.mode = value
        }
        ZInput { id: node; d: account.d; visible: account.mode !== "direct"; Layout.fillWidth: true
            maximumLength: 32; placeholderText: d.t("自建节点 ID","自建節點 ID","Self-hosted node ID") }
        ZToggle {
            d: account.d; Layout.fillWidth: true; on: account.extended
            text: d.t("请求扩展权限","要求額外權限","Request additional access")
            caption: d.t("默认仅申请办公四项。扩展包括 Agent、高清、传输、声音和端口，需在 Windows 逐项允许。临时协助禁用 Agent。","預設僅要求辦公四項。擴充包括 Agent、高清、傳輸、音訊和連接埠，須在 Windows 逐項允許。臨時協助停用 Agent。","Default access covers desktop, fusion, input and launch. Windows must approve each additional right for Agent, HD, data, audio and ports. Temporary assistance excludes Agent.")
            onUpdateValue: value => account.extended = value
        }
        ZButton {
            id: signIn; d: account.d; primary: true; text: d.t("登录自建服务","登入自建服務","Sign in")
            enabled: !!origin.text.trim() && pin.text.trim().length === 43 && !!username.text.trim() && !!password.text && (account.mode !== "relay" || !!node.text.trim())
            onClicked: account.submit()
        }
    }
    ZText {
        d: account.d; visible: !!account.dataView.key; wrap: true; Layout.fillWidth: true; px: 12
        text: "Mac   ·   " + (account.dataView.key || ""); font.family: "Menlo"
    }
    Repeater {
        model: account.online ? account.dataView.devices || [] : []
        delegate: ColumnLayout {
            id: row
            required property var modelData
            readonly property bool pending: modelData.state === "pending"
            readonly property bool actionable: modelData.online && !modelData.paused && modelData.state === "active"
            visible: modelData.device !== account.dataView.device && modelData.state !== "revoked"
            Layout.fillWidth: true; spacing: 6
            RowLayout {
                ZText { d: account.d; Layout.fillWidth: true; strong: true; text: row.modelData.name }
                ZButton {
                    d: account.d; small: true; primary: row.actionable
                    text: row.pending ? d.t("核对身份","核對身分","Verify") : row.actionable ? d.t("连接","連線","Connect") : d.t("不可用","無法使用","Unavailable")
                    enabled: row.pending || row.actionable
                    onClicked: {
                        if (row.pending) account.confirmKey = row.modelData.public_key
                        else account.s.accountCommand({op:"connect",host:row.modelData.device})
                    }
                }
            }
            ZText { d: account.d; wrap: true; px: 11; font.family: "Menlo"; muted: true; Layout.fillWidth: true; text: row.modelData.public_key }
            RowLayout {
                visible: row.pending && account.confirmKey === row.modelData.public_key
                ZButton { d: account.d; text: d.t("取消","取消","Cancel"); onClicked: account.confirmKey = "" }
                ZButton { d: account.d; text: d.t("公钥一致，批准设备","公鑰一致，核准裝置","Keys match, approve"); onClicked: {
                    account.confirmKey = ""
                    account.s.accountCommand({op:"approve",device:row.modelData.device,key:row.modelData.public_key})
                } }
            }
        }
    }
    ZText { d: account.d; visible: account.online; strong: true; text: d.t("临时协助","臨時協助","Temporary assistance") }
    RowLayout {
        visible: account.online
        ZInput { id: hostId; d: account.d; Layout.fillWidth: true; maximumLength: 36; placeholderText: d.t("主机 ID","主機 ID","Host ID") }
        ZInput { id: code; d: account.d; Layout.fillWidth: true; maximumLength: 36; echoMode: TextInput.Password; placeholderText: d.t("单次协助码","單次協助碼","One-use code") }
        ZButton { d: account.d; text: d.t("协助","協助","Assist"); enabled: hostId.text.trim().length === 24 && code.text.trim().length === 16
            onClicked: { account.s.accountCommand({op:"connect",host:hostId.text.trim(),code:code.text.trim()}); code.clear() } }
    }
    ZButton { d: account.d; visible: account.s.busy; danger: true; text: d.stopTitle; onClicked: account.s.disconnectHost() }
}
