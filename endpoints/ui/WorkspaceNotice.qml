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
