pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
RowLayout {
    id: heading
    required property Design d
    property string glyph
    required property string text
    property string hint
    spacing: 9
    Layout.fillWidth: true
    Glyph { name: heading.glyph; size: 17; ink: heading.d.accent }
    ZText { d: heading.d; px: 15; strong: true; text: heading.text; Layout.fillWidth: true }
    ZText { d: heading.d; px: 12; muted: true; visible: !!heading.hint; text: heading.hint }
}
