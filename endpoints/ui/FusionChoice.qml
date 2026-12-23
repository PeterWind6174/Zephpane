pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Popup {
    id: choice
    required property Design d
    readonly property var s: d.session
    readonly property var screens: s.monitors.filter(x => x.virtualScreen && (!x.primary || x.nativeCanvas))
    readonly property bool nativeOnly: screens.length === 1 && !!screens[0].nativeCanvas
    property int scaleChoice: 0
    readonly property bool canMove: d.allowed(65536) && !s.layoutLocked && screens.length > 0
    property bool unavailable: false
    anchors.centerIn: Overlay.overlay
    width: Math.min(560, Overlay.overlay.width - 36)
    height: Math.min(Overlay.overlay.height - 56, body.contentHeight + 38)
    modal: true; focus: true; padding: 20
    closePolicy: Popup.CloseOnEscape
    background: Rectangle { radius: 18; color: choice.d.panel; border.color: choice.d.line }
    function choose(screen: string) {
        if (s.chooseFusion(screen, scaleChoice)) close()
        else unavailable = true
    }
    Connections {
        target: choice.s
        function onFusionChoiceNeeded(enter: bool) {
            choice.unavailable = false
            choice.scaleChoice = choice.s.hdScale
            choice.open()
            standard.forceActiveFocus()
        }
        function onChanged() { if (!choice.s.connected) choice.close() }
    }
    contentItem: PageFlow {
        id: body
        d: choice.d; inset: 0
        RowLayout {
            PanelTitle { d: choice.d; glyph: "fusion"; text: d.t("选择融合方式","選擇融合方式","Choose a Fusion mode") }
            ZButton { d: choice.d; hint: d.t("取消","取消","Cancel"); glyph: "close"; quiet: true; onClicked: choice.close() }
        }
        ZText {
            d: choice.d; Layout.fillWidth: true; wrap: true; px: 12; muted: true
            text: choice.s.deviceName + "  ·  " + d.t("只为这台设备记住选择。可以在设置中修改。","僅為此裝置記住選擇。可在設定中更改。","Remembered for this device. Change it in Settings.")
        }
        ZButton {
            id: standard
            objectName: "standardFusion"
            d: choice.d; primary: true; glyph: "grid"; Layout.fillWidth: true
            text: d.t("标准融合","標準融合","Standard Fusion")
            onClicked: choice.choose("")
        }
        ZText {
            d: choice.d; Layout.fillWidth: true; wrap: true; muted: true
            text: d.t("保留 Windows 位置。过大的窗口会等比缩小，拖边时两端一起改变大小。","保留 Windows 位置。過大視窗會等比縮小，拖曳邊緣時兩端一起調整尺寸。","Keep windows in place on Windows. Large windows scale to fit. Drag an edge to resize on both devices.")
        }
        Rectangle { Layout.fillWidth: true; height: 1; color: choice.d.line }
        PanelTitle { d: choice.d; glyph: "pc"; text: d.t("高清融合","高畫質融合","HD Fusion") }
        ZText {
            d: choice.d; Layout.fillWidth: true; wrap: true; visible: choice.nativeOnly
            text: d.t("仅有虚拟屏在线。窗口已在该屏幕上，沿用 Windows 的分辨率与缩放。",
                      "僅有虛擬螢幕上線。視窗已在該螢幕上，沿用 Windows 的解析度與縮放。",
                      "Only the virtual display is online. Windows stay on it at the current resolution and scale.")
        }
        ZText {
            d: choice.d; Layout.fillWidth: true; wrap: true; visible: !choice.nativeOnly
            text: d.t("适用的应用及关联弹窗会自动移到虚拟屏，离开 Windows 物理屏。主屏会列出已移动的应用。可逐个排除或全部放回，正常断开时自动恢复。","適用的應用程式及關聯對話框會自動移至虛擬螢幕，離開 Windows 實體螢幕。主螢幕會列出移動清單，可逐一排除或全部還原，正常中斷時自動恢復。","Compatible windows and dialogs move off the physical screen to a virtual display. Windows lists them on the main screen. Exclude individual apps or restore all. Disconnecting normally restores the layout.")
        }
        ZText {
            d: choice.d; visible: !choice.canMove || choice.unavailable
            color: d.warning; wrap: true; Layout.fillWidth: true
            text: choice.unavailable ? d.t("设备或布局已变化，请重新选择。","裝置或佈局已變更，請重新選取。","The device or layout changed. Choose again.")
              : choice.s.layoutLocked ? d.t("Windows 已在本次会话中停止移动。","Windows 已於本次連線中停止移動。","Windows stopped layout changes for this session.")
              : !d.allowed(65536) ? choice.s.hdIssue || d.t("本次没有窗口布局权限。请在设备页选择高清融合并重新连接。",
                                                         "本次沒有視窗佈局權限。請在裝置頁選取高畫質融合並重新連線。",
                                                         "No layout permission. Select HD Fusion in Devices and reconnect.")
              : d.t("没有可用的虚拟显示器。","沒有可用的虛擬顯示器。","No supported virtual display.")
        }
        RowLayout {
            visible: choice.canMove && choice.s.personalControl && !choice.nativeOnly
            Layout.fillWidth: true
            ZText { d: choice.d; text: d.t("虚拟屏缩放","虛擬螢幕縮放","Display scale"); strong: true }
            Item { Layout.fillWidth: true }
            Repeater {
                model: [0,150,200]
                ZButton {
                    required property int modelData
                    d: choice.d; small: true; selected: choice.scaleChoice === modelData
                    text: modelData ? modelData + "%" : d.t("自动","自動","Auto")
                    Accessible.checkable: true; Accessible.checked: selected
                    onClicked: choice.scaleChoice = modelData
                }
            }
        }
        ZText {
            d: choice.d; muted: true; px: 12; wrap: true; Layout.fillWidth: true
            visible: choice.canMove && choice.s.personalControl && !choice.nativeOnly
            text: d.t("自动匹配 Mac 的屏幕密度。仅调整所选虚拟副屏，返回标准融合时还原。选择下方显示器以应用。",
                      "自動符合 Mac 螢幕密度。僅調整所選虛擬副螢幕，返回標準融合時還原。選取下方螢幕以套用。",
                      "Auto matches Mac pixel density. Only the selected virtual display changes. Standard Fusion restores it. Select a display below to apply.")
        }
        Repeater {
            model: choice.canMove ? choice.screens : []
            ColumnLayout {
                id: option
                required property var modelData
                required property int index
                Layout.fillWidth: true; spacing: 5
                ZButton {
                    d: choice.d; glyph: "expand"; Layout.fillWidth: true
                    enabled: !choice.s.layoutDisplay || choice.s.layoutDisplay === option.modelData.display
                    selected: choice.s.fusionTarget === option.modelData.display
                    text: d.t("使用","使用","Use ") + d.screen(option.modelData, option.index)
                    onClicked: choice.choose(option.modelData.display)
                }
                ZText {
                    d: choice.d; muted: true; wrap: true; px: 12; Layout.fillWidth: true
                    text: d.screenStats(option.modelData, true)
                }
            }
        }
    }
}
