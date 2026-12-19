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
