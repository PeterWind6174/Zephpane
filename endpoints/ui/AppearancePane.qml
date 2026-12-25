pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ColumnLayout {
    id: pane
    required property Design d
    readonly property var prefs: d.pref
    Layout.fillWidth: true
    spacing: 16
    function setOption(name: string, value: var) { d.session.setPreference(name, value) }

    component Option: ZToggle {
        required property string setting
        d: pane.d; Layout.fillWidth: true
        on: !!pane.prefs[setting]
        onUpdateValue: value => pane.setOption(setting, value)
    }
    component Theme: AbstractButton {
        id: theme
        required property string kind
        readonly property bool current: pane.prefs.theme === kind
        readonly property bool night: kind === "dark"
        objectName: "theme_" + kind
        Layout.fillWidth: true; Layout.preferredWidth: 1
        implicitHeight: 104
        padding: 5; hoverEnabled: true; focusPolicy: Qt.StrongFocus
        Accessible.role: Accessible.RadioButton; Accessible.name: text
        Accessible.checkable: true; Accessible.checked: current
        Accessible.onPressAction: if (enabled) click()
        onClicked: pane.setOption("theme", kind)
        background: Rectangle {
            radius: 12
            color: theme.hovered ? pane.d.faint : pane.d.panel
            border.width: theme.current || theme.visualFocus ? 2 : 1
            border.color: theme.visualFocus ? pane.d.ink : theme.current ? pane.d.accent : pane.d.line
        }
        contentItem: ColumnLayout {
            spacing: 5
            Rectangle {
                id: thumb
                Layout.fillWidth: true; Layout.fillHeight: true
                radius: 7; border.color: "#2699a8c2"
                gradient: Gradient {
                    orientation: Gradient.Horizontal
                    GradientStop { position: 0; color: theme.night ? "#273446" : "#dce5f3" }
                    GradientStop { position: 0.32; color: theme.night ? "#273446" : "#dce5f3" }
                    GradientStop { position: 0.321; color: theme.night ? "#1b222f" : "#f9fafc" }
                    GradientStop { position: 0.5; color: theme.night ? "#1b222f" : "#f9fafc" }
                    GradientStop { position: 0.501; color: theme.kind === "light" ? "#f9fafc" : "#1b222f" }
                    GradientStop { position: 1; color: theme.kind === "light" ? "#f9fafc" : "#1b222f" }
                }
                Repeater {
                    model: 3
                    Rectangle {
                        required property int index
                        x: Math.round(thumb.width * 0.045); y: 16 + index * 15
                        width: Math.round(thumb.width * 0.23); height: 9; radius: 4
                        color: index ? "#52949faf" : pane.d.focus
                    }
                }
                Repeater {
                    model: 2
                    Rectangle {
                        required property int index
                        x: Math.round(thumb.width * 0.4); y: 15 + index * 28
                        width: Math.round(thumb.width * 0.52); height: index ? 13 : 22; radius: 4
                        color: index ? "#2899b3d8" : "#4099b3d8"
                    }
                }
            }
            ZText {
                d: pane.d; text: theme.text; strong: theme.current
                color: theme.current ? d.accent : d.ink
                Layout.alignment: Qt.AlignHCenter; Layout.preferredHeight: 19
            }
        }
    }

    Box {
        d: pane.d; gap: 16
        PanelTitle { d: pane.d; glyph: "palette"; text: d.t("外观与语言","外觀與語言","Appearance & language") }
        RowLayout {
            Layout.fillWidth: true; spacing: 10
            Theme { kind: "system"; text: pane.d.t("跟随系统","跟隨系統","System") }
            Theme { kind: "light"; text: pane.d.t("浅色","淺色","Light") }
            Theme { kind: "dark"; text: pane.d.t("深色","深色","Dark") }
        }
        RowLayout {
            spacing: 8
            ZText { d: pane.d; Layout.fillWidth: true; text: d.t("强调色","強調色","Accent") }
            ZButton {
                d: pane.d; small: true; selected: pane.prefs.useSystemAccent
                text: d.t("跟随系统","跟隨系統","System")
                onClicked: pane.setOption("useSystemAccent", true)
            }
            Repeater {
                model: [["#1465e5",pane.d.t("蓝","藍","Blue")],["#007d7b",pane.d.t("青","青","Teal")],
                        ["#4e50ba",pane.d.t("靛","靛","Indigo")],["#b44532",pane.d.t("珊瑚","珊瑚","Coral")],
                        ["#af5a23",pane.d.t("橙","橙","Orange")]]
                AbstractButton {
                    id: swatch
                    required property var modelData
                    readonly property bool current: !pane.prefs.useSystemAccent && pane.prefs.accent === modelData[0]
                    implicitWidth: 30; implicitHeight: 30
                    hoverEnabled: true; focusPolicy: Qt.StrongFocus; padding: 3
                    Accessible.name: modelData[1]; Accessible.role: Accessible.RadioButton
                    Accessible.checkable: true; Accessible.checked: current
                    Accessible.onPressAction: if (enabled) click()
                    ToolTip.visible: hovered; ToolTip.text: modelData[1]; ToolTip.delay: 550
                    onClicked: {
                        pane.setOption("accent", modelData[0])
                        if (pane.prefs.useSystemAccent) pane.setOption("useSystemAccent", false)
                    }
                    background: Rectangle {
                        radius: width / 2; color: "transparent"
                        border.width: 2
                        border.color: swatch.visualFocus ? pane.d.ink : swatch.current ? pane.d.accent
                            : swatch.hovered ? pane.d.dim : "transparent"
                    }
                    contentItem: Rectangle {
                        radius: width / 2; color: swatch.modelData[0] === "#1465e5" ? "#0969e8" : swatch.modelData[0]
                        Glyph { anchors.centerIn: parent; name: swatch.current ? "tick" : ""; ink: "white"; size: 15; weight: 2.4 }
                    }
                }
            }
        }
        Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: pane.d.hairline }
        RowLayout {
            objectName: "workspaceLanguage"
            ZText { d: pane.d; text: d.t("语言","語言","Language"); Layout.fillWidth: true }
            ZChoice {
                d: pane.d; current: pane.prefs.language
                options: [["zh-Hans","简体中文"],["zh-Hant","繁體中文"],["en","English"]]
                onPicked: value => pane.setOption("language", value)
            }
        }
    }
    Box {
        d: pane.d; gap: 8
        PanelTitle { d: pane.d; glyph: "view"; text: d.t("辅助显示","輔助顯示","Accessibility") }
        Option {
            setting: "listMode"; text: d.t("紧凑设备列表","精簡裝置清單","Compact device list")
            caption: d.t("缩小设备行距，保留卡片布局。","縮小裝置間距，保留卡片配置。","Reduce row spacing without changing the card layout.")
        }
        Option { setting: "contrast"; text: d.t("增强对比度","增加對比","Increase contrast") }
        Option { setting: "reduceMotion"; text: d.t("减少动态效果","減少動態效果","Reduce motion") }
        Option { setting: "opaque"; text: d.t("减少透明度","降低透明度","Reduce transparency") }
    }
}
