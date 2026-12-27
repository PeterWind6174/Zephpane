pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

Box {
    id: panel
    readonly property var s: d.session
    signal showQuality()
    signal diagnostics()
    signal files(int tab)
    signal toast(string message)

    visible: s.connected && (!s.inBackground || s.transfersOnly)
    gap: 9
    PanelTitle {
        d: panel.d; glyph: panel.s.transfersOnly ? "folder" : "prefs"
        text: panel.s.transfersOnly ? d.t("文件与端口","檔案與連接埠","Files and ports")
                                    : d.t("会话控制","連線控制","Session controls")
        ZButton {
            d: panel.d; small: true; objectName: "sessionInputHold"
            visible: panel.s.canHoldInput; primary: panel.s.inputHeld; quiet: !primary
            glyph: primary ? "play" : "pause"
            text: primary ? d.t("恢复控制","恢復控制","Resume control") : d.t("暂停操作","暫停操作","Pause input")
            hint: d.t("只暂停从本机发出的操作，保持远程画面。","只暫停從本機送出的操作，保留遠端畫面。","Keep viewing without sending input from this Mac.")
            onClicked: panel.s.holdInput(!panel.s.inputHeld)
        }
        ZButton {
            d: panel.d; small: true; quiet: true; glyph: "pulse"; objectName: "sessionDiagnostics"
            text: d.t("详细诊断","詳細診斷","Diagnostics")
            onClicked: panel.diagnostics()
        }
    }
    PendingDialogRow {
        d: panel.d
        onToast: message => panel.toast(message)
    }
    PendingEditRow {
        d: panel.d
        onReview: panel.files(6)
    }
    RowLayout {
        visible: !panel.s.transfersOnly && !panel.s.secureDesktop && panel.s.transfers?.waitingCopies > 0
        Layout.fillWidth: true; spacing: 12
        ZText {
            d: panel.d; Layout.fillWidth: true; wrap: true; color: d.warning
            text: d.t("%1 个文件等待继续复制","%1 個檔案等待繼續複製","Interrupted copies (%1)").arg(panel.s.transfers?.waitingCopies ?? 0)
        }
        ZButton {
            d: panel.d; small: true; glyph: "transfer"; objectName: "reviewInterruptedCopies"
            text: d.t("查看任务","檢視工作","Review transfers")
            onClicked: panel.files(1)
        }
    }
    RowLayout {
        visible: !!panel.s.canRenewData
        Layout.fillWidth: true; spacing: 12
        ZText { d: panel.d; Layout.fillWidth: true; wrap: true; color: d.warning; text: d.renewDataHint }
        ZButton {
            d: panel.d; small: true; glyph: "refresh"; text: d.renewDataTitle
            objectName: "sessionRenewData"
            onClicked: if (!panel.s.renewSessionData()) panel.toast(d.t("请从设备页重新连接","請從裝置頁重新連線","Reconnect from Devices"))
        }
    }
    RowLayout {
        visible: panel.s.transfersOnly
        ZButton {
            d: panel.d; glyph: "folder"; text: d.t("传输队列","傳輸佇列","Transfer queue")
            onClicked: panel.files(1)
        }
        ZButton {
            d: panel.d; glyph: "link"; text: d.t("转发规则","轉送規則","Port forwarding")
            onClicked: panel.files(3)
        }
    }
    ZToggle {
        objectName: "sessionPrivacy"
        d: panel.d; Layout.fillWidth: true
        visible: !panel.s.transfersOnly
        text: d.t("Windows 隐私屏","Windows 隱私螢幕","Windows privacy screen")
        enabled: panel.s.privacyAvailable
        on: panel.s.privacyOn
        caption: panel.s.privacyReason || (on
            ? d.t("实体屏已遮挡。点击关闭，断开后也会自动关闭。","實體螢幕已遮蔽。按一下關閉，中斷連線後也會自動關閉。","Physical screen covered. Click to uncover or disconnect.")
            : d.t("遮挡 Windows 实体屏，不影响远程画面。","遮蔽 Windows 實體螢幕，不影響遠端畫面。","Cover the physical display while keeping the remote picture."))
        onUpdateValue: value => panel.s.setPrivacy(value)
    }
    PlaybackControls { d: panel.d; spacing: 6; onToast: message => panel.toast(message) }
    RowLayout {
        Layout.fillWidth: true
        visible: !panel.s.transfersOnly && !panel.s.secureDesktop
        spacing: 10
        ZText { d: panel.d; strong: true; text: d.t("画质与性能","畫質與效能","Picture quality") }
        ZText {
            d: panel.d; muted: true; px: 12; Layout.fillWidth: true
            text: panel.visible && !panel.s.secureDesktop ? panel.s.video.pictureLabel || "" : ""
        }
        ZButton {
            d: panel.d; small: true; glyph: "prefs"; objectName: "sessionQuality"
            text: d.t("调整","調整","Adjust")
            onClicked: panel.showQuality()
        }
    }
}
