pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

// The service consumes the code. Never recreate an invitation from local history.
RowLayout {
    id: invite
    required property Design d
    required property var info
    property double now: Date.now()
    readonly property var server: d.hostSide ? d.session.server : null
    readonly property bool busy: !server || server.waiting || server.reviewing || !!info.incomingKey
    readonly property double until: Number(info.assistUntil || 0) * 1000
    readonly property int seconds: Math.max(0, Math.ceil((until - now) / 1000))
    readonly property bool expired: !!until && seconds === 0
    readonly property string validCode: expired ? "" : info.code || ""
    readonly property string invitation: validCode && info.device
        ? "Zephpane ID " + info.device + " CODE " + validCode : ""
    Layout.fillWidth: true
    visible: !!info.code
    spacing: 8
    onUntilChanged: now = Date.now()
    onVisibleChanged: if (visible) now = Date.now()
    onInvitationChanged: feedback.stop()
    Timer {
        interval: 1000; repeat: true
        running: invite.visible && invite.until > 0 && !invite.expired
        onTriggered: invite.now = Date.now()
    }
    Timer { id: feedback; interval: 1500 }
    ZText {
        d: invite.d; muted: true; px: 12; wrap: true; Layout.fillWidth: true
        text: invite.expired ? d.t("验证码已过期","驗證碼已過期","Code expired")
            : !invite.until ? d.t("仅此一次","僅限一次","One use only")
            : d.t("剩余 ","剩餘 ","Expires in ") + Math.floor(invite.seconds / 60) + ":" +
              String(invite.seconds % 60).padStart(2, "0")
    }
    TextEdit {
        id: plain
        visible: false; readOnly: true; textFormat: TextEdit.PlainText
        Accessible.ignored: true
    }
    ZButton {
        d: invite.d; small: true; quiet: true; glyph: "refresh"
        objectName: invite.objectName + "Refresh"
        hint: d.t("刷新验证码，旧码立即失效","重新整理驗證碼，舊碼立即失效","Get a new code and invalidate the previous one")
        enabled: !invite.busy && !!d.session.local.standby
        property string ticket: ""
        onPressed: ticket = invite.server.ticket
        onCanceled: ticket = ""
        onClicked: {
            if (visible && enabled && ticket && ticket === invite.server.ticket)
                invite.server.decide("refresh_assist", ticket)
            ticket = ""
        }
    }
    ZButton {
        d: invite.d; small: true
        objectName: invite.objectName + "Copy"
        glyph: feedback.running ? "tick" : "copy"
        text: feedback.running ? d.t("已复制","已複製","Copied")
             : d.t("复制邀请","複製邀請","Copy invitation")
        hint: d.t("一起复制设备 ID 和临时验证码。只发给信任的人。","一起複製裝置 ID 與臨時驗證碼。只傳給信任的人。",
                  "Copy the device ID and code together. Share only with someone you trust.")
        enabled: !!invite.invitation && !invite.busy
        property string ticket: ""
        onPressed: ticket = invite.server.ticket
        onCanceled: ticket = ""
        onClicked: {
            invite.now = Date.now()
            if (!visible || !ticket || !invite.invitation || ticket !== invite.server.ticket) return
            ticket = ""
            plain.text = invite.invitation
            plain.selectAll()
            plain.copy()
            plain.clear()
            feedback.restart()
        }
    }
}
