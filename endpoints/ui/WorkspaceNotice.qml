pragma ComponentBehavior: Bound
import QtQuick

Rectangle {
    id: card
    required property Design d
    function showMessage(message: string) { notification.text = message; timer.restart() }
    visible: timer.running; anchors.bottom: parent.bottom; anchors.bottomMargin: 20; anchors.horizontalCenter: parent.horizontalCenter
    width: Math.min(parent.width - 40, notification.implicitWidth + 36)
    height: notification.implicitHeight + 22; color: card.d.ink; radius: 12
    ZText { id: notification; d: card.d; color: d.canvas; anchors.centerIn: parent; width: parent.width - 34; wrap: true; Accessible.role: Accessible.AlertMessage }
    Timer { id: timer; interval: 3400 }
}
