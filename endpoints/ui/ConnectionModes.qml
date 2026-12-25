pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

// The right half of the Control button. This menu never edits the saved
// connection settings. A change of account, route or grant cancels the pick.
ZButton {
    id: modes
    required property string target
    required property string current
    required property var available
    property string openedFor: ""
    signal chosen(string view)
    readonly property string contextKey: JSON.stringify([target, current, available])
    readonly property bool valid: enabled && visible && !!target && openedFor === contextKey
    glyph: "down"; glyphSize: 14
    primary: true; joinedLeft: true
    hint: d.t("选择本次连接视图","選擇這次連線檢視","Choose view for this connection")
    onValidChanged: if (!valid && options?.visible) options.close()
    onClicked: {
        if (options.visible) { options.close(); return }
        if (!enabled || !visible || !target) return
        openedFor = contextKey
        options.open()
    }
    AnchoredMenu {
        id: options; trigger: modes
        objectName: modes.objectName + "Menu"
        width: modes.d.lang === "en" ? 238 : 204
        contentItem: ColumnLayout {
            spacing: 2
            ZText {
                d: modes.d; muted: true; px: 12; Layout.margins: 8
                text: d.t("本次连接视图","這次連線檢視","View for this connection")
            }
            Repeater {
                model: modes.visible ? modes.d.viewChoices(modes.available) : []
                ZButton {
                    required property var modelData
                    objectName: modes.objectName + "_" + modelData[0]
                    d: modes.d; text: modelData[1]; start: true; menuRow: true; quiet: true
                    glyph: modelData[0] === "desktop" ? "pc" : modelData[0] === "hd" ? "devices" : "fusion"
                    selected: modes.current === modelData[0]
                    Accessible.checkable: true; Accessible.checked: selected
                    trailingGlyph: selected ? "tick" : ""
                    Layout.fillWidth: true
                    onClicked: {
                        const view = modelData[0]
                        if (!options.visible || !modes.valid || !modes.available.includes(view)) return
                        options.close()
                        modes.chosen(view)
                    }
                }
            }
        }
    }
}
