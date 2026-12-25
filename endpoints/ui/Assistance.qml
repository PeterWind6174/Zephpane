pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

PageFlow {
    id: page
    objectName: "assistancePage"
    readonly property var s: d.session
    readonly property var service: d.hostSide ? s.server : s
    readonly property var info: (d.hostSide ? service.status : service.account) || ({})
    readonly property bool online: info.state === "online"
    readonly property bool inSession: !d.hostSide && (s.connected || s.opening)
    readonly property bool ready: d.hostSide && online && !!s.local.standby && !service.waiting && !info.incomingKey && !service.reviewing
    signal accountSettings()
    signal accessSettings()
    signal devices()
    Box {
        d: page.d; gap: 15
        PanelTitle { d: page.d; glyph: "pc"; text: d.t("本设备","本裝置","This device") }
        ZToggle {
            objectName: "allowAssistance"
            d: page.d; Layout.fillWidth: true
            text: d.t("允许他人远程协助","允許他人遠端協助","Allow others to help")
            caption: !d.hostSide ? d.t("当前可从 Mac 协助 Windows 设备。","目前可從 Mac 協助 Windows 裝置。","You can help a Windows PC from this Mac.")
                : !page.online ? d.t("请先登录自建服务。","請先登入自建服務。","Sign in to a self-hosted service first.")
                : !page.s.local.standby ? d.t("请先开启「允许本机被控」。","請先開啟「允許控制本機」。","Turn on Allow remote access first.")
                : d.t("验证码 5 分钟内有效，仅交给信任的人。连接前仍需在本机确认。","驗證碼 5 分鐘內有效，連線前仍需在本機確認。","Codes expire after five minutes. Review requests here before accepting.")
            on: d.hostSide && page.online && !!page.info.code
            property string ticket: ""
            property bool initial: false
            onPressed: { ticket = d.hostSide ? page.service.ticket : ""; initial = on }
            onCanceled: ticket = ""
            onUpdateValue: value => {
                if (!d.hostSide) d.unavailable(d.t("Mac 接受远程协助","Mac 接受遠端協助","Receive assistance on Mac"))
                else if (!page.online) page.accountSettings()
                else if (!page.s.local.standby && !on) page.accessSettings()
                else if (ticket && initial === on && ticket === page.service.ticket)
                    page.service.decide(value ? "assist" : "cancel_assist", ticket)
                ticket = ""
            }
            enabled: !d.hostSide || !page.online || page.ready || (!page.s.local.standby && !on) || (on && !page.service.waiting)
        }
        Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: page.d.hairline }
        RowLayout {
            Layout.fillWidth: true; spacing: 18; uniformCellSizes: true
            Repeater {
                model: [page.d.t("本设备 ID","本裝置 ID","Device ID"), page.d.t("临时验证码","臨時驗證碼","One-time code")]
                ColumnLayout {
                    id: field
                    required property int index
                    required property string modelData
                    Layout.fillWidth: true; spacing: 6
                    ZText { d: page.d; text: field.modelData; muted: true }
                    AssistanceValue {
                        d: page.d; code: field.index === 1
                        objectName: code ? "assistanceCode" : "assistanceId"
                        text: (page.online && d.hostSide ? (code ? sharedInvite.validCode : page.info.device) : "") || ""
                    }
                }
            }
        }
        AssistanceInvite {
            id: sharedInvite
            objectName: "sharedInvite"; d: page.d
            info: page.d.hostSide && page.online ? page.info : ({})
        }
    }
    Box {
        d: page.d; gap: 16
        PanelTitle { d: page.d; glyph: "assist"; text: d.t("协助其他设备","協助其他裝置","Help another device") }
        ZText {
            d: page.d; muted: true; wrap: true; Layout.fillWidth: true
            text: d.t("输入对方的设备 ID 和临时验证码。对方在 Windows 接受后连接，断开后本次权限自动失效。",
                      "輸入對方裝置 ID 和臨時驗證碼。對方在 Windows 接受後連線，斷開後授權失效。",
                      "Enter their device ID and code. They must accept on Windows. Access ends when you disconnect.")
        }
        Loader {
            Layout.fillWidth: true
            sourceComponent: page.d.hostSide ? hostPlaceholder : viewerForm
        }
        Component {
            id: viewerForm
            AssistanceRequest { d: page.d; onRequested: page.devices() }
        }
        Component {
            id: hostPlaceholder
            RowLayout {
                ZInput { d: page.d; enabled: false; Layout.fillWidth: true; placeholderText: d.t("对方的设备 ID","對方的裝置 ID","Device ID") }
                ZInput { d: page.d; enabled: false; Layout.fillWidth: true; placeholderText: d.t("临时验证码","臨時驗證碼","One-time code") }
                ZButton { d: page.d; primary: true; text: d.t("连接","連線","Connect"); onClicked: d.unavailable(d.t("从 Windows 发起协助","從 Windows 發起協助","Help from Windows")) }
            }
        }
        ZButton {
            d: page.d; primary: true; visible: !page.online && !d.hostSide && !page.inSession && page.info.state !== "parked"
            text: d.t("登录账号后发起协助","登入帳號後發起協助","Sign in to help")
            onClicked: page.accountSettings()
        }
        ZButton {
            d: page.d; visible: page.inSession
            text: d.t("查看当前连接","檢視目前連線","Current session")
            onClicked: page.devices()
        }
    }
}
