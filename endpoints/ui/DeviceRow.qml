pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

RowLayout {
    id: row
    required property Design d
    required property string title
    required property string subtitle
    property string glyph: "pc"
    default property alias controls: actions.data
    Layout.fillWidth: true
    spacing: 10
    EntryIcon { d: row.d; glyph: row.glyph; size: row.d.pref.listMode ? 29 : 39 }
    ColumnLayout {
        Layout.fillWidth: true; spacing: 4
        ZText { d: row.d; text: row.title; strong: true; Layout.fillWidth: true }
        ZText { d: row.d; text: row.subtitle; muted: true; px: 12; Layout.fillWidth: true; visible: !!text }
    }
    RowLayout { id: actions; spacing: 8 }
}
