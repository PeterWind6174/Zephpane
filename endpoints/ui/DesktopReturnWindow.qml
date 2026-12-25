pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

// This window only controls the return to an ordinary desktop. It never
// represents a Windows consent prompt or asks for a password.
Window {
    id: sheet
    required property Design d
    readonly property var s: d.session
    readonly property string phase: s.desktopState || ""
    readonly property bool ready: phase === "ready"
    readonly property bool locked: phase === "locked"
    readonly property bool automatic: !!s.desktopAutoReturn
    readonly property bool notice: phase === "unavailableNotice"
    readonly property bool unavailable: phase === "unavailable" || notice
    readonly property bool disconnected: locked || unavailable
    readonly property bool returning: phase === "resuming"
    objectName: "desktopReturnWindow"
    transientParent: null
    flags: Qt.Window | Qt.CustomizeWindowHint | Qt.WindowTitleHint | Qt.WindowCloseButtonHint
    title: d.t("桌面恢复","桌面復原","Desktop recovery") + " · Zephpane"
    color: d.panel
    minimumWidth: 490; maximumWidth: 490; width: 490
    minimumHeight: 300; maximumHeight: 300; height: 300
    visible: phase.length > 0
    onClosing: {
        if (phase.length > 0) s.dismissDesktop()
    }
    ColumnLayout {
        id: layout
        anchors { fill: parent; margins: 22 }
        spacing: 14
        RowLayout {
            spacing: 14
            Rectangle {
                implicitWidth: 46; implicitHeight: 46; radius: 13
                color: sheet.ready ? sheet.d.end : sheet.d.active
                Glyph {
                    anchors.centerIn: parent; size: 24
                    ink: sheet.ready ? sheet.d.success : sheet.d.accent
                    name: sheet.ready ? "pc" : sheet.disconnected ? "off" : "pause"
                }
            }
            ColumnLayout {
                Layout.fillWidth: true; spacing: 3
                ZText {
                    d: sheet.d; muted: true; px: 12; Layout.fillWidth: true
                    text: (sheet.s.desktopDevice || "Windows") + "  ·  " +
                          (sheet.s.fusion ? d.t("窗口融合","視窗融合","Fusion") : d.t("整屏控制","整個桌面控制","Desktop"))
                }
                ZText {
                    d: sheet.d; px: 18; strong: true; Layout.fillWidth: true; wrap: true
                    text: sheet.locked ? d.t("Windows 已锁屏","Windows 已鎖定","Windows is locked")
                        : sheet.unavailable ? d.t("Windows 普通桌面暂不可用","Windows 一般桌面暫時無法使用","Windows desktop unavailable")
                        : sheet.ready ? d.t("Windows 桌面已恢复","Windows 桌面已恢復","Windows is back")
                        : sheet.returning ? d.t("正在核对设备权限","正在核對裝置權限","Verifying device access")
                        : d.t("等待 Windows 桌面恢复","等候 Windows 桌面恢復","Waiting for Windows")
                }
            }
        }
        ZText {
            d: sheet.d; Layout.fillWidth: true; Layout.fillHeight: true; wrap: true; muted: true; px: 14
            text: sheet.notice
                ? d.t("连接已结束。请先在 Windows 上返回普通桌面，再从设备列表重新连接。",
                      "連線已結束。請先在 Windows 上回到一般桌面，再從裝置列表重新連線。",
                      "Disconnected. Return to the regular desktop on the PC, then reconnect from Devices.")
                : sheet.unavailable
                ? d.t("请先在 Windows 上返回普通桌面，再点「重新连接」。Zephpane 会重新核对原设备和权限，并打开原来的视图。",
                      "請先在 Windows 上回到一般桌面，再按「重新連線」。Zephpane 會重新核對原裝置與權限，並開啟原來的檢視。",
                      "Return to the regular desktop on the PC, then select Reconnect. Zephpane will verify the same device and permissions before reopening this view.")
                : sheet.locked
                ? d.t("连接已结束。在 Windows 上解锁后，点「重新连接」回到原来的视图。之前的操作不会重发。",
                      "連線已結束。在 Windows 上解鎖後，按「重新連線」回到原來的檢視。之前的操作不會重送。",
                      "Disconnected. Unlock the PC, then select Reconnect to reopen the same view. Earlier input won’t be replayed.")
                : sheet.ready && sheet.s.desktopNeedsReconnect
                ? d.t("继续时会重新连接原设备。之前的输入和传输已停止，画面恢复后请重新选择窗口。",
                      "繼續時會重新連接原裝置。之前的輸入和傳輸已停止，畫面恢復後請重新選擇視窗。",
                      "Reconnect to the same device, then select a window. Previous input and transfers have stopped.")
                : sheet.ready
                ? d.t("之前的输入已清除。画面恢复后，请重新选择窗口。",
                      "之前的輸入已清除。畫面恢復後，請重新選擇視窗。",
                      "Continue to load a fresh view, then select a window. Earlier input has been discarded.")
                : sheet.returning
                ? d.t("正在等待 Windows 重新确认当前桌面和连接。","正在等候 Windows 重新確認目前桌面和連線。","Waiting for Windows to confirm the desktop and connection.")
                : sheet.automatic
                ? d.t("请在 Windows 上处理系统提示。回到桌面后会自动恢复原来的视图，暂停期间的操作不会重发。",
                      "請在 Windows 上處理系統提示。回到桌面後會自動恢復原來的檢視，暫停期間的操作不會重送。",
                      "Respond to any system prompt on the PC. Your view will reopen automatically when Windows returns. Earlier input won’t be replayed.")
                : d.t("Windows 已切换桌面，画面与操作已停止。请处理 Windows 上的提示。连接最多保留两分钟。",
                      "Windows 已切換桌面，畫面與操作已停止。請處理 Windows 上的提示。連線最多保留兩分鐘。",
                      "Windows switched desktops. Video and input have stopped. Respond to any prompt on Windows. This connection can wait for up to two minutes.")
        }
        Rectangle {
            Layout.fillWidth: true; implicitHeight: 60
            radius: sheet.d.controlRadius; color: sheet.d.faint
            ColumnLayout {
                anchors.fill: parent; anchors.margins: 12; spacing: 8
                RowLayout {
                    Layout.fillWidth: true; spacing: 8
                    Glyph {
                        size: 17; ink: sheet.ready ? sheet.d.success : sheet.disconnected ? sheet.d.warning : sheet.d.accent
                        name: sheet.ready ? "tick" : sheet.disconnected ? "info" : "time"
                    }
                    ZText {
                        d: sheet.d; Layout.fillWidth: true; strong: true
                        text: sheet.returning ? d.t("正在确认原设备","正在確認原裝置","Checking the original device")
                            : sheet.disconnected || sheet.s.desktopNeedsReconnect ? d.t("需要重新连接","需要重新連線","Reconnect to continue")
                            : sheet.ready ? d.t("可以恢复原视图","可復原原本檢視","Ready to resume")
                            : d.t("剩余等待时间","剩餘等候時間","Time remaining")
                    }
                    ZText {
                        id: clock
                        objectName: "desktopCountdown"
                        readonly property int seconds: Math.max(0, sheet.s.desktopSeconds || 0)
                        visible: seconds > 0 && !sheet.returning
                        d: sheet.d; px: 14; strong: true
                        color: seconds <= 15 ? d.warning : d.accent
                        text: Math.floor(seconds / 60) + ":" + String(seconds % 60).padStart(2,"0")
                    }
                }
                Rectangle {
                    Layout.fillWidth: true; implicitHeight: 4; visible: clock.visible
                    color: sheet.d.line; radius: 2
                    Rectangle {
                        width: parent.width * Math.min(1, clock.seconds / 120)
                        height: parent.height; radius: 2; color: clock.color
                    }
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true; spacing: 10
            ZButton {
                objectName: "endDesktopWait"; d: sheet.d; danger: !sheet.disconnected
                primary: sheet.notice
                text: sheet.disconnected ? d.t("关闭","關閉","Close")
                                   : d.t("结束连接","結束連線","Disconnect")
                onClicked: sheet.s.dismissDesktop()
            }
            Item { Layout.fillWidth: true }
            ZButton {
                objectName: "resumeDesktop"; d: sheet.d; primary: true; enabled: sheet.ready || sheet.disconnected
                visible: !sheet.notice && !sheet.automatic
                glyph: sheet.ready ? "play" : ""
                text: sheet.returning ? d.t("正在恢复…","正在恢復…","Resuming…")
                    : sheet.disconnected || (sheet.ready && sheet.s.desktopNeedsReconnect) ? d.t("重新连接","重新連線","Reconnect")
                    : !sheet.ready ? d.t("等待桌面恢复","等候桌面恢復","Waiting for desktop")
                    : sheet.s.fusion ? d.t("继续窗口融合","繼續視窗融合","Resume fusion")
                    : d.t("继续整屏控制","繼續整個桌面控制","Resume desktop")
                onClicked: sheet.s.resumeDesktop()
            }
        }
    }
}
