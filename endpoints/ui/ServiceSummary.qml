pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

ColumnLayout {
    id: summary
    required property Design d
    required property var target
    required property var info
    readonly property var profile: target.serviceProfile || ({})
    readonly property string link: profile.link || ""
    readonly property string expiry: !info.persistentLogin && info.loginUntil
        ? Qt.formatDateTime(new Date(Number(info.loginUntil) * 1000), "yyyy-MM-dd hh:mm") : ""
    property bool expanded: false
    Layout.fillWidth: true
    spacing: 6
    onVisibleChanged: if (!visible) expanded = false
    RowLayout {
        Layout.fillWidth: true
        ZText {
            d: summary.d; muted: true; wrap: true; Layout.fillWidth: true; px: 12
            text: summary.info.persistentLogin
                ? d.t("已保持登录，可随时退出","已保持登入，可隨時登出","Signed in until you sign out")
                : summary.expiry ? d.t("保持登录至 ","保持登入至 ","Signed in until ") + summary.expiry
                : d.t("仅本次登录","僅此次登入","This sign-in only")
        }
        ZButton {
            d: summary.d; quiet: true; small: true; visible: !!summary.link
            objectName: "shareServer"
            text: summary.expanded ? d.t("收起","收合","Hide") : d.t("分享配置","分享設定","Share setup")
            onClicked: summary.expanded = !summary.expanded
        }
    }
    ZText {
        objectName: "relayReadiness"
        d: summary.d; px: 12; wrap: true; Layout.fillWidth: true
        readonly property string stateHint: summary.info.relayState || ""
        readonly property bool unavailable: stateHint === "missing" || stateHint === "empty"
        visible: summary.info.state === "online" && !!text && (unavailable || summary.expanded)
        color: unavailable ? d.warning : d.quiet
        text: {
            switch (stateHint) {
            case "empty": return d.t("服务在线，暂时没有可用的中继。直连失败时将无法接通。",
                                      "服務上線，暫時沒有可用的中繼。直連失敗時將無法接通。",
                                      "The server lists no relays right now. Only a direct connection can work.")
            case "missing": return d.t("所选中继暂不可用。请稍后重试，或在登录时选择「自动」并留空节点 ID。",
                                        "所選中繼暫不可用。請稍後重試，或在登入時選擇「自動」並留空節點 ID。",
                                        "The selected relay is unavailable. Try later or choose Automatic and leave the node ID blank.")
            case "direct": return d.t("已选择仅直连。外出前建议在另一网络上试连。","已選擇僅直連。外出前建議在其他網路試連。",
                                       "Direct only. Try connecting from a different network before leaving.")
            case "listed": return d.t("服务已列出中继，能否接通以实际连接为准。","服務已列出中繼，能否接通以實際連線為準。",
                                       "A relay is listed. Connect to check whether it works on this network.")
            default: return ""
            }
        }
    }
    ZText {
        objectName: "accountPairingHint"
        d: summary.d; muted: true; wrap: true; Layout.fillWidth: true; px: 12
        visible: summary.info.personalDevices === false
        text: d.t("当前服务需先配对新设备。升级服务并在两端重新登录后，同账号设备可直接连接。",
                  "目前服務需要先配對新裝置。升級服務並在兩端重新登入後，同帳號裝置即可直接連線。",
                  "This server requires pairing new devices. For direct access with the same account, update the server and sign in again on both devices.")
    }
    ZText {
        visible: summary.expanded; d: summary.d; wrap: true; muted: true; px: 12
        Layout.fillWidth: true
        text: d.t("配置只包含服务地址、签名公钥和选路。请通过可信渠道传递。","設定僅包含伺服器位址、簽章公鑰及路徑。請透過可信管道傳遞。","Includes the server address, public key and routing only. Use a trusted channel.")
    }
    RowLayout {
        Layout.fillWidth: true; visible: summary.expanded
        ZInput {
            id: config; d: summary.d; Layout.fillWidth: true; readOnly: true; code: true
            objectName: "publicServerLink"; text: summary.link
            Accessible.name: d.t("公开服务器配置","公開伺服器設定","Public server setup")
        }
        ZButton {
            d: summary.d; small: true; enabled: !!config.text
            glyph: "copy"; text: d.t("复制","複製","Copy")
            onClicked: { config.selectAll(); config.copy(); config.forceActiveFocus() }
        }
    }
}
