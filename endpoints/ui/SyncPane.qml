pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ColumnLayout {
    id: panel
    required property Design d
    required property var center
    readonly property var api: d.session.transfers
    readonly property var info: api.state
    readonly property var plan: api.syncState
    readonly property string phase: plan.phase ?? ""
    readonly property bool ready: phase === "ready"
    readonly property bool busy: phase === "applying" || phase === "scanning"
    readonly property bool idle: !info.active && !info.loading && !info.paused && !info.pending
    readonly property string summary: "→ Windows  " + (plan.up ?? 0) + "     → Mac  " + (plan.down ?? 0) + "    ·    " + center.bytes(plan.bytes ?? 0)
    spacing: 11
    function error(): void { center.toast(d.t("请等待队列完成后重新比较","請等候佇列完成後重新比較","Wait for the queue and compare again")) }
    function preset(code: int): void {
        if (!api.selectAdditions(plan.token,code)) error()
    }
    function describe(): string {
        if (!info.open || !info.compare) return d.t("当前连接不支持比较","目前連線不支援比較","Folder comparison is unavailable")
        if (phase === "error") return center.reason(plan.error)
        if (phase === "conflict") return d.t("目标已更改，保留两份并停止","目標已變更，保留兩份並停止","Destination changed. Kept both and stopped.")
        if (phase === "done") return d.t("同步完成","同步完成","Sync complete")
        if (phase === "applying") return info.paused ? d.t("已暂停","已暫停","Paused") : d.t("正在同步","正在同步","Syncing")
        if (phase === "scanning") return d.t("正在比较文件内容…","正在比較檔案內容…","Comparing file contents…")
        if (ready) return d.t("没有待同步的差异","沒有待同步的差異","No changes to sync")
        return d.t("同步两边当前打开的目录","同步兩邊目前開啟的目錄","Sync the two open folders")
    }
    function detail(): string {
        if (phase === "conflict") return plan.copy ?? ""
        if (phase === "error" || phase === "done") return d.t("已完成 ","已完成 ","Completed ") + (plan.done ?? 0) + " / " + (plan.count ?? 0)
        if (busy) return (phase === "applying" ? plan.done + " / " + plan.count + "   " : "") + (info.name || "SHA-256")
        return d.t("先按 SHA-256 比较，再确认要复制的项目。不会删除文件。","先按 SHA-256 比較，再確認要複製的項目。不會刪除檔案。","Compare with SHA-256, then confirm what to copy. Files are never deleted.")
    }
    RowLayout {
        Layout.fillWidth: true
        PanelTitle { d: panel.d; glyph: "transfer"; text: d.t("目录同步","目錄同步","Folder sync") }
        ZButton { d: panel.d; small: true; text: d.t("返回文件","返回檔案","Back to files")
            onClicked: panel.center.tab = 0 }
        ZButton { d: panel.d; visible: !panel.busy; primary: !panel.ready; small: true; glyph: "refresh"
            objectName: "compareFolders"; enabled: panel.info.compare && panel.info.open && panel.idle
            text: panel.phase ? d.t("重新比较","重新比較","Compare again") : d.t("比较","比較","Compare")
            onClicked: if (!panel.api.compareFolders()) panel.error() }
        ZButton { d: panel.d; visible: panel.busy; small: true; danger: true; text: d.t("停止","停止","Stop")
            onClicked: panel.api.cancel() }
        ZButton { d: panel.d; visible: panel.busy; small: true
            text: panel.info.paused ? d.t("继续","繼續","Resume") : d.t("暂停","暫停","Pause")
            onClicked: panel.api.pause(!panel.info.paused) }
    }
    RowLayout {
        Layout.fillWidth: true
        spacing: 18
        Repeater {
            model: ["Mac", "Windows"]
            ZText {
                required property string modelData
                required property int index
                d: panel.d; px: 12; muted: true; Layout.fillWidth: true; Layout.preferredWidth: 260; elide: Text.ElideMiddle
                text: modelData + "  /  " + (index ? panel.d.windowsFolder : "Exchange") + ((index ? panel.info.remote : panel.info.local) ? " / " + (index ? panel.info.remote : panel.info.local) : "")
            }
        }
    }
    RowLayout {
        visible: panel.ready
        ZText { d: panel.d; px: 12; muted: true; text: d.t("只选新增","只選新增","Select new"); Layout.fillWidth: true }
        ZButton { d: panel.d; small: true; text: d.t("清空选择","清空選擇","Clear"); onClicked: panel.preset(0) }
        ZButton { d: panel.d; small: true; text: "→ Mac"; onClicked: panel.preset(2) }
        ZButton { d: panel.d; small: true; text: "→ Windows"; visible: panel.info.upload; onClicked: panel.preset(1) }
        ZButton { d: panel.d; small: true; text: d.t("双向","雙向","Both"); visible: panel.info.upload; onClicked: panel.preset(3) }
    }
    Rectangle {
        radius: 14; color: panel.d.panel; border.color: panel.d.line
        Layout.fillWidth: true; Layout.fillHeight: true
        Popup {
            id: confirm
            property string token: ""
            parent: Overlay.overlay; anchors.centerIn: Overlay.overlay; modal: true; width: 448; padding: 21
            background: Rectangle { color: panel.d.panel; radius: 16; border.color: panel.d.line }
            contentItem: ColumnLayout {
                spacing: 13
                ZText { d: panel.d; px: 16; strong: true; text: d.t("同步所选项目？","同步所選項目？","Sync selected items?") }
                ZText { d: panel.d; text: panel.summary; Layout.fillWidth: true }
                ZText { d: panel.d; color: d.warning; visible: !!panel.plan.replace; wrap: true; Layout.fillWidth: true
                    text: d.t("将备份并替换 %1 个现有文件","將備份並取代 %1 個現有檔案","Back up and replace existing files · %1").arg(panel.plan.replace ?? 0) }
                ZText { d: panel.d; muted: true; wrap: true; Layout.fillWidth: true
                    text: d.t("若源文件改变则停止。目标改变时保留两份。已完成的项目会保留。","若來源檔變更則停止。目標變更時保留兩份。已完成的項目會保留。","Stop if a source changes. Keep both copies if the destination changed. Completed items stay in place.") }
                RowLayout {
                    Layout.alignment: Qt.AlignRight
                    ZButton { d: panel.d; text: d.t("取消","取消","Cancel"); onClicked: confirm.close() }
                    ZButton { d: panel.d; primary: true; objectName: "commitFolders"; enabled: panel.ready && confirm.token === panel.plan.token
                        text: panel.plan.replace ? d.t("备份并替换","備份並取代","Back up and replace") : d.t("开始同步","開始同步","Start sync")
                        onClicked: { if (!panel.api.applySync(confirm.token,!!panel.plan.replace)) panel.error(); confirm.close() } }
                }
            }
        }
        ListView {
            id: changes
            objectName: "syncChanges"
            anchors.fill: parent; anchors.margins: 9
            visible: panel.ready && count > 0
            model: panel.plan.rows ?? []
            currentIndex: -1; clip: true
            ScrollBar.vertical: ScrollBar {}
            delegate: Item {
                id: row
                required property int index
                required property var modelData
                readonly property var r: modelData
                readonly property bool allowed: r.upload || r.download
                width: changes.width
                height: 59
                RowLayout {
                    anchors.fill: parent; anchors.leftMargin: 7; anchors.rightMargin: 10; spacing: 8
                    Item {
                        implicitWidth: 16; implicitHeight: 16
                        Glyph { name: row.r.folder ? "folder" : "doc"; size: 16; ink: row.r.blocked ? panel.d.danger : panel.d.accent
                            visible: row.y - changes.contentY >= -18 && row.y - changes.contentY + 39 <= changes.height }
                    }
                    ColumnLayout {
                        Layout.fillWidth: true; spacing: 3
                        ZText { d: panel.d; text: row.r.name; strong: true; Layout.fillWidth: true; elide: Text.ElideMiddle
                            ToolTip.visible: hover.hovered && truncated
                            ToolTip.text: row.r.name; HoverHandler { id: hover } }
                        ZText { d: panel.d; muted: true; px: 11; Layout.fillWidth: true
                            color: row.r.replace || row.r.blocked ? d.warning : d.quiet
                            text: row.r.blocked ? d.t("名称或类型冲突","名稱或類型衝突","Name or type conflict")
                              : row.r.replace ? "Mac  " + row.r.mac + "    Windows  " + row.r.windows
                              : (row.r.localSize < 0 ? d.t("仅 Windows","僅 Windows","Windows only") : d.t("仅 Mac","僅 Mac","Mac only"))
                                + (row.r.folder ? "" : "   ·   " + panel.center.bytes(Math.max(row.r.localSize,row.r.remoteSize))) }
                    }
                    ZText { d: panel.d; px: 12; muted: true; visible: !row.allowed
                        text: row.r.blocked ? d.t("跳过","略過","Skipped") : d.t("没有写入权限","沒有寫入權限","Read only") }
                    ZChoice {
                        d: panel.d; visible: row.allowed; current: row.r.choice
                        options: [[0,d.t("跳过","略過","Skip")]].concat(row.r.download ? [[2,"→ Mac"]] : []).concat(row.r.upload ? [[1,"→ Windows"]] : [])
                        onPicked: value => {
                            const offset = changes.contentY
                            if (!panel.api.chooseSync(panel.plan.token,row.index,value)) panel.error()
                            changes.contentY = offset
                        }
                    }
                }
                Rectangle { anchors.bottom: parent.bottom; color: panel.d.line; width: parent.width; height: 1 }
            }
        }
        ColumnLayout {
            anchors.centerIn: parent; width: Math.max(20, parent.width-48); spacing: 10
            visible: !changes.visible
            ZText { d: panel.d; px: 16; strong: true; Layout.fillWidth: true; horizontalAlignment: Text.AlignHCenter
                color: panel.phase === "error" ? d.danger : panel.phase === "done" ? d.success : d.ink
                text: panel.describe(); wrap: true }
            ZText { d: panel.d; muted: true; horizontalAlignment: Text.AlignHCenter; Layout.fillWidth: true; wrap: true
                text: panel.detail(); maximumLineCount: 3 }
        }
    }
    ZText { d: panel.d; visible: panel.ready; px: 12; muted: true; Layout.fillWidth: true
        text: d.t("相同 ","相同 ","Identical ") + (panel.plan.same ?? 0) + d.t("   排除 ","   排除 ","   Excluded ") + (panel.plan.excluded ?? 0) +
            d.t("   受限 ","   受限 ","   Restricted ") + (panel.plan.blocked ?? 0) +
            d.t("   同名差异默认跳过 · 不删除","   同名差異預設略過 · 不刪除","   Differences skipped by default · No deletions") }
    RowLayout {
        visible: panel.ready
        ZText { d: panel.d; Layout.fillWidth: true; strong: true; text: panel.summary }
        ZButton { d: panel.d; primary: true; enabled: panel.plan.count > 0 && panel.idle
            objectName: "applySync"
            text: d.t("确认同步…","確認同步…","Review…")
            onClicked: { confirm.token = panel.plan.token; confirm.open() } }
    }
}
