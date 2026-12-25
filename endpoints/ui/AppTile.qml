pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Item {
    id: tile
    required property Design d
    required property string title
    required property string subtitle
    required property string action
    property string fallback: "grid"
    property string artwork: ""
    property string itemKey: ""
    property bool current: false
    property bool canOpen: true
    property bool pinned: false
    property bool canPin: false
    property bool menuAvailable: false
    property bool running: false
    property bool compact: false
    signal launch()
    signal focusItem()
    signal pin()
    signal more(point location)
    implicitHeight: compact ? 109 : 145
    implicitWidth: compact ? 108 : 168

    Rectangle {
        id: card
        width: tile.width - (tile.compact ? 0 : 13)
        height: tile.height - (tile.compact ? 0 : 13)
        radius: 14
        color: open.down ? tile.d.active : hover.hovered ? tile.d.faint : tile.d.panel
        border.color: tile.current || open.visualFocus ? tile.d.accent
                    : tile.compact && hover.hovered ? Qt.tint(tile.d.line, Qt.rgba(tile.d.accent.r, tile.d.accent.g, tile.d.accent.b, .4)) : tile.d.line
        border.width: open.visualFocus ? 2 : 1
        HoverHandler { id: hover; blocking: false }
        TapHandler {
            enabled: tile.menuAvailable
            acceptedButtons: Qt.RightButton
            onTapped: eventPoint => tile.more(eventPoint.position)
        }
        AbstractButton {
            id: open
            anchors.fill: parent
            enabled: tile.canOpen
            focusPolicy: Qt.StrongFocus; hoverEnabled: true
            Accessible.name: tile.action + " " + tile.title
            Accessible.description: tile.subtitle
            ToolTip.visible: hovered && (tile.compact || name.truncated || description.truncated)
            ToolTip.text: tile.title + "  ·  " + tile.subtitle
            ToolTip.delay: 460
            onClicked: tile.launch()
            onVisualFocusChanged: if (visualFocus) tile.focusItem()
            Keys.onReturnPressed: click()
            Keys.onMenuPressed: if (tile.menuAvailable) tile.more(Qt.point(card.width - 30, 30))
            contentItem: Item {
                ColumnLayout {
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.margins: tile.compact ? 5 : 10
                    spacing: tile.compact ? 10 : 7
                    EntryIcon {
                        objectName: tile.itemKey ? "launcherArtwork" + tile.itemKey : ""
                        d: tile.d; size: tile.compact ? 39 : 40
                        transform: Translate {
                            y: tile.compact && hover.hovered && !tile.d.reduce ? -2 : 0
                            Behavior on y { enabled: !tile.d.reduce; NumberAnimation { duration: 145; easing.type: Easing.OutCubic } }
                        }
                        glyph: tile.fallback; sourceUrl: tile.artwork
                        Layout.alignment: Qt.AlignHCenter
                    }
                    ZText {
                        id: name; d: tile.d; strong: !tile.compact; text: tile.title
                        Layout.fillWidth: true; Layout.minimumWidth: 0
                        horizontalAlignment: Text.AlignHCenter
                    }
                    ZText {
                        id: description; d: tile.d; px: 12; visible: !tile.compact
                        text: tile.subtitle; color: tile.running ? d.success : d.quiet
                        Layout.fillWidth: true; Layout.minimumWidth: 0
                        horizontalAlignment: Text.AlignHCenter
                    }
                }
            }
        }
        Glyph {
            x: 11; y: 11; size: 15
            visible: tile.pinned && !tile.canPin
            ink: tile.d.accent; name: "pin"
        }
        ZButton {
            objectName: tile.itemKey ? "launcherPin" + tile.itemKey : ""
            x: 5; y: 5; height: 28; width: 28
            d: tile.d; small: true; quiet: true; glyph: "pin"
            visible: tile.canPin; selected: tile.pinned
            opacity: tile.pinned || hover.hovered || visualFocus || pressed ? 1 : 0
            hint: selected ? d.t("取消固定","取消釘選","Unpin") : d.hostSide ? d.t("固定应用","釘選應用程式","Pin application") : d.t("固定到启动器","釘選到啟動器","Pin to launcher")
            onClicked: tile.pin()
        }
        ZButton {
            anchors.right: parent.right; anchors.rightMargin: 5; y: 5
            height: 28; width: 28
            d: tile.d; small: true; quiet: true; glyph: "more"; glyphSize: 17
            visible: tile.menuAvailable && !tile.compact
            hint: d.t("更多操作","更多操作","More actions") + " · " + tile.title
            onClicked: tile.more(Qt.point(x, y + height))
        }
    }
}
