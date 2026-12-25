pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls.Basic

ColumnLayout {
    id: editor
    required property Design d
    required property var values
    property bool expanded: false
    property bool perApp: false
    property bool custom: false
    property string editing: ""
    readonly property var bindings: values.keyBindings || ({})
    readonly property string profile: values.keyProfile || "office"
    readonly property string from: macKey.text.replace(/\s/g,"").toUpperCase()
    readonly property string to: winKey.text.replace(/\s/g,"").toUpperCase()
    readonly property var other: {
        const next = Object.assign({}, bindings)
        if (editing) delete next[editing]
        return next
    }
    readonly property string problem: !from || !to ? ""
        : from !== editing && other[from] ? "duplicate" : d.session.keyRuleError(from, to, other)
    signal edit(string key, var value)
    Layout.fillWidth: true
    spacing: 12

    function clearDraft() {
        expanded = false
        editing = ""
        macKey.clear()
        winKey.clear()
    }
    function openRule(key: string, target: string) {
        editing = bindings[key] ? key : ""
        macKey.text = key
        winKey.text = target
        expanded = true
    }
    function save() {
        if (!from || !to || problem) return
        const changed = Object.assign({}, other)
        const key = from, target = to
        changed[key] = target
        edit("keyBindings", changed)
        if (bindings[key] === target) {
            custom = true
            clearDraft()
        }
    }
    // Custom rules override the chosen profile. Browsing the override list
    // never changes the underlying shortcut profile.
    function rows() {
        if (custom) return Object.keys(bindings).sort().map(k => [k, bindings[k], true])
        const preset = profile === "terminal"
            ? [["CTRL+C","CTRL+C"],["CMD+C","CTRL+SHIFT+C"],["CMD+V","CTRL+SHIFT+V"],["CMD+F","CTRL+F"]]
            : profile === "developer"
            ? [["CMD+G","F3"],["CMD+SHIFT+G","SHIFT+F3"],["CMD+OPT+LEFT","CTRL+PGUP"],["CMD+OPT+RIGHT","CTRL+PGDN"]]
            : [["CMD+C","CTRL+C"],["CMD+V","CTRL+V"],["CMD+Z","CTRL+Z"],["CMD+S","CTRL+S"]]
        return preset.map(entry => {
            const key = Object.keys(bindings).find(k => k.split("+").sort().join() === entry[0].split("+").sort().join())
            return key ? [key, bindings[key], true] : [entry[0], entry[1], false]
        })
    }
    function display(key: string): string {
        const names = { CMD:"⌘", SHIFT:"Shift", OPT:"⌥", ALT:"Alt", CTRL:"Ctrl",
                        LEFT:"←", RIGHT:"→", UP:"↑", DOWN:"↓", PGUP:"Page Up", PGDN:"Page Down" }
        return key.split("+").map(k => names[k] || k).join(" + ")
    }
    RowLayout {
        Layout.fillWidth: true
        PanelTitle { d: editor.d; glyph: "keyboard"; text: d.t("快捷键映射","快速鍵對應","Shortcut mapping") }
        ZButton {
            d: editor.d; small: true; glyph: "plus"
            text: d.t("添加映射","新增對應","Add")
            onClicked: editor.openRule("", "")
        }
    }
    ZChoice {
        d: editor.d; spread: true; Layout.fillWidth: true
        current: editor.custom ? "custom" : editor.profile
        options: [["office",d.t("办公","辦公","Office")], ["terminal",d.t("终端","終端機","Terminal")],
                  ["developer",d.t("开发","開發","Developer")], ["custom",d.t("自定义","自訂","Custom")]]
        onPicked: value => {
            editor.custom = value === "custom"
            if (!editor.custom) editor.edit("keyProfile", value)
        }
    }
    ZText {
        d: editor.d; Layout.fillWidth: true; Layout.minimumHeight: 34
        muted: true; px: 12; wrap: true
        text: editor.custom
            ? d.t("自定义规则优先。移除后恢复所选方案的按键。","自訂規則優先。移除後復原所選方案的按鍵。","Custom mappings override the selected profile. Remove one to restore its default.")
            : d.t("以下为常用组合。⌃C 在终端中仍可中断命令。","以下為常用組合。⌃C 在終端機中仍可中斷命令。","Common shortcuts are shown below. Control+C still interrupts a terminal command.")
    }
    component Keycap: Rectangle {
        id: cap
        required property string value
        Layout.fillWidth: true; Layout.preferredWidth: 1
        color: editor.d.faint; radius: 7; border.color: editor.d.line
        implicitHeight: 28
        ZText {
            d: editor.d; anchors.fill: parent; anchors.leftMargin: 6; anchors.rightMargin: 6
            horizontalAlignment: Text.AlignHCenter; px: 12; strong: true
            text: editor.display(cap.value)
        }
        HoverHandler { id: over }
        ToolTip.visible: over.hovered && ToolTip.text.length > 16
        ToolTip.text: editor.display(value)
    }
    ListView {
        id: rules
        Layout.fillWidth: true
        Layout.preferredHeight: 176; Layout.minimumHeight: 176
        clip: true; boundsBehavior: Flickable.StopAtBounds
        interactive: count > 4
        model: editor.rows()
        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
        delegate: RowLayout {
            id: rule
            required property var modelData
            width: rules.width - (rules.count > 4 ? 13 : 0); height: 44; spacing: 10
            Keycap { value: rule.modelData[0] }
            Glyph { name: "arrow"; ink: editor.d.dim; size: 16 }
            Keycap { value: rule.modelData[1] }
            ZButton {
                d: editor.d; small: true; quiet: true; glyph: "edit"
                visible: rule.modelData[0] !== "CTRL+C"
                hint: d.t("编辑映射","編輯對應","Edit shortcut")
                onClicked: editor.openRule(rule.modelData[0],rule.modelData[1])
            }
            Item { Layout.preferredWidth: 30; visible: rule.modelData[0] === "CTRL+C" }
            ZButton {
                d: editor.d; small: true; quiet: true; danger: true; glyph: "trash"
                visible: rule.modelData[2]; hint: d.t("移除自定义映射","移除自訂對應","Remove override")
                onClicked: {
                    const next = Object.assign({},editor.bindings)
                    delete next[rule.modelData[0]]
                    editor.edit("keyBindings", next)
                }
            }
            Item { Layout.preferredWidth: 30; visible: !rule.modelData[2] }
        }
        ZText {
            visible: !rules.count; d: editor.d; muted: true; anchors.centerIn: parent
            text: d.t("暂无自定义映射","尚無自訂對應","No custom shortcuts")
        }
    }
    ZButton {
        d: editor.d; small: true; quiet: true; visible: editor.perApp
        text: d.t("沿用全局映射","使用全域對應","Use global shortcuts")
        onClicked: {
            editor.edit("keyBindings",null)
            editor.edit("keyProfile",null)
            editor.custom = false
            editor.clearDraft()
        }
    }
    ZSheet {
        id: dialog
        d: editor.d; glyph: "keyboard"; preferredWidth: 450
        title: editor.editing ? d.t("编辑快捷键映射","編輯快速鍵對應","Edit shortcut")
                              : d.t("添加快捷键映射","新增快速鍵對應","Add shortcut")
        visible: editor.expanded && editor.visible
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        onOpened: (macKey.text ? winKey : macKey).forceActiveFocus()
        onClosed: editor.clearDraft()
        ZText { d: editor.d; text: d.t("Mac 按键","Mac 按鍵","Mac shortcut") }
        ZInput {
            id: macKey; d: editor.d; code: true; maximumLength: 32
            placeholderText: "Cmd+S"; Layout.fillWidth: true
            objectName: editor.perApp ? "appMacKey" : "macKey"
            onAccepted: winKey.forceActiveFocus()
        }
        ZText { d: editor.d; text: d.t("Windows 按键","Windows 按鍵","Windows shortcut") }
        ZInput {
            id: winKey; d: editor.d; code: true; maximumLength: 32
            placeholderText: "Ctrl+Shift+S"; Layout.fillWidth: true
            objectName: editor.perApp ? "appWinKey" : "winKey"
            onAccepted: if (saveButton.enabled) editor.save()
        }
        ZText {
            d: editor.d; color: editor.problem ? d.danger : d.quiet
            Layout.fillWidth: true; Layout.minimumHeight: 38; px: 12; wrap: true
            text: !editor.problem
                ? d.t("Mac 使用 Cmd 组合，可加 Opt 和 Shift。Windows 使用 Ctrl、Alt、Shift 或单键。","Mac 使用 Cmd 組合，可加 Opt 和 Shift。Windows 使用 Ctrl、Alt、Shift 或單鍵。","Use Cmd with optional Opt or Shift. On Windows use Ctrl, Alt, Shift or a single key.")
                : editor.problem === "mac" ? d.t("请换一个可用的 Cmd 组合，例如 Cmd+Shift+S。","請換一組可用的 Cmd 組合，例如 Cmd+Shift+S。","Choose an available Cmd shortcut such as Cmd+Shift+S.")
                : editor.problem === "limit" ? d.t("最多添加 32 项。","最多新增 32 項。","You can add up to 32 shortcuts.")
                : editor.problem === "duplicate" ? d.t("这个组合已有映射，请编辑原条目。","此組合已有對應，請編輯原項目。","This shortcut already exists. Edit its current mapping.")
                : d.t("请检查 Windows 组合，例如 Ctrl+S 或 F3。","請檢查 Windows 組合，例如 Ctrl+S 或 F3。","Check the Windows shortcut. Try Ctrl+S or F3.")
        }
        actions: [
            Item { Layout.fillWidth: true },
            ZButton { d: editor.d; text: d.t("取消","取消","Cancel"); onClicked: dialog.close() },
            ZButton {
                id: saveButton; d: editor.d; primary: true
                objectName: editor.perApp ? "appSaveBinding" : "saveBinding"
                text: d.t("保存","儲存","Save")
                enabled: !!editor.from && !!editor.to && !editor.problem &&
                         (editor.from !== editor.editing || editor.to !== editor.bindings[editor.from])
                onClicked: editor.save()
            }
        ]
    }
}
