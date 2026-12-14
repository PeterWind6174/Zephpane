pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Button {
    id: b
    required property Design d
    property string glyph: ""
    property string hint: ""
    property string detail: ""
    property bool primary: false
    property bool danger: false
    property bool selected: false
    property bool quiet: false
    property bool showHint: true
    property bool start: false
    property bool small: false
    property int glyphSize: small ? 15 : 17
    readonly property color ink: primary ? "white" : danger ? d.danger : selected ? d.accent : d.ink
    Accessible.name: text || hint
    Accessible.description: detail || (text ? hint : "")
    ToolTip.visible: showHint && hovered && hint.length > 0
    ToolTip.text: hint
    ToolTip.delay: 550
    hoverEnabled: true
    HoverHandler { id: pointer; blocking: false }
    readonly property bool hoverActive: enabled && (hovered || pointer.hovered)
    focusPolicy: Qt.StrongFocus
    leftPadding: text ? (small ? 9 : 13) : 0
    rightPadding: leftPadding
    topPadding: 0
    bottomPadding: 0
    implicitWidth: text ? row.implicitWidth + leftPadding + rightPadding : implicitHeight
    implicitHeight: small ? 28 : 35
    opacity: enabled ? 1 : .45
    Keys.onReturnPressed: click()
    Keys.onEnterPressed: click()
    background: Rectangle {
        radius: b.small ? 7 : 9
        // Animate coverage only. Interpolating from "transparent" also
        // interpolates the RGB channels from black, briefly darkening light UI.
        property real hoverAmount: b.hoverActive ? 1 : 0
        Behavior on hoverAmount { enabled: !b.d.reduce; NumberAnimation { duration: 90 } }
        color: b.primary ? (b.down ? Qt.darker(b.d.focus, 1.2) : b.hoverActive ? Qt.lighter(b.d.focus, 1.07) : b.d.focus)
            : b.down ? b.d.line : b.selected ? b.d.active
            : b.quiet ? Qt.rgba(b.d.hoverColor.r, b.d.hoverColor.g, b.d.hoverColor.b, hoverAmount)
            : b.hoverActive ? b.d.hoverColor : b.d.panel
        border.width: b.visualFocus ? 2 : (!b.quiet && !b.primary && !b.selected) || b.d.contrast ? 1 : 0
        border.color: b.visualFocus ? (b.primary ? b.d.ink : b.d.accent) : b.d.line
        Behavior on color { enabled: !b.quiet && !b.d.reduce; ColorAnimation { duration: 90 } }
    }
    contentItem: Item {
        RowLayout {
            id: row
            height: parent.height
            width: b.start ? parent.width : Math.min(implicitWidth, parent.width)
            x: b.start ? 0 : Math.round((parent.width - width) / 2)
            spacing: b.start ? 10 : 6
            Glyph { name: b.glyph; ink: b.ink; size: b.glyphSize }
            ZText {
                Accessible.ignored: true; d: b.d; visible: !!b.text; text: b.text; color: b.ink; px: b.small ? 12 : 13
                strong: b.primary || b.selected
                Layout.fillWidth: true
            }
            ZText { Accessible.ignored: true; d: b.d; visible: !!b.detail; text: b.detail; px: 11; muted: true }
        }
    }
}
