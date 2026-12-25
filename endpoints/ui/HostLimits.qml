pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ZPopup {
    id: limits
    required property Design d
    signal manageApps()
    signal back(var item, var draft)
    property bool agent: false
    readonly property bool effectiveAgent: agent && (scope & 6) === 6
    property var device: ({})
    property int scope: 0
    property int flags: 1
    readonly property int personal: d.personalRights
    readonly property bool controls: !!(scope & 4)
    readonly property bool launches: (scope & 14) === 14
    readonly property bool files: (scope & 12288) === 12288
    readonly property bool changed: scope !== (Number(device.grants || 0) & personal)
                                    || flags !== Number(device.options || 0)
                                    || effectiveAgent !== !!device.agentAllowed
    readonly property bool valid: !!device.ticket && !!device.personal && !!(scope & 3)
    function review(item: var, draft: var) {
        if (!item.personal || !item.ticket || !d.session.canReview) return
        device = item
        const fallbackScope = Number(item.grants) & personal
        const fallbackFlags = Number(item.options)
        scope = draft && draft.scope !== undefined ? draft.scope : fallbackScope
        flags = draft && draft.flags !== undefined ? draft.flags : fallbackFlags
        agent = draft && draft.agent !== undefined ? !!draft.agent : !!item.agentAllowed
        scroll.contentY = 0
        open()
    }
    function select(bit: int, value: bool) {
        let next = value ? scope | bit : scope & ~bit
        if (!(next & 4)) next &= 3
        if ((next & 6) !== 6) next &= ~(8 | 65536)
        if ((next & 12288) !== 12288) next &= ~2048
        scope = next
        if (!files) flags &= ~(2 | 8 | 16)
        if (!launches || !(scope & 8192)) flags &= ~(4 | 8)
    }
    component Permit: ZToggle {
        required property int bit
        d: limits.d; Layout.fillWidth: true
        on: !!(limits.scope & bit)
        enabled: bit <= 4 || limits.controls
        onUpdateValue: value => limits.select(bit, value)
    }
    component Option: ZToggle {
        required property int bit
        property bool inverted: false
        d: limits.d; Layout.fillWidth: true
        on: inverted ? limits.effectiveAgent && !(limits.flags & bit) : !!(limits.flags & bit)
        enabled: !inverted || limits.effectiveAgent
        onUpdateValue: value => {
            if (value !== inverted) limits.flags |= bit
            else limits.flags &= ~bit
            if (bit === 4 && !value) limits.flags &= ~8
        }
    }
    anchors.centerIn: Overlay.overlay
    width: Math.min(670, parent.width - 40)
    height: Math.min(704, parent.height - 44)
    padding: 22; modal: true; focus: true
    closePolicy: Popup.CloseOnEscape
    onOpened: cancel.forceActiveFocus()
    onClosed: device = ({})
    popupDesign: limits.d
    contentItem: ColumnLayout {
        spacing: 12
        PanelTitle {
            framed: true
            d: limits.d; glyph: "devices"
            text: d.t("高级限制","進階限制","Advanced limits")
        }
        ZText {
            d: limits.d; muted: true; wrap: true; Layout.fillWidth: true
            text: (limits.device.name || "") + "  ·  " +
                  d.t("保存更改会断开这台 Mac，重新连接后生效。",
                      "儲存變更會中斷這部 Mac，重新連線後生效。",
                      "Saving disconnects this Mac. Changes take effect on reconnect.")
        }
        Flickable {
            id: scroll
            Layout.fillWidth: true; Layout.fillHeight: true
            clip: true; contentWidth: width; contentHeight: grid.implicitHeight
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar { }
            GridLayout {
                id: grid
                width: scroll.width - 16
                columns: 2; columnSpacing: 24; rowSpacing: 2; uniformCellWidths: true
                ZText {
                    d: limits.d; strong: true; Layout.columnSpan: 2; Layout.fillWidth: true
                    text: d.t("显示和操作","顯示和操作","Display and input")
                }
                Permit {
                    objectName: "limitDesktop"; bit: 1
                    enabled: !!(limits.scope & 2)
                    text: d.t("整屏桌面","整個桌面","Entire desktop")
                }
                Permit {
                    objectName: "limitFusion"; bit: 2
                    enabled: !!(limits.scope & 1)
                    text: d.t("窗口融合","視窗融合","Window fusion")
                }
                Permit {
                    objectName: "limitInput"; bit: 4
                    text: d.t("键盘和鼠标","鍵盤和滑鼠","Keyboard and mouse")
                }
                Permit {
                    bit: 8; enabled: (limits.scope & 6) === 6
                    text: d.t("启动应用","啟動應用程式","Launch apps")
                }
                Permit {
                    bit: 65536; enabled: (limits.scope & 6) === 6
                    text: d.t("高清融合移动窗口","高畫質融合移動視窗","Move windows for HD")
                }
                Permit { bit: 32768; text: d.t("系统声音","系統聲音","System audio") }
                ZText {
                    d: limits.d; Layout.columnSpan: 2; Layout.fillWidth: true
                    wrap: true; color: d.warning; visible: !limits.controls
                    text: d.t("只看模式仅保留画面。保存时也会关闭 Agent。","僅檢視只保留畫面。儲存時也會關閉 Agent。","View only keeps video and disables Agent access on save.")
                }
                ZText {
                    d: limits.d; strong: true; Layout.columnSpan: 2; Layout.topMargin: 12
                    text: d.t("文件和剪贴板","檔案和剪貼板","Files and clipboard")
                }
                Permit { bit: 512; text: d.t("剪贴板文字","剪貼簿文字","Clipboard text") }
                Permit { bit: 1024; text: d.t("剪贴板图片","剪貼簿圖片","Clipboard images") }
                Permit { objectName: "limitRead"; bit: 4096; text: d.t("从本机读取文件","從本機讀取檔案","Read files from this PC") }
                Permit { bit: 8192; text: d.t("在本机新建文件","在本機新增檔案","Add files on this PC") }
                Permit { objectName: "limitFilePaste"; bit: 2048; enabled: limits.files; text: d.t("剪贴板文件","剪貼簿檔案","Clipboard files") }
                Option { bit: 2; enabled: limits.files; text: d.t("访问用户目录和磁盘","存取使用者目錄和磁碟","Access home and drives") }
                Option { bit: 4; enabled: limits.launches && !!(limits.scope & 8192); text: d.t("打开收到的文档","開啟收到的文件","Open received documents") }
                Option { objectName: "limitWrite"; bit: 8; enabled: limits.files && !!(limits.flags & 4); text: d.t("允许文档写回","允許文件寫回","Write back changes") }
                Option { bit: 16; enabled: limits.files; text: d.t("移至回收站","移至資源回收筒","Move files to Recycle Bin") }
                Permit { objectName: "limitTcp"; bit: 16384; text: d.t("端口转发","連接埠轉送","Port forwarding") }
                ZText {
                    d: limits.d; strong: true; Layout.columnSpan: 2; Layout.topMargin: 12
                    text: d.t("Agent 操作范围","Agent 操作範圍","Agent capabilities")
                }
                ZText {
                    d: limits.d; muted: true; wrap: true; Layout.fillWidth: true; Layout.columnSpan: 2
                    text: (limits.scope & 6) !== 6
                        ? d.t("Agent 需要窗口融合和键鼠权限。保存后将关闭 Agent。","Agent 需要視窗融合和鍵鼠權限。儲存後將關閉 Agent。","Agent access requires fusion and input. Saving will disable the Agent.")
                        : d.t("仅在设备详情允许 Agent 后生效。查询窗口是基础能力。","僅在裝置詳細資料允許 Agent 後生效。查詢視窗是基本能力。","Applies only when Agent access is enabled. Window queries are included.")
                }
                Option { objectName: "limitCapture"; bit: 32; inverted: true; text: d.t("窗口截图","視窗截圖","Window screenshots") }
                Option { bit: 64; inverted: true; text: d.t("模拟键鼠操作","模擬鍵鼠操作","Keyboard and mouse actions") }
                Option { bit: 128; inverted: true; text: d.t("后台运行","背景執行","Run in background") }
            }
        }
        RowLayout {
            Layout.fillWidth: true; spacing: 10
            ZButton {
                d: limits.d; objectName: "limitsReset"
                text: d.t("恢复默认","恢復預設","Reset")
                onClicked: { limits.scope = limits.personal; limits.flags = 15; limits.agent = false }
            }
            ZButton {
                d: limits.d; enabled: !limits.changed && !d.session.busy
                text: d.t("全局应用排除","全域應用程式排除","App exclusions")
                onClicked: { limits.close(); limits.manageApps() }
            }
            Item { Layout.fillWidth: true }
            ZButton {
                d: limits.d; objectName: "limitsBack"; quiet: true
                text: d.t("返回设备权限","返回裝置權限","Back to device")
                enabled: limits.valid && d.session.canReview
                onClicked: {
                    const item = limits.device
                    const draft = { scope: limits.scope, flags: limits.flags, agent: limits.effectiveAgent }
                    limits.close()
                    limits.back(item, draft)
                }
            }
            ZButton {
                id: cancel; d: limits.d; objectName: "limitsCancel"
                text: d.t("取消","取消","Cancel")
                onClicked: limits.close()
            }
            ZButton {
                d: limits.d; primary: true; objectName: "limitsSave"
                text: d.t("保存","儲存","Save")
                enabled: limits.changed && limits.valid && d.session.canReview
                onClicked: {
                    if (limits.d.session.saveDevicePolicy(limits.device.ticket, limits.scope, limits.flags, limits.effectiveAgent))
                        limits.close()
                }
            }
        }
    }
}
