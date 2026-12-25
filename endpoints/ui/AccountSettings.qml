pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

ColumnLayout {
    id: account
    required property Design d
    readonly property var s: d.session
    readonly property var target: d.hostSide ? s.server : s
    readonly property var info: (d.hostSide ? target.status : s.account) || ({})
    readonly property string phase: info.state || ""
    readonly property bool online: phase === "online"
    readonly property bool parked: !d.hostSide && phase === "parked"
    readonly property bool canEdit: d.hostSide ? !phase && (!s.busy || s.idleStandby) : !s.busy && !d.accountProgress
    readonly property string loginName: info.login || (target.serviceProfile || {}).login || ""
    signal devices()
    signal assist()
    spacing: 16; Layout.fillWidth: true
    Box {
        d: account.d
        PanelTitle {
            d: account.d; glyph: "user"
            text: d.t("服务账号","服務帳號","Service account")
            ZButton {
                objectName: "accountSignOut"; d: account.d; danger: true; small: true
                visible: account.online || account.phase === "offline"
                enabled: d.hostSide ? !account.target.waiting && !account.info.incomingKey : !account.s.connected && !account.s.opening
                text: d.t("退出账号","登出帳號","Sign out")
                onClicked: account.target.signOut()
            }
        }
        ZChoice {
            objectName: "accountProvider"; d: account.d; current: "self"; spread: true; Layout.fillWidth: true
            options: [["official", d.t("官方服务","官方服務","Official service")], ["self", d.t("自建服务","自建服務","Self-hosted")]]
            onPicked: value => { if (value === "official") d.unavailable(d.t("官方服务登录","官方服務登入","Official sign-in")) }
        }
        ZText {
            d: account.d; wrap: true; Layout.fillWidth: true; strong: account.online; px: 14
            visible: !!text
            text: d.accountProgress ? (d.notice || d.accountProgress)
                : account.online ? (account.loginName ? account.loginName + "   ·   " : "") + d.t("账号在线","帳號上線","Signed in")
                : account.parked ? (account.loginName ? account.loginName + "   ·   " : "") +
                    d.t("已保持登录。局域网连接结束后刷新账号设备。","已保持登入。區網連線結束後重新整理帳號裝置。","Still signed in. Account devices refresh after the LAN session.")
                : account.phase === "offline" ? d.t("正在重新连接账号服务，已配对的局域网设备仍可用。","正在重新連線，區網配對仍可用。","Reconnecting. LAN pairings remain available.")
                : account.phase === "pending" ? d.t("请在已登录的设备上核对下面的公钥，并批准此设备。","請在已登入的裝置上核對公鑰並核准。","Verify the key and approve this device from a trusted device.")
                : account.phase ? d.t("正在核对账号和设备…","正在核對帳號與裝置…","Verifying account and device…")
                : !account.canEdit ? d.t("请在当前连接结束后登录。","請在目前連線結束後登入。","Finish the current connection to sign in.") : ""
        }
        ZText {
            objectName: "accountHistoryHint"; d: account.d; wrap: true; muted: true; px: 12; Layout.fillWidth: true
            visible: !d.hostSide && !d.pref.rememberDevices && (!account.s.busy || account.online)
            text: d.t("本机已关闭设备记录，连接时需要双方确认。可在「权限管理」中开启记录。","本機已關閉裝置記錄，連線時需要雙方確認。","Device history is off. Both sides must confirm each connection.")
        }
        ServiceLogin { d: account.d; target: account.target; visible: account.canEdit }
        ServiceSummary { d: account.d; target: account.target; info: account.info; visible: account.online }
        ZText {
            d: account.d; visible: !d.hostSide && !account.s.connected && !account.online && !d.accountProgress && !!text
            wrap: true; muted: true; Layout.fillWidth: true; text: d.notice
        }
        AssistanceValue {
            objectName: "joiningDeviceKey"; d: account.d; px: 13
            text: account.phase === "pending" ? account.info.key || "" : ""
            visible: !!text
            label: d.t("本机公钥","本機公鑰","This device’s public key")
            copyHint: d.t("复制本机公钥","複製本機公鑰","Copy this public key")
        }
        ZButton {
            d: account.d; small: true
            visible: !!account.phase && !account.parked && !account.online && account.phase !== "offline" && !(d.hostSide ? account.info.incomingKey : account.s.connected)
            text: d.t("取消","取消","Cancel")
            onClicked: d.hostSide ? account.target.cancel() : account.s.disconnectHost()
        }
    }
    Box {
        d: account.d
        PanelTitle {
            d: account.d; glyph: "devices"; text: d.t("同账号设备","同帳號裝置","Devices on this account")
            ZButton {
                objectName: "openAccountRoster"; d: account.d; small: true; glyph: "shield"
                visible: account.online; primary: authorizations.pendingCount > 0
                text: authorizations.pendingCount > 0 ?
                    d.t("核对新设备","核對新裝置","Review devices") + " (" + authorizations.pendingCount + ")" :
                    d.t("设备授权","裝置授權","Device access")
                onClicked: authorizations.open()
            }
        }
        ZText {
            d: account.d; muted: true; wrap: true; Layout.fillWidth: true
            text: d.t("登录同一服务和账号后，设备会自动出现在「我的设备」。临时帮别人操作，请使用「远程协助」。",
                      "登入同一服務與帳號後，裝置會自動出現在「我的裝置」。臨時協助請用「遠端協助」。",
                      "Devices on this account appear in My devices. For a one-time session, use Remote assistance.")
        }
        RowLayout {
            ZButton { d: account.d; text: d.t("我的设备","我的裝置","My devices"); onClicked: account.devices() }
            ZButton { d: account.d; text: d.pages[6].label; onClicked: account.assist() }
        }
    }
    AccountRoster { id: authorizations; d: account.d; info: account.info }
    onVisibleChanged: if (!visible) authorizations.close()
}
