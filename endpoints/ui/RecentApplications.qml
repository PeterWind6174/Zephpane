pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ColumnLayout {
    id: strip
    objectName: "recentApplications"
    required property Design d
    required property string device
    required property var entries
    signal chosen(string key)
    signal allApps()
    readonly property int columns: width < 570 ? 3 : width < 665 ? 4 : 6
    visible: entries.length > 0
    spacing: 10
    Layout.fillWidth: true
    Layout.topMargin: 9
    RowLayout {
        spacing: 9; Layout.fillWidth: true
        ZText {
            d: strip.d; strong: true; px: d.headingSize
            text: d.t("最近使用的应用","最近使用的應用程式","Recent apps")
        }
        ZText {
            d: strip.d; muted: true; px: 12
            Layout.fillWidth: true; Layout.minimumWidth: 0
            text: strip.device
        }
        ZButton {
            objectName: "allRecentApps"
            d: strip.d; quiet: true; small: true; glyph: "chevron"
            text: d.t("全部应用","所有應用程式","All apps")
            onClicked: strip.allApps()
        }
    }
    Grid {
        columns: strip.columns; spacing: 12
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        Layout.preferredHeight: implicitHeight
        Repeater {
            model: strip.entries
            AppTile {
                required property var modelData
                required property int index
                objectName: "recentLauncher" + index
                width: Math.floor((strip.width + 12) / strip.columns) - 12
                height: strip.width > 1110 ? 122 : 109
                compact: true; d: strip.d
                title: modelData.title; artwork: modelData.icon || ""
                action: d.hostSide ? d.t("应用设置","應用程式設定","App settings")
                                   : d.t("打开","開啟","Open")
                subtitle: strip.device
                onLaunch: strip.chosen(modelData.key)
            }
        }
    }
}

