pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

Rectangle {
    id: bar
    objectName: "workspaceSidebar"
    required property Design d
    required property int section
    required property bool compact
    required property bool canExpand
    required property bool connected
    property string stopLabel: d.stopTitle
    signal navigate(int index)
    signal stop()
    signal toggle()
    Layout.preferredWidth: compact ? 65 : d.lang === "en" ? 210 : 189
    Layout.fillHeight: true
    color: d.sidebar
    Rectangle { height: parent.height; width: 1; x: parent.width - 1; color: bar.d.line }

    component Nav: ZButton {
        required property int slot
        readonly property string name: bar.d.pages[slot].label
        objectName: "nav" + slot
        d: bar.d
        implicitHeight: 39
        Layout.fillWidth: true
        Layout.leftMargin: 12; Layout.rightMargin: 12
        glyph: bar.d.pages[slot].icon
        text: bar.compact ? "" : name
        hint: name + (Qt.platform.os === "osx" ? "   ⌘" : "   Ctrl+") + (bar.d.primaryPages.indexOf(slot) + 1)
        showHint: bar.compact
        quiet: true; start: !bar.compact; selected: (bar.section === 5 ? 0 : bar.section) === slot
        glyphSize: 19
        onClicked: bar.navigate(slot)
    }
    ColumnLayout {
        anchors.fill: parent; anchors.topMargin: 21; anchors.bottomMargin: 18
        spacing: 5
        RowLayout {
            objectName: "brandRow"
            Layout.alignment: Qt.AlignHCenter; Layout.bottomMargin: 22
            spacing: 6
            Image {
                source: "marks/Ribbon.svg"; sourceSize.width: 82; sourceSize.height: 82
                Layout.preferredWidth: 39; Layout.preferredHeight: 39
            }
            ZText { d: bar.d; text: "Zephpane"; visible: !bar.compact; px: 19; strong: true }
        }
        Nav { slot: 0 }
        Nav { slot: 1 }
        Nav { slot: 4 }
        Nav { slot: 2 }
        Item { Layout.fillHeight: true }
        ZButton {
            objectName: "openCheckup"; d: bar.d; glyph: "pulse"; quiet: true; start: !bar.compact
            Layout.fillWidth: true; Layout.leftMargin: 12; Layout.rightMargin: 12
            hint: d.t("连接体检","連線檢查","Connection check")
            text: bar.compact ? "" : hint; showHint: bar.compact
            onClicked: bar.d.session.checkConnection()
        }
        ZButton {
            objectName: "stopSharing"
            d: bar.d; glyph: "off"; danger: true; quiet: true; start: !bar.compact
            Layout.fillWidth: true; Layout.leftMargin: 12; Layout.rightMargin: 12
            visible: bar.connected; text: bar.compact ? "" : bar.stopLabel; hint: bar.stopLabel
            onClicked: bar.stop()
        }
        Rectangle { Layout.fillWidth: true; Layout.leftMargin: 19; Layout.rightMargin: 19; Layout.bottomMargin: 7; color: bar.d.line; implicitHeight: 1 }
        Nav { slot: 3 }
        RowLayout {
            Layout.fillWidth: true; Layout.leftMargin: 13; Layout.rightMargin: 13
            ZButton {
                objectName: "sidebarToggle"
                d: bar.d; glyph: "panel"; quiet: true; enabled: bar.canExpand
                hint: d.t("折叠或展开侧栏","收合或展開側欄","Toggle sidebar")
                onClicked: bar.toggle()
            }
            ZText { d: bar.d; visible: !bar.compact; text: "ALPHA  ·  " + bar.d.shell.build.slice(-6); px: 10; muted: true; font.letterSpacing: 0.5 }
        }
    }
}
