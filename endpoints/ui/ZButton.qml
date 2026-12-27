pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Button {
    id: b
    required property Design d
    property string glyph: ""
    property string applicationIcon: ""
    property string trailingGlyph: ""
    property bool segment: false
    property bool joinedLeft: false
    property bool joinedRight: false
    property bool menuRow: false
    property bool navigation: false
    property int labelSize: menuRow || segment ? 13 : small ? 12 : d.labelSize
    property string hint: ""
    property string detail: ""
    property bool primary: false
    property bool danger: false
    property bool selected: false
    property bool quiet: false
    property bool showHint: true
    property bool start: false
    property bool small: false
    property int glyphSize: navigation ? 19 : menuRow ? 17 : small ? 15 : 17
    readonly property color ink: primary ? "white" : danger ? d.danger
        : selected || (menuRow && hoverActive) ? d.accent
        : (segment || navigation || (quiet && !text)) && !hoverActive ? d.quiet : d.ink
    Accessible.name: text || hint
    // Accessibility activation must go through pressed/released as well.
    // Guarded device actions capture the authorized target on pressed.
    Accessible.onPressAction: if (enabled && visible && !down) click()
    Accessible.description: detail || (text ? hint : "")
    ToolTip.visible: showHint && hovered && hint.length > 0
    ToolTip.text: hint
    ToolTip.delay: 550
    hoverEnabled: true
    HoverHandler { id: pointer; blocking: false }
    readonly property bool hoverActive: enabled && (hovered || pointer.hovered)
    focusPolicy: Qt.StrongFocus
    leftPadding: text ? (segment ? 5 : menuRow ? 11 : small ? 10 : 14) : 0
    rightPadding: leftPadding
    topPadding: 0
    bottomPadding: 0
    implicitWidth: text ? row.implicitWidth + leftPadding + rightPadding : implicitHeight
    implicitHeight: menuRow ? 35 : small ? 31 : 36
    opacity: enabled ? 1 : .45
    Keys.onReturnPressed: click()
    Keys.onEnterPressed: click()
    background: Rectangle {
        radius: b.segment ? 7 : b.navigation ? 11 : b.small || b.menuRow ? 8 : b.d.controlRadius
        topLeftRadius: b.joinedLeft ? 1 : radius
        bottomLeftRadius: topLeftRadius
        topRightRadius: b.joinedRight ? 1 : radius
        bottomRightRadius: topRightRadius
        // Animate coverage only. Interpolating from "transparent" also
        // interpolates the RGB channels from black, briefly darkening light UI.
        property real hoverAmount: b.hoverActive ? 1 : 0
        readonly property color fill: b.menuRow ? b.danger
            ? Qt.tint(b.d.panel, Qt.rgba(b.d.danger.r, b.d.danger.g, b.d.danger.b, .10)) : b.d.active
            : b.d.hoverColor
        Behavior on hoverAmount { enabled: !b.d.reduce; NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }
        color: b.primary ? (b.down ? Qt.darker(b.d.focus, 1.2) : b.hoverActive ? Qt.darker(b.d.focus, 1.09) : b.d.focus)
            : b.down ? b.d.line : b.selected ? (b.segment ? b.d.panel : b.d.active)
            : b.quiet ? Qt.rgba(fill.r, fill.g, fill.b, hoverAmount)
            : b.hoverActive ? b.d.faint : b.d.panel
        border.width: b.visualFocus ? 2 : (!b.quiet && !b.primary && !b.selected) || b.d.contrast ? 1 : 0
        border.color: b.visualFocus ? (b.primary ? b.d.ink : b.d.accent) :
                      !b.down && b.hoverActive && !b.quiet ? Qt.tint(b.d.line, Qt.rgba(b.d.dim.r, b.d.dim.g, b.d.dim.b, .42)) : b.d.line
        Behavior on color { enabled: !b.quiet && !b.segment && !b.d.reduce; ColorAnimation { duration: 120 } }
        Rectangle {
            z: -1; anchors.fill: parent; anchors.topMargin: 1; anchors.bottomMargin: -1
            visible: b.segment && b.selected && !b.d.opaque
            radius: parent.radius; color: b.d.dark ? "#30000000" : "#16132947"
        }
    }
    contentItem: Item {
        RowLayout {
            id: row
            height: parent.height
            width: b.start ? parent.width : Math.min(implicitWidth, parent.width)
            x: b.start ? 0 : Math.round((parent.width - width) / 2)
            spacing: b.navigation ? 13 : b.menuRow ? 11 : b.start ? 10 : 6
            Loader {
                active: !!b.applicationIcon; visible: active
                sourceComponent: EntryIcon { d: b.d; size: 21; sourceUrl: b.applicationIcon }
            }
            Glyph { name: b.glyph; ink: b.ink; size: b.glyphSize }
            ZText {
                Accessible.ignored: true; d: b.d; visible: !!b.text; text: b.text; color: b.ink; px: b.labelSize
                strong: b.primary || b.selected
                Layout.fillWidth: true
            }
            ZText { Accessible.ignored: true; d: b.d; visible: !!b.detail; text: b.detail; px: 11; muted: true }
            Glyph { name: b.trailingGlyph; size: 13; ink: b.ink }
        }
    }
}
