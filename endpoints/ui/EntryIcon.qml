pragma ComponentBehavior: Bound
import QtQuick
Item {
    id: icon
    required property Design d
    property string sourceUrl
    property string glyph: "grid"
    property int size: 32
    implicitHeight: size
    implicitWidth: size
    Image { id: picture; anchors.fill: parent; source: icon.sourceUrl; mipmap: true; fillMode: Image.PreserveAspectFit }
    Rectangle {
        anchors.fill: parent
        visible: picture.status !== Image.Ready
        color: icon.d.active; radius: icon.size * .22
        Glyph { anchors.centerIn: parent; name: icon.glyph; size: Math.round(icon.size * .6); ink: icon.d.accent }
    }
}
