pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Popup {
    id: choice
    required property Design d
    readonly property var s: d.session
    readonly property var screens: s.monitors.filter(x => x.virtualScreen)
    readonly property bool canMove: d.allowed(65536) && !s.layoutLocked && screens.length > 0
    property bool unavailable: false
    anchors.centerIn: Overlay.overlay
    width: 524
    height: Math.min(Overlay.overlay.height - 56, body.contentHeight + 38)
    modal: true; focus: true; padding: 20
    closePolicy: Popup.CloseOnEscape
    background: Rectangle { radius: 18; color: choice.d.panel; border.color: choice.d.line }
    function choose(screen: string) {
        if (s.chooseFusion(screen)) close()
        else unavailable = true
    }
    Connections {
        target: choice.s
        function onFusionChoiceNeeded(enter: bool) {
            choice.unavailable = false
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
            d: choice.d; Layout.fillWidth: true; wrap: true
            text: d.t("适用的应用及关联弹窗会自动移到虚拟屏，离开 Windows 物理屏。主屏会列出已移动的应用。可逐个排除或全部放回，正常断开时自动恢复。","適用的應用程式及關聯對話框會自動移至虛擬螢幕，離開 Windows 實體螢幕。主螢幕會列出移動清單，可逐一排除或全部還原，正常中斷時自動恢復。","Compatible windows and dialogs move off the physical screen to a virtual display. Windows lists them on the main screen. Exclude individual apps or restore all. Disconnecting normally restores the layout.")
        }
        ZText {
            d: choice.d; visible: !choice.canMove || choice.unavailable
            color: d.warning; wrap: true; Layout.fillWidth: true
            text: choice.unavailable ? d.t("设备或布局已变化，请重新选择。","裝置或佈局已變更，請重新選取。","The device or layout changed. Choose again.")
              : choice.s.layoutLocked ? d.t("Windows 已在本次会话中停止移动。","Windows 已於本次連線中停止移動。","Windows stopped layout changes for this session.")
              : !d.allowed(65536) ? d.t("下次连接时可在 Windows 勾选「高清融合」。","下次連線時可於 Windows 勾選「高畫質融合」。","Allow HD Fusion in Windows on your next connection.")
              : d.t("没有可用的虚拟显示器。","沒有可用的虛擬顯示器。","No supported virtual display.")
        }
        Repeater {
            model: choice.canMove ? choice.screens : []
            ZButton {
                required property var modelData
                d: choice.d; glyph: "expand"; Layout.fillWidth: true
                enabled: !choice.s.layoutDisplay || choice.s.layoutDisplay === modelData.display
                selected: choice.s.fusionTarget === modelData.display
                text: d.t("使用虚拟屏","使用虛擬螢幕","Use display") + "  " + modelData.display.split("DISPLAY").pop() + "   ·   " + modelData.width + " × " + modelData.height + "   /   " + modelData.dpi + " DPI"
                onClicked: choice.choose(modelData.display)
            }
        }
    }
}
