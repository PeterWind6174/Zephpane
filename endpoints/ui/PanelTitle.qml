pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
RowLayout {
    id: heading
    required property Design d
    property string glyph
    required property string text
    property string hint
    property bool framed: false
    spacing: framed ? 11 : 9
    Layout.fillWidth: true
    Rectangle {
        visible: !!heading.glyph
        implicitWidth: heading.framed ? 34 : 17; implicitHeight: implicitWidth
        radius: 10; color: heading.framed ? heading.d.tint : "transparent"
        Glyph {
            anchors.centerIn: parent; name: heading.glyph
            size: heading.framed ? 20 : 17; ink: heading.d.accent
        }
    }
    ZText { d: heading.d; px: heading.d.headingSize; strong: true; text: heading.text; Layout.fillWidth: true }
    ZText { d: heading.d; px: 12; muted: true; visible: !!heading.hint; text: heading.hint }
}
