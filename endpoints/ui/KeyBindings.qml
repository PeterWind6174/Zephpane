pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

ColumnLayout {
    id: editor
    required property Design d
    required property var values
    property bool expanded: false
    property bool perApp: false
    readonly property var bindings: values.keyBindings || ({})
    readonly property var shortcuts: Object.keys(bindings).sort()
    readonly property string from: macKey.text.trim().toUpperCase()
    readonly property string to: winKey.text.trim().toUpperCase()
    readonly property string problem: from && to ? d.session.keyRuleError(from, to, bindings) : ""
    signal edit(string key, var value)
    Layout.fillWidth: true
    spacing: 8
    function save() {
        if (!from || !to || problem) return
        let next = Object.assign({}, bindings)
        next[from] = to
        edit("keyBindings", next)
        if (bindings[from] === to) { macKey.clear(); winKey.clear(); macKey.forceActiveFocus() }
    }
    function clearDraft() { macKey.clear(); winKey.clear(); expanded = false }
    RowLayout {
        Layout.fillWidth: true
        ZText {
            d: editor.d; Layout.fillWidth: true; wrap: true
            text: d.t("快捷键","快速鍵","Shortcuts")
        }
        ZChoice {
            d: editor.d; current: editor.values.keyProfile || "office"
            options: [["office",d.t("办公","辦公","Office")],
                      ["terminal",d.t("终端","終端機","Terminal")],
                      ["developer",d.t("开发","開發","Developer")]]
            onPicked: value => editor.edit("keyProfile",value)
        }
    }
    ZText {
        d: editor.d; Layout.fillWidth: true; muted: true; px: 12; wrap: true
        text: editor.values.keyProfile === "terminal"
              ? d.t("⌘C / ⌘V 发送 Ctrl+Shift+C / V。⌃C 保持 Ctrl+C。","⌘C / ⌘V 傳送 Ctrl+Shift+C / V。⌃C 保持 Ctrl+C。","⌘C / ⌘V send Ctrl+Shift+C / V. ⌃C stays Ctrl+C.")
              : editor.values.keyProfile === "developer"
              ? d.t("⌘G 查找下一个，⇧⌘G 查找上一个。⌥⌘← / → 切换编辑器。","⌘G 尋找下一個，⇧⌘G 尋找上一個。⌥⌘← / → 切換編輯器。","⌘G and ⇧⌘G send F3 and Shift+F3. ⌥⌘← / → switch editors.")
              : d.t("⌘C / V / Z / F / S 等发送 Ctrl 组合。⌥ 对应 Alt。","⌘C / V / Z / F / S 等傳送 Ctrl 組合。⌥ 對應 Alt。","⌘C / V / Z / F / S use Ctrl. ⌥ maps to Alt.")
    }
    RowLayout {
        ZButton {
            d: editor.d; small: true; selected: editor.expanded
            text: d.t("自定义映射","自訂對應","Custom shortcuts") + "  ·  " + editor.shortcuts.length
            onClicked: editor.expanded = !editor.expanded
        }
        ZButton {
            d: editor.d; small: true; quiet: true; visible: editor.perApp && editor.expanded
            text: d.t("沿用全局映射","使用全域對應","Use global shortcuts")
            onClicked: { editor.edit("keyBindings",null); editor.edit("keyProfile",null); editor.clearDraft() }
        }
    }
    ColumnLayout {
        visible: editor.expanded
        Layout.fillWidth: true
        spacing: 7
        ZText {
            d: editor.d; Layout.fillWidth: true; muted: true; px: 12; wrap: true
            text: d.t("按美式键位填写。左侧以 Cmd 组合，右侧用 Ctrl、Alt、Shift 或单键。自定义优先，系统和窗口快捷键保留。","依美式鍵位填寫。左側以 Cmd 組合，右側用 Ctrl、Alt、Shift 或單鍵。自訂優先，保留系統和視窗快速鍵。","Use US key positions. Start with Cmd on the left. Use Ctrl, Alt, Shift or a single key on the right. Overrides leave system and window shortcuts on Mac.")
        }
        Repeater {
            model: editor.shortcuts
            delegate: RowLayout {
                id: rule
                required property string modelData
                Layout.fillWidth: true
                ZText { d: editor.d; Layout.fillWidth: true; wrap: true; text: rule.modelData + "   →   " + editor.bindings[rule.modelData] }
                ZButton {
                    d: editor.d; small: true; quiet: true
                    text: d.t("编辑","編輯","Edit")
                    onClicked: { macKey.text = rule.modelData; winKey.text = editor.bindings[rule.modelData]; winKey.forceActiveFocus() }
                }
                ZButton {
                    d: editor.d; small: true; quiet: true; danger: true
                    text: d.t("移除","移除","Remove")
                    onClicked: { let next = Object.assign({},editor.bindings); delete next[rule.modelData]; editor.edit("keyBindings",next) }
                }
            }
        }
        RowLayout {
            ZInput {
                id: macKey; d: editor.d; code: true; maximumLength: 32
                placeholderText: "Cmd+S"; Layout.fillWidth: true; Layout.minimumWidth: 72
                objectName: editor.perApp ? "appMacKey" : "macKey"
                onAccepted: winKey.forceActiveFocus()
            }
            ZText { d: editor.d; muted: true; text: "→" }
            ZInput {
                id: winKey; d: editor.d; code: true; maximumLength: 32
                placeholderText: "Ctrl+Shift+S"; Layout.fillWidth: true; Layout.minimumWidth: 72
                objectName: editor.perApp ? "appWinKey" : "winKey"
                onAccepted: editor.save()
            }
            ZButton {
                d: editor.d; small: true; primary: true
                text: !!editor.bindings[editor.from] ? d.t("更新","更新","Update") : d.t("添加","新增","Add")
                objectName: editor.perApp ? "appSaveBinding" : "saveBinding"
                enabled: !!editor.from && !!editor.to && !editor.problem && editor.to !== editor.bindings[editor.from]
                onClicked: editor.save()
            }
        }
        ZText {
            d: editor.d; visible: !!editor.problem; color: d.danger; Layout.fillWidth: true; px: 12; wrap: true
            text: editor.problem === "mac" ? d.t("请换一个可用的 Cmd 组合，示例 Cmd+Shift+S。","請換一組可用的 Cmd 組合，例如 Cmd+Shift+S。","Choose an available Cmd shortcut such as Cmd+Shift+S.")
                 : editor.problem === "limit" ? d.t("最多添加 32 项。","最多新增 32 項。","You can add up to 32 shortcuts.")
                 : editor.problem === "duplicate" ? d.t("这个组合已有映射，请编辑原条目。","此組合已有對應，請編輯原項目。","This shortcut already exists. Edit it above.")
                 : d.t("请检查 Windows 组合，示例 Ctrl+S 或 F3。","請檢查 Windows 組合，例如 Ctrl+S 或 F3。","Check the Windows shortcut. Try Ctrl+S or F3.")
        }
    }
}
