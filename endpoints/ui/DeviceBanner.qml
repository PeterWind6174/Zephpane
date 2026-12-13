pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

Rectangle {
    id: card
    required property Design d
    required property string eyebrow
    required property string title
    required property string summary
    property string glyph: "devices"
    property bool wideActions: false
    default property alias actions: buttons.data
    Layout.fillWidth: true
    implicitHeight: Math.max(149, hero.implicitHeight + 42)
    radius: 17
    gradient: Gradient {
        orientation: Gradient.Horizontal
        GradientStop { position: 0; color: card.d.lead }
        GradientStop { position: 1; color: card.d.end }
    }
    border.width: card.d.contrast ? 1 : 0
    border.color: card.d.line
    ColumnLayout {
        id: hero
        x: 23; anchors.verticalCenter: parent.verticalCenter
        width: parent.width - (art.visible ? 228 : 46)
        spacing: 9
        RowLayout {
            spacing: 6
            Glyph { name: card.glyph; ink: card.d.accent; size: 16 }
            ZText { d: card.d; strong: true; px: 12; color: d.accent; text: card.eyebrow }
        }
        ZText { d: card.d; px: 24; strong: true; Layout.fillWidth: true; text: card.title }
        ZText { d: card.d; muted: true; wrap: true; Layout.fillWidth: true; text: card.summary }
        RowLayout {
            id: buttons
            spacing: 8; Layout.topMargin: implicitHeight > 0 ? 4 : -9
        }
    }
    ScreenArt {
        id: art
        d: card.d
        visible: card.width >= (card.wideActions ? 640 : 525)
        anchors.right: parent.right; anchors.rightMargin: 22
        anchors.verticalCenter: parent.verticalCenter
    }
}
