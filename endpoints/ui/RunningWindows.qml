pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls.Basic

Box {
    id: windows
    signal applications()
    readonly property var s: d.session
    readonly property bool available: s.connected && s.fusion && !s.inBackground && !s.secureDesktop && !s.paused
    readonly property var records: available ? d.appCatalog.rows.filter(row => row.open && !row.owner) : []
    visible: records.length > 0
    PanelTitle {
        d: windows.d; glyph: "grid"
        text: d.t("正在运行","執行中","Running")
        hint: String(windows.records.length)
        ZButton {
            d: windows.d; quiet: true; small: true; trailingGlyph: "chevron"
            text: d.t("应用","應用程式","Apps")
            onClicked: windows.applications()
        }
    }
    GridLayout {
        id: grid
        Layout.fillWidth: true
        columns: windows.width > 684 ? 3 : 2
        rowSpacing: 4; columnSpacing: 8
        Repeater {
            model: Math.min(windows.records.length, grid.columns * 2)
            AbstractButton {
                id: tile
                required property int index
                readonly property var record: windows.records[index] || ({})
                readonly property string uid: record.uid || ""
                property string pressedUid
                Layout.fillWidth: true; Layout.preferredWidth: 1; implicitHeight: 46
                hoverEnabled: true; focusPolicy: Qt.StrongFocus
                onPressed: pressedUid = uid
                onClicked: if (uid && uid === pressedUid && windows.available) windows.s.selectEntry(record)
                Keys.onReturnPressed: click()
                Accessible.name: windows.d.openAction(record) + " " + (record.title || record.name || "")
                Accessible.onPressAction: if (enabled && visible) click()
                ToolTip.visible: hovered && title.truncated
                ToolTip.text: title.text; ToolTip.delay: 470
                background: Rectangle {
                    radius: 8; color: tile.hovered || tile.visualFocus ? windows.d.active : "transparent"
                    border.width: tile.visualFocus ? 1 : 0; border.color: windows.d.accent
                }
                contentItem: RowLayout {
                    spacing: 9
                    EntryIcon {
                        id: art
                        Layout.leftMargin: 7
                        d: windows.d; size: 26
                        readonly property string key: tile.record.app || ""
                        function refresh() { sourceUrl = key ? windows.s.appIcon(key) : "" }
                        onKeyChanged: refresh()
                        Component.onCompleted: refresh()
                        Connections {
                            target: windows.s
                            function onAppIconChanged(key) { if (key === art.key) art.refresh() }
                        }
                    }
                    ZText {
                        id: title; d: windows.d
                        Layout.fillWidth: true; Layout.rightMargin: 7
                        text: tile.record.title || tile.record.name || ""
                    }
                }
            }
        }
    }
}
