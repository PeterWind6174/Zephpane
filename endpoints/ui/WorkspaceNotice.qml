pragma ComponentBehavior: Bound
import QtQuick

Rectangle {
    id: card
    required property Design d
    property bool offerCheck: false
    // Messages are already translated when they are posted.
    Connections {
        target: card.d
        function onLangChanged() { timer.stop() }
    }
    Connections {
        target: card.d.hostSide ? card.d.session.scope : card.d.session
        function onAdminNotice(reason: string) {
            const d = card.d
            card.showMessage(reason === "cancelled"
                ? d.t("已取消管理员启动","已取消系統管理員啟動","Administrator launch cancelled")
                : reason === "busy"
                ? d.t("请先处理 Windows 上的授权提示。","請先處理 Windows 上的授權提示。","Respond to the Windows prompt first.")
                : reason === "timeout"
                ? d.t("尚未收到启动结果，请查看 Windows。","尚未收到啟動結果，請查看 Windows。","No launch result yet. Check Windows.")
                : reason === "unavailable" || reason === "denied"
                ? d.t("当前无法以管理员身份启动，请检查应用和控制权限。","目前無法以系統管理員身分啟動，請檢查應用程式和控制權限。","Check the app and control permissions.")
                : d.t("Windows 未能以管理员身份启动此应用。","Windows 未能以系統管理員身分啟動此應用程式。","Windows couldn't run this app as administrator."))
        }
    }
    function showMessage(message: string, diagnose = false) {
        offerCheck = !!diagnose
        notification.text = message
        timer.restart()
    }
    visible: timer.running; anchors.bottom: parent.bottom; anchors.bottomMargin: 20; anchors.horizontalCenter: parent.horizontalCenter
    readonly property real extra: offerCheck ? action.implicitWidth + 14 : 0
    width: Math.min(parent.width - 40, notification.implicitWidth + 36 + extra)
    height: notification.implicitHeight + 22; color: card.d.ink; radius: 12
    ZText {
        id: notification; d: card.d; color: d.canvas; anchors.verticalCenter: parent.verticalCenter
        x: 17; width: parent.width - 34 - card.extra; wrap: true; Accessible.role: Accessible.AlertMessage
    }
    ZButton {
        id: action; visible: card.offerCheck; d: card.d; small: true
        anchors.right: parent.right; anchors.rightMargin: 10; anchors.verticalCenter: parent.verticalCenter
        text: d.t("连接体检","連線檢查","Connection check")
        onClicked: { timer.stop(); card.d.session.checkConnection() }
    }
    Timer { id: timer; interval: card.offerCheck ? 6800 : 3400 }
}
