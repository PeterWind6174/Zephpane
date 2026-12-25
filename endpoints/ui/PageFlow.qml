pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls.Basic

Flickable {
    id: scroll
    required property Design d
    default property alias items: column.data
    property int inset: d.gutter(width)
    contentWidth: width
    contentHeight: column.implicitHeight + 26
    clip: true
    boundsBehavior: Flickable.StopAtBounds
    flickableDirection: Flickable.VerticalFlick
    ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
    ColumnLayout {
        id: column
        x: scroll.inset; width: scroll.width - scroll.inset * 2
        spacing: 16
    }
    Connections {
        target: scroll.Window.window
        function onActiveFocusItemChanged() {
            const child = scroll.Window.window.activeFocusItem
            let item = child
            while (item && item !== scroll) item = item.parent
            if (!item || !child || !scroll.visible || child === scroll) return
            const y = child.mapToItem(scroll, 0, 0).y
            const bottom = y + child.height + 10
            if (y < 8) scroll.contentY = Math.max(0, scroll.contentY + y - 8)
            else if (bottom > scroll.height) scroll.contentY = Math.max(0, Math.min(scroll.contentHeight - scroll.height, scroll.contentY + bottom - scroll.height))
        }
    }
}
