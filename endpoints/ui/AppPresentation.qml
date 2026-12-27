pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

ColumnLayout {
    id: form
    required property Design d
    required property var session
    required property var values
    signal setOption(string key, var value)
    readonly property string inheritLabel: d.t("跟随全局", "跟隨全域", "Use global")
    readonly property string autoLabel: d.t("自动", "自動", "Auto")
    spacing: 10
    component Setting: ColumnLayout {
        id: setting
        required property string label
        required property string field
        required property var choices
        Layout.fillWidth: true; spacing: 5
        ZText { d: form.d; text: setting.label; strong: true }
        Flow {
            Layout.fillWidth: true; Layout.preferredHeight: childrenRect.height; spacing: 6
            Repeater {
                model: setting.choices
                ZButton {
                    required property var modelData
                    d: form.d; small: true; text: modelData[1]
                    selected: form.values[setting.field] === modelData[0]
                    onClicked: form.setOption(setting.field, modelData[0])
                }
            }
        }
    }
    Setting {
        visible: !!form.session.appPictureAvailable
        label: d.t("窗口画质", "視窗畫質", "Window quality"); field: "windowQuality"
        choices: [["follow", form.inheritLabel], ["auto", form.autoLabel],
                  ["office", d.t("高清办公", "高畫質辦公", "Office")],
                  ["balanced", d.t("均衡", "均衡", "Balanced")],
                  ["smooth", d.t("流畅", "流暢", "Smooth")],
                  ["economy", d.t("节能省流", "省電省流", "Economy")],
                  ["original", d.t("原画", "原畫", "Original")]]
    }
    Setting {
        visible: !!form.session.appPictureAvailable
        label: d.t("帧率上限", "影格率上限", "Frame rate limit"); field: "windowRate"
        choices: [[-1, form.inheritLabel], [0, form.autoLabel], [30, "30"], [60, "60"], [120, "120"]]
    }
    Setting {
        label: d.t("通过此应用连接时", "透過此應用程式連線時", "When connecting through this app")
        field: "launchView"
        choices: [["follow", d.t("默认", "預設", "Default")], ["standard", d.t("标准融合", "標準融合", "Fusion")],
                  ["hd", d.t("高清融合", "高畫質融合", "HD Fusion")]]
    }
    Setting {
        label: d.t("应用已打开时", "應用程式已開啟時", "If the app is running")
        field: "launchAction"
        choices: [["follow", d.t("默认", "預設", "Default")],
                  ["reuse", d.t("优先已有窗口", "優先使用現有視窗", "Reuse a window")],
                  ["new", d.t("请求新窗口", "要求新視窗", "Request a new window")]]
    }
    ZText {
        d: form.d; muted: true; px: 12; wrap: true; Layout.fillWidth: true
        visible: form.values.launchAction === "new"
        text: d.t("从应用入口再次启动。是否新开窗口由 Windows 应用决定，工作区仍优先复用已有窗口。",
                  "從應用程式入口再次啟動。是否另開視窗由 Windows 應用程式決定，工作區仍優先使用現有視窗。",
                  "Launch again from an app shortcut. Windows apps may reuse a window. Workspaces still prefer existing windows.")
    }
    Setting {
        visible: form.session.macScreens.length > 1 || !!form.values.macOutput
        label: d.t("新窗口打开位置", "新視窗開啟位置", "Open new windows on")
        field: "macOutput"
        choices: [["", form.autoLabel]].concat(form.session.macScreens.map((item, i) => [item.key, (i + 1) + " · " + item.name]))
    }
    ZText {
        d: form.d; muted: true; px: 12; wrap: true; Layout.fillWidth: true
        text: !!form.values.macOutput && !form.session.macScreens.some(item => item.key === form.values.macOutput)
            ? d.t("指定的显示器未接入，暂用当前屏幕。","指定的顯示器未連接，暫用目前螢幕。","Saved display disconnected. Using the current screen.")
            : d.t("已有连接保持当前模式。显示位置在下次打开窗口时生效。","現有連線維持目前模式。顯示位置將於下次開啟視窗時生效。","Active sessions keep their mode. Display changes apply to new windows.")
    }
}
