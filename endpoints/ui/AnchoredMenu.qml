pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic

// Keep the initiating button clear even in a short window. Popup's default
// edge clamping can push a drop-down back over the button that opened it.
ZPopup {
    id: menu
    required property ZButton trigger
    parent: trigger
    padding: 6; margins: 8; focus: true
    closePolicy: Popup.CloseOnEscape | (modal ? Popup.CloseOnPressOutside : Popup.CloseOnPressOutsideParent)
    popupDesign: menu.trigger.d; menuSurface: true

    readonly property point offset: {
        const overlay = Overlay.overlay
        const gap = 5
        const right = trigger.width - width
        const below = trigger.height + gap
        if (!visible || !overlay) return Qt.point(right, below)
        const pos = trigger.mapToItem(overlay, 0, 0)
        if (pos.y + below + height <= overlay.height - margins)
            return Qt.point(right, below)
        if (pos.y - gap - height >= margins)
            return Qt.point(right, -gap - height)
        // Neither side has enough height. Open beside the trigger, still
        // inset from the window edges and with all menu actions reachable.
        const left = pos.x >= width + gap + margins
        const side = left ? -gap - width : trigger.width + gap
        const top = Math.max(margins, Math.min(pos.y - 10, overlay.height - margins - height))
        return Qt.point(side, top - pos.y)
    }
    x: offset.x
    y: offset.y
    function step(direction: int) {
        const items = Array.from(contentItem.children).filter(c => c instanceof ZButton && c.visible && c.enabled)
        if (!items.length) return
        const from = items.findIndex(c => c.activeFocus)
        const index = from < 0 ? (direction > 0 ? 0 : items.length - 1)
                               : (from + direction + items.length) % items.length
        items[index].forceActiveFocus(Qt.TabFocusReason)
    }
    Shortcut { sequence: "Down"; enabled: menu.visible && menu.activeFocus; onActivated: menu.step(1) }
    Shortcut { sequence: "Up"; enabled: menu.visible && menu.activeFocus; onActivated: menu.step(-1) }
}
