pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

GridLayout {
    id: row
    required property Design d
    required property string title
    required property string subtitle
    property string nameTag: ""
    property string glyph: "pc"
    property bool laptop: d.hostSide
    property bool online: false
    property bool interactive: false
    signal activated()
    signal optionsRequested()
    default property alias controls: actions.data
    Layout.fillWidth: true
    property bool stacked: false
    columns: stacked ? 1 : 2
    rowSpacing: 12
    columnSpacing: 10
    // The heading is a shortcut to the adjacent keyboard-accessible details
    // button. A scroll or a click on one of the actions must never activate it.
    RowLayout {
        objectName: row.objectName ? row.objectName + "Heading" : ""
        Layout.fillWidth: true
        spacing: 10
        DeviceArt {
            laptop: row.laptop
            Layout.preferredWidth: row.d.pref.listMode && !row.stacked ? 49 : 65
            Layout.preferredHeight: row.d.pref.listMode && !row.stacked ? 34 : 45
            Rectangle {
                visible: row.online; anchors.right: parent.right; anchors.bottom: parent.bottom
                width: 12; height: 12; radius: 6; color: row.d.success
                border.width: 2; border.color: row.d.panel
            }
        }
        ColumnLayout {
            Layout.fillWidth: true; spacing: 4
            ZText {
                d: row.d; strong: true; px: 15; Layout.fillWidth: true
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
        TapHandler {
            enabled: row.interactive
            acceptedButtons: Qt.RightButton
            onTapped: row.optionsRequested()
        }
    }
    RowLayout { id: actions; spacing: 8; Layout.alignment: Qt.AlignRight | Qt.AlignVCenter }
}
