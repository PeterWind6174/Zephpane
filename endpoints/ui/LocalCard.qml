pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

Rectangle {
    id: card
    required property Design d
    readonly property var s: d.session
    readonly property bool host: d.hostSide
    readonly property var info: (host ? s.server.status : s.account) || ({})
    readonly property string address: (host ? (s.listeningAddress || s.local.address) : s.localAddress) || ""
    readonly property bool enabledAccess: remoteAccess.on
    property string status
    signal access()
    signal copied()
    objectName: "localCard"
    Layout.fillWidth: true
    implicitHeight: Math.max(168, body.implicitHeight + 36)
    radius: d.cardRadius; border.color: d.line; border.width: d.contrast ? 1 : 0
    gradient: Gradient {
        orientation: Gradient.Horizontal
        GradientStop { position: 0; color: card.d.dark ? "#202f47" : "#e9f2ff" }
        GradientStop { position: .68; color: card.d.dark ? "#1d3955" : "#d9eaff" }
        GradientStop { position: 1; color: card.d.dark ? "#194057" : "#d6f5f8" }
    }
    DeviceArt {
        id: illustration
        laptop: !card.host
        anchors.right: parent.right; anchors.rightMargin: parent.width * .04; anchors.verticalCenter: parent.verticalCenter
        width: Math.min(270, parent.width * .35); height: parent.height * .86
    }
    ColumnLayout {
        id: body
        x: card.width < 740 ? 22 : 29; anchors.verticalCenter: parent.verticalCenter
        width: card.width - illustration.width - x - 22; spacing: 6
        RowLayout {
            spacing: 9
            Glyph { name: "pc"; ink: card.d.accent; size: 16 }
            ZText { d: card.d; text: d.t("本机","本機","This device"); strong: true; color: d.accent }
            Rectangle { implicitHeight: 12; implicitWidth: 1; color: card.d.dim; opacity: .35 }
            ZText { d: card.d; text: card.host ? "Windows" : "macOS"; muted: true }
            Rectangle { implicitHeight: 12; implicitWidth: 1; color: card.d.dim; opacity: .35 }
            Rectangle { implicitWidth: 7; implicitHeight: 7; radius: 4; color: card.enabledAccess ? card.d.success : card.d.dim }
            ZText {
                d: card.d; Layout.fillWidth: true; px: 12
                text: card.enabledAccess ? card.status : d.t("接入已关闭","接入已關閉","Access off")
                color: card.enabledAccess ? d.success : d.quiet
            }
        }
        ZText {
            d: card.d; strong: true; px: 23; Layout.fillWidth: true
            text: (card.info.name && card.info.name !== "Mac" && card.info.name !== "Windows" ? card.info.name : "") ||
                  card.s.localName ||
                  (card.host ? d.t("我的 Windows 电脑","我的 Windows 電腦","My Windows PC") : d.t("我的 Mac","我的 Mac","My Mac"))
        }
        RowLayout {
            spacing: 6
            Glyph { name: "link"; ink: card.d.quiet; size: 14 }
            ZText {
                objectName: card.host ? "standbyAddress" : "localMacAddress"
                d: card.d; muted: true; text: card.address || d.t("暂无局域网地址","暫無區網位址","No LAN address")
            }
            ZButton {
                d: card.d; glyph: "copy"; quiet: true; small: true; visible: !!card.address
                hint: d.t("复制本机局域网地址","複製本機區網位址","Copy local address")
                onClicked: {
                    if (card.host) card.s.copyEndpoint(card.address)
                    else { d.shell.copyText(card.address); card.copied() }
                }
            }
        }
        RowLayout {
            spacing: 10
            RemoteAccessSwitch {
                id: remoteAccess; objectName: "allowRemoteSwitch"; d: card.d
            }
            Rectangle { implicitWidth: 1; implicitHeight: 14; color: card.d.dim; opacity: .35 }
            ZButton {
                objectName: card.host ? "accessPage" : "macAccessSettings"; d: card.d; glyph: "prefs"; small: true; quiet: true
                text: d.t("接入设置","接入設定","Access")
                onClicked: card.access()
            }
        }
    }
}
