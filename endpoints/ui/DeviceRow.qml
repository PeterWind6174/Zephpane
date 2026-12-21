pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

RowLayout {
    id: row
    required property Design d
    required property string title
    required property string subtitle
    property string nameTag: ""
    property string glyph: "pc"
    property bool online: false
    property bool interactive: false
    signal activated()
    default property alias controls: actions.data
    Layout.fillWidth: true
    spacing: 10
    // The heading is a shortcut to the adjacent keyboard-accessible details
    // button. A scroll or a click on one of the actions must never activate it.
    RowLayout {
        objectName: row.objectName ? row.objectName + "Heading" : ""
        Layout.fillWidth: true
        spacing: 10
        EntryIcon {
            d: row.d; glyph: row.glyph; size: row.d.pref.listMode ? 29 : 39
            Rectangle {
                visible: row.online
                anchors.right: parent.right; anchors.bottom: parent.bottom
                anchors.margins: -1
                width: row.d.pref.listMode ? 11 : 13
                height: width; radius: width / 2
                color: row.d.success
                border.width: 2; border.color: row.d.panel
            }
        }
        ColumnLayout {
            Layout.fillWidth: true; spacing: 4
            ZText {
                d: row.d; strong: true; Layout.fillWidth: true
                text: row.nameTag ? row.title + " · " + row.nameTag : row.title
                elide: row.nameTag ? Text.ElideMiddle : Text.ElideRight
                color: hover.hovered && row.interactive ? d.accent : d.ink
            }
            ZText { d: row.d; text: row.subtitle; muted: true; px: 12; Layout.fillWidth: true; visible: !!text }
        }
        HoverHandler { id: hover; enabled: row.interactive; cursorShape: Qt.PointingHandCursor }
        TapHandler {
            enabled: row.interactive
            gesturePolicy: TapHandler.DragThreshold
            onTapped: row.activated()
        }
    }
    RowLayout { id: actions; spacing: 8 }
}
