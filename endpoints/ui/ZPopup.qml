pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic

// Keep the content, close policy and focus chain in the owning screen.
// Menus and sheets use the same surface on both Qt renderers.
Popup {
    id: popup
    required property Design popupDesign
    property bool menuSurface: false
    background: Rectangle {
        id: card
        radius: popup.menuSurface ? popup.popupDesign.menuRadius : popup.popupDesign.dialogRadius
        color: popup.popupDesign.panel
        border.color: popup.popupDesign.line
        // No blur texture or effects module required by the software backend.
        Repeater {
            model: popup.popupDesign.opaque || !popup.visible ? 0 : 6
            Rectangle {
                required property int index
                readonly property real spread: 1 + index * index * .36
                anchors.fill: parent
                anchors.margins: -spread
                anchors.topMargin: -spread + 1 + index
                anchors.bottomMargin: -spread - 1 - index
                radius: card.radius + spread
                z: -1
                color: popup.popupDesign.dark ? "#000000" : "#0d2740"
                opacity: (popup.popupDesign.dark ? .09 : .035) / (1 + index * .45)
            }
        }
    }
    Overlay.modal: Rectangle {
        color: popup.menuSurface ? "transparent" : popup.popupDesign.dark ? "#66050b17" : "#400b193a"
    }
}
