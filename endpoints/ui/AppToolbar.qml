pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ColumnLayout {
    id: bar
    required property Design d
    required property string category
    required property int windows
    required property string device
    required property bool ready
    property bool preview: false
    property bool showDesktop: false
    property string context: ""
    property alias field: query
    property string applicationText: ""
    property string scopeText: ""
    signal pick(string value)
    signal step(int delta)
    signal submit()
    signal devices()
    signal start()
    property bool hasWorkspaces: false
    property bool restoring: false
    signal workspace()
    signal desktop()
    readonly property bool scope: category === "scope"
    Layout.fillWidth: true
    spacing: 10
    RowLayout {
        Layout.fillWidth: true; spacing: 7
        Rectangle { implicitHeight: 7; implicitWidth: 7; radius: 4; color: bar.ready ? bar.d.success : bar.d.dim }
        ZText { d: bar.d; strong: true; text: bar.device; px: 13; color: bar.ready ? d.success : d.ink; Layout.maximumWidth: bar.width * 0.48 }
        ZText { d: bar.d; text: bar.context; visible: !!text; muted: true; px: 12; Layout.minimumWidth: 0; Layout.fillWidth: true }
        Item { Layout.fillWidth: true; visible: !bar.context }
        ZButton {
            objectName: "workspaceCards"
            d: bar.d; glyph: "group"; small: true; quiet: !bar.restoring
            visible: bar.hasWorkspaces || bar.restoring; selected: bar.restoring
            text: bar.width >= 520 ? hint : ""
            hint: bar.restoring ? d.t("正在恢复…","正在還原…","Restoring…") : d.t("工作区","工作區","Workspaces")
            onClicked: bar.workspace()
        }
        ZButton {
            d: bar.d; glyph: "devices"; small: true; quiet: true
            text: d.t("切换设备","切換裝置","Switch device")
            onClicked: bar.devices()
        }
    }
    RowLayout {
        Layout.fillWidth: true; spacing: 9
        ZInput {
            id: query
            objectName: "appSearch"
            d: bar.d; glyph: "search"; Layout.fillWidth: true; Layout.minimumWidth: 60
            placeholderText: bar.scope ? d.t("搜索本机应用","搜尋本機應用程式","Search apps on this device")
                                        : d.hostSide ? d.t("搜索本机应用名称","搜尋本機應用程式名稱","Search local apps by name")
                                        : d.t("搜索名称、窗口或拼音","搜尋名稱、視窗或拼音","App, window or Pinyin")
            Keys.onDownPressed: event => { if (inputMethodComposing) event.accepted = false; else bar.step(1) }
            Keys.onUpPressed: event => { if (inputMethodComposing) event.accepted = false; else bar.step(-1) }
            Keys.onEscapePressed: event => { if (inputMethodComposing) event.accepted = false; else clear() }
            onAccepted: if (!inputMethodComposing) bar.submit()
        }
        ZButton {
            d: bar.d; glyph: "pc"; visible: bar.showDesktop; selected: bar.preview; text: d.previewTitle
            primary: d.focusHelp && !bar.preview
            onClicked: bar.desktop()
        }
        ZButton {
            d: bar.d; text: d.t("开始菜单","開始功能表","Start menu"); glyph: "grid"; selected: true; quiet: true
            objectName: "appStart"
            onClicked: bar.start()
        }
    }
    LineTabs {
        d: bar.d; prefix: "libraryTab_"; current: bar.category
        options: [["all",d.t("全部","全部","All")],["pin",d.t("固定","釘選","Pinned")],
                  ["recent",d.t("最近","最近","Recent")],["open",d.t("窗口","視窗","Windows"),bar.windows],
                  ["launch",d.t("已安装","已安裝","Installed")],["scope",d.t("应用范围","應用程式範圍","App scope")]]
        onPicked: value => {
            if (value === bar.category || query.inputMethodComposing) return
            const fromScope = bar.scope
            if (fromScope) bar.scopeText = query.text
            else bar.applicationText = query.text
            bar.pick(value)
            if (fromScope !== bar.scope) query.text = bar.scope ? bar.scopeText : bar.applicationText
        }
    }
}

