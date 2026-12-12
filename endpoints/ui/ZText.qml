pragma ComponentBehavior: Bound
import QtQuick

Text {
    required property Design d
    property int px: 13
    property bool muted: false
    property bool strong: false
    property bool wrap: false
    textFormat: Text.PlainText
    Accessible.role: Accessible.StaticText
    Accessible.name: text
    font.pixelSize: px
    font.weight: strong ? Font.DemiBold : Font.Normal
    color: muted ? d.quiet : d.ink
    elide: wrap ? Text.ElideNone : Text.ElideRight
    wrapMode: wrap ? Text.Wrap : Text.NoWrap
    lineHeight: wrap ? 1.2 : 1
    verticalAlignment: Text.AlignVCenter
}
