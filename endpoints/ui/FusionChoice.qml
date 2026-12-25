pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ZPopup {
    id: choice
    objectName: "fusionChoice"
    required property Design d
    readonly property var s: d.session
    readonly property var screens: s.monitors.filter(x => x.virtualScreen && (!x.primary || x.nativeCanvas))
    readonly property bool nativeOnly: screens.length === 1 && !!screens[0].nativeCanvas
    readonly property bool canMove: d.allowed(65536) && !s.layoutLocked && screens.length > 0
    readonly property var picked: screens.find(screen => signature(screen) === selected)
    readonly property bool permitted: canMove && !!picked && (!s.layoutDisplay || s.layoutDisplay === picked.display)
    property int scaleChoice: 0
    property string selected: ""
    property bool unavailable: false
    signal presenting()
    signal checkConnection()
    anchors.centerIn: Overlay.overlay
    width: Math.min(562, (Overlay.overlay?.width || 600) - 36)
    height: Math.min((Overlay.overlay?.height || 590) - 42, 548, Math.max(352, body.contentHeight + 139))
    modal: true; focus: true; padding: 22
    closePolicy: Popup.CloseOnEscape
    popupDesign: choice.d
    function signature(screen): string {
        return JSON.stringify([screen.display, screen.virtualKey || "", !!screen.nativeCanvas])
    }
    function choose(screen: string) {
        if (s.chooseFusion(screen, scaleChoice)) close()
        else unavailable = true
    }
    Connections {
        target: choice.s
        function onFusionChoiceNeeded(enter: bool) {
            if (choice.visible) return
            choice.unavailable = false
            choice.scaleChoice = choice.s.hdScale
            const saved = choice.s.layoutDisplay || choice.s.fusionTarget
            const active = choice.screens.find(x => x.display === saved)
            choice.selected = active ? choice.signature(active) :
                choice.screens.length === 1 ? choice.signature(choice.screens[0]) : ""
            choice.presenting()
            choice.open()
            body.cancelFlick()
            body.contentY = 0
            cancel.forceActiveFocus()
        }
        function onChanged() { if (!choice.s.connected || choice.s.secureDesktop) choice.close() }
    }
    contentItem: ColumnLayout {
        spacing: 14
        PanelTitle {
            framed: true
            d: choice.d; glyph: "fusion"; text: d.t("高清融合","高畫質融合","HD Fusion")
            ZButton { d: choice.d; hint: d.t("关闭","關閉","Close"); glyph: "close"; small: true; quiet: true; onClicked: choice.close() }
        }
        PageFlow {
            id: body
            d: choice.d; inset: 1
            Layout.fillWidth: true; Layout.fillHeight: true
            ZText {
                d: choice.d; Layout.fillWidth: true; wrap: true; muted: true
                text: choice.nativeOnly ?
                    d.t("仅虚拟屏在线。保持 Windows 当前分辨率与缩放。","僅虛擬螢幕上線。沿用 Windows 的解析度與縮放。","Only the virtual display is online. Its resolution and scale stay unchanged.") :
                    d.t("选择虚拟副屏，让文字和控件适配 Mac 的显示比例。断开时还原窗口与屏幕设置。",
                        "選擇虛擬副螢幕以配合 Mac 的顯示比例。中斷時還原視窗與顯示設定。",
                        "Choose a virtual display to match your Mac. Windows and display settings are restored on disconnect.")
            }
            Repeater {
                model: choice.screens
                delegate: Button {
                    id: target
                    required property var modelData
                    required property int index
                    objectName: "hdDisplay" + index
                    Layout.fillWidth: true
                    implicitHeight: Math.max(78, details.implicitHeight + 20)
                    leftPadding: 10; rightPadding: 16
                    enabled: choice.canMove && (!choice.s.layoutDisplay || choice.s.layoutDisplay === modelData.display)
                    opacity: enabled ? 1 : .65
                    hoverEnabled: true
                    readonly property bool selected: choice.selected === choice.signature(modelData)
                    Accessible.checkable: true
                    Accessible.checked: selected
                    Accessible.name: choice.d.screen(modelData, index) + "  " + choice.d.screenStats(modelData, false)
                    background: Rectangle {
                        radius: 12; border.width: target.visualFocus ? 2 : 1
                        color: target.selected ? choice.d.active : target.hovered ? choice.d.hoverColor : choice.d.panel
                        border.color: target.selected || target.visualFocus ? choice.d.accent : choice.d.line
                    }
                    contentItem: RowLayout {
                        spacing: 10
                        DeviceArt { Layout.preferredWidth: 62; Layout.preferredHeight: 44 }
                        ColumnLayout {
                            id: details
                            spacing: 4; Layout.fillWidth: true; Layout.minimumWidth: 0
                            ZText { d: choice.d; strong: true; Layout.fillWidth: true; text: d.screen(target.modelData, target.index) }
                            ZText { d: choice.d; muted: true; wrap: true; px: 12; Layout.fillWidth: true; text: d.screenStats(target.modelData, false) }
                        }
                        Rectangle {
                            implicitWidth: 19; implicitHeight: 19; radius: 10
                            color: target.selected ? choice.d.accent : "transparent"
                            border.color: target.selected ? choice.d.accent : choice.d.dim
                            Glyph { anchors.centerIn: parent; name: "tick"; size: 14; visible: target.selected; ink: choice.d.panel }
                        }
                    }
                    onClicked: { choice.selected = choice.signature(modelData); choice.unavailable = false }
                }
            }
            RowLayout {
                visible: choice.canMove && choice.s.personalControl && !choice.nativeOnly
                Layout.fillWidth: true; spacing: 16
                ZText { d: choice.d; text: d.t("虚拟屏缩放","虛擬螢幕縮放","Display scale"); strong: true }
                ZChoice {
                    d: choice.d; Layout.fillWidth: true; spread: true; current: choice.scaleChoice
                    options: [[0,d.t("自动","自動","Auto")],[125,"125%"],[150,"150%"],[175,"175%"],[200,"200%"]]
                    onPicked: value => choice.scaleChoice = value
                }
            }
            ZText {
                d: choice.d; wrap: true; px: 12; Layout.fillWidth: true
                visible: !!text
                color: choice.permitted && !choice.unavailable ? d.quiet : d.warning
                text: choice.unavailable || (choice.canMove && choice.selected && !choice.picked) ?
                        d.t("设备或布局已变化，请重新选择。","裝置或佈局已變更，請重新選取。","The display or layout changed. Choose again.") :
                      choice.s.layoutLocked ? d.t("Windows 已在本次会话中停止移动。","Windows 已於本次連線中停止移動。","Windows stopped layout changes for this session.") :
                      !d.allowed(65536) ? choice.s.hdIssue || d.t("本次没有窗口布局权限。请在设备页选择高清融合并重新连接。","本次沒有視窗佈局權限。請在裝置頁選取高畫質融合並重新連線。","No layout permission. Select HD Fusion in Devices and reconnect.") :
                      !choice.screens.length ? d.t("未找到在线的虚拟副屏。请在 Windows 显示设置里确认副屏已扩展。","未找到虛擬副螢幕。請確認 Windows 已延伸顯示。","No virtual display found. Check that Windows extends the desktop to it.") :
                      !choice.permitted ? d.t("请选择一块虚拟屏。","請選擇一部虛擬螢幕。","Select a virtual display.") :
                      choice.nativeOnly ? "" : d.t("只调整选中的虚拟副屏。Windows 主屏会列出已移动的应用。","僅調整所選虛擬副螢幕。Windows 主螢幕會列出已移動的應用程式。","Only the selected display changes. A list of moved apps appears on the primary display.")
            }
            Rectangle { Layout.fillWidth: true; height: 1; color: choice.d.line }
            RowLayout {
                Layout.fillWidth: true
                ZButton {
                    id: standard; d: choice.d
                    objectName: "standardFusion"; glyph: "pc"; quiet: true
                    text: d.t("标准融合","標準融合","Standard Fusion")
                    onClicked: choice.choose("")
                }
                ZText {
                    d: choice.d; Layout.fillWidth: true; wrap: true; muted: true; px: 12
                    text: d.t("保留窗口在 Windows 上的原始位置。","保留視窗在 Windows 上的原始位置。","Keep the original placement on Windows.")
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            ZText { d: choice.d; Layout.fillWidth: true; muted: true; px: 12; text: choice.s.deviceName }
            ZButton { id: cancel; d: choice.d; text: d.t("取消","取消","Cancel"); onClicked: choice.close() }
            ZButton {
                d: choice.d; objectName: "applyHdFusion"; primary: true
                text: choice.canMove ? d.t("使用高清融合","使用高畫質融合","Use HD Fusion") : d.t("连接体检","連線健檢","Check connection")
                enabled: !choice.canMove || choice.permitted
                property string identity
                onPressed: identity = choice.selected
                onClicked: {
                    if (!choice.canMove) choice.checkConnection()
                    else if (choice.permitted && choice.selected === identity) choice.choose(choice.picked.display)
                }
            }
        }
    }
}
