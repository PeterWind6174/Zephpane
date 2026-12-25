pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

RowLayout {
    id: strip
    required property Design d
    required property int current
    property bool filesOnly: false
    property bool compareEnabled: true
    signal picked(int value)
    spacing: width > 630 ? 6 : 2
    Layout.fillWidth: true
    component Chip: ZButton {
        required property int key
        d: strip.d; text: strip.d.fileTools[key][0]; small: strip.width < 750
        selected: strip.current === key
        Layout.minimumWidth: 37
        Layout.preferredWidth: implicitWidth + 2
        hint: text
        Accessible.role: Accessible.PageTab
        Accessible.selected: selected
        onClicked: strip.picked(key)
    }
    Chip { key: 0; objectName: "browseFiles" }
    Chip { key: 1; objectName: "transferQueue" }
    Chip { key: 2; visible: !strip.filesOnly }
    Chip { key: 4; objectName: "soundTool"; visible: !strip.filesOnly }
    Chip { key: 5; objectName: "foldersButton"; enabled: strip.compareEnabled }
    Chip { key: 6 }
    Chip { key: 3 }
    Item { Layout.fillWidth: true; Layout.preferredWidth: 0 }
}

