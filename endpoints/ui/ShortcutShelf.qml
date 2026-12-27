pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ZSheet {
    id: shelf
    objectName: "shortcutShelf"
    signal add()
    title: d.t("Mac 快捷应用","Mac 捷徑應用程式","Mac shortcuts")
    glyph: "pin"; preferredWidth: 574
    property string repairing: ""
    property string updating: ""
    readonly property var stale: cards.filter(row => row.outdated && row.repairable).map(row => row.key)
    property var queue: []
    property int batchTotal: 0
    property int batchSaved: 0
    readonly property bool batch: batchTotal > 0
    property bool success: false
    readonly property var s: d.session
    property string message: ""
    property string requested: ""
    readonly property bool connecting: !!s.requestedApp || (s.opening && !s.connected)
    property string removing: ""
    readonly property var cards: {
        if (!shelf.visible) return []
        const rows = s.shortcuts
        if (!requested) return rows
        return rows.filter(x => x.key === requested).concat(rows.filter(x => x.key !== requested))
    }
    property string home: "~/Applications/Zephpane"
    onClosed: {
        queue = []; batchTotal = 0; updating = ""
        message = ""; requested = ""; removing = ""; repairing = ""; success = false
    }
    function updateAll() {
        if (batch || !stale.length || s.creatingShortcut || connecting) return
        removing = ""; repairing = ""; message = ""
        queue = stale.slice()
        batchTotal = queue.length; batchSaved = 0
        nextShortcut()
    }
    function nextShortcut() {
        if (!batch || !visible) return
        while (queue.length) {
            updating = queue[0]
            queue = queue.slice(1)
            if (s.repairShortcut(updating, true)) return
        }
        updating = ""
        success = batchSaved === batchTotal
        message = success
            ? d.t("已更新 %1 个快捷应用。","已更新 %1 個捷徑應用程式。","Updated %1 shortcuts.").arg(batchSaved)
            : d.t("已更新 %1 个，另有 %2 个未能更新，请在访达检查。","已更新 %1 個，另有 %2 個無法更新，請在 Finder 檢查。","%1 updated. Check %2 remaining in Finder.").arg(batchSaved).arg(batchTotal - batchSaved)
        batchTotal = 0
    }
    function showInside(key: string): void {
        if (!s.revealShortcut(key)) {
            success = false
            message = d.t("没有找到本机入口。请尝试重新创建。","找不到本機捷徑。請嘗試重新建立。","Shortcut not found. Try recreating it.")
        }
    }
    function recreate(key: string): void {
        repairing = ""
        success = false
        message = ""
        updating = key
        if (!s.repairShortcut(key)) {
            updating = ""
            message = d.t("无法核对旧入口，已保留原文件。","無法核對舊捷徑，已保留原始檔案。","Could not verify the old shortcut. It was left untouched.")
        }
    }
    function openFor(key: string) {
        requested = key
        removing = ""
        message = ""
        open()
    }
    function run(key: string, direct: bool) {
        success = false
        const result = s.openShortcut(key, direct)
        if (result === "open" || result === "launch" || result === "queued") { close(); return }
        if (result === "pair" || result === "fusion") {
            success = true
            message = d.t("融合就绪后，请点「打开」。","融合就緒後，請按「開啟」。","Select Open once Fusion is ready.")
        } else if (result === "pending") message = d.t("请先完成当前连接。","請先完成目前的連線。","Finish the current connection first.")
        else if (result === "offline") message = d.t("请先在「设备」页连接这台 Windows。","請先在「裝置」頁連線至這台 Windows。","Connect to this Windows PC from Devices first.")
        else if (result === "different") message = d.t("当前连接与创建入口时不一致。可在「应用」中选择当前设备的应用。","目前連線與建立捷徑時不一致。可在「應用程式」中選取目前裝置的程式。","This shortcut uses a different connection. Choose an app from the current device in Apps.")
        else if (result === "missing") message = d.t("找不到这个入口，请重新创建。","找不到此捷徑，請重新建立。","Shortcut missing. Create it again.")
        else message = d.t("应用不可用，请检查融合、启动权限和控制状态。","應用程式不可用，請檢查融合、啟動權限與控制狀態。","App unavailable. Check control, Fusion and launch permissions.")
    }
    Connections {
        target: shelf.s
        function onShortcutFinished(saved: bool) {
            if (!shelf.visible || !shelf.updating) return
            shelf.updating = ""
            if (shelf.batch) {
                if (saved) shelf.batchSaved++
                Qt.callLater(shelf.nextShortcut)
                return
            }
            shelf.success = saved
            shelf.message = saved ? shelf.d.t("快捷应用已更新，可以从 Finder 或 Dock 启动。","捷徑已更新，可從 Finder 或 Dock 啟動。","Shortcut updated. Open it in Finder or from the Dock.")
                : shelf.d.t("未更新入口。请检查应用目录后再试。","未更新捷徑。請檢查應用程式目錄再試。","Check the Applications folder and try again.")
        }
        function onShortcutRequested(key: string) { shelf.openFor(key) }
        function onCodesReady() { if (shelf.visible) shelf.close() }
    }
    ZText {
        d: shelf.d; Layout.fillWidth: true; wrap: true; muted: true
        text: d.t("可将快捷应用拖到 Dock。在「文件 → 文档 → 打开偏好」添加到打开方式后，右键文件选择「应用名 · 电脑名」就能直接打开。",
                  "可將捷徑拖至 Dock。在「檔案 → 文件 → 打開偏好」加入打開方式後，右鍵點選檔案並選擇「應用程式名 · 電腦名」即可打開。",
                  "Drag a launcher to the Dock. To open a file directly, add it to Open With in Files → Documents → File preferences, then choose App · PC in Finder.")
    }
    ZText {
        d: shelf.d; wrap: true; Layout.fillWidth: true; color: shelf.success ? d.success : d.warning
        visible: !!shelf.message; text: shelf.message; Accessible.role: Accessible.AlertMessage
    }
    RowLayout {
        Layout.fillWidth: true; spacing: 10
        visible: shelf.batch || shelf.stale.length > 0
        ZText {
            d: shelf.d; Layout.fillWidth: true; wrap: true; strong: true
            text: shelf.batch
                ? d.t("更新快捷应用 %1 / %2","更新捷徑應用程式 %1 / %2","Updating shortcut %1 / %2").arg(shelf.batchTotal - shelf.queue.length).arg(shelf.batchTotal)
                : d.t("有 %1 个入口可更新，Dock 位置不变。","有 %1 個捷徑可更新，Dock 位置不變。","Update %1 shortcuts and keep their Dock positions.").arg(shelf.stale.length)
        }
        ZButton {
            d: shelf.d; small: true; primary: !shelf.batch
            enabled: shelf.batch || (!shelf.s.creatingShortcut && !shelf.connecting)
            text: shelf.batch ? d.t("停止后续更新","停止後續更新","Stop after this")
                              : d.t("全部更新","全部更新","Update all")
            onClicked: {
                if (!shelf.batch) shelf.updateAll()
                else {
                    shelf.queue = []; shelf.batchTotal = 0; shelf.updating = ""
                    shelf.message = d.t("当前项完成后停止。","目前項目完成後停止。","Stopping after this shortcut.")
                    shelf.success = true
                }
            }
        }
    }
    ZText {
        d: shelf.d; visible: !shelf.cards.length; Layout.fillWidth: true; Layout.preferredHeight: 86
        horizontalAlignment: Text.AlignHCenter; muted: true
        text: d.t("还没有快捷应用","還沒有捷徑應用程式","No shortcuts yet")
    }
    Repeater {
        model: shelf.cards
        Rectangle {
            id: box
            required property var modelData
            enabled: !shelf.batch
            readonly property string token: modelData.key
            readonly property bool removing: shelf.removing === token
            readonly property bool repairing: shelf.repairing === token
            readonly property bool confirm: removing || repairing
            readonly property bool outdated: !!modelData.outdated
            readonly property bool ready: !outdated && !!modelData.exists
            readonly property bool useCurrent: ready && !!modelData.currentChoice && shelf.s.connected && shelf.s.fusion
            readonly property bool direct: shelf.s.connected ? shelf.s.personalControl : !!modelData.direct
            Layout.fillWidth: true; implicitHeight: lines.implicitHeight + 26; radius: 12
            color: shelf.requested === token ? shelf.d.active : shelf.d.canvas
            border.color: shelf.requested === token ? shelf.d.accent : shelf.d.line
            ColumnLayout {
                id: lines
                anchors.fill: parent; anchors.margins: 13; spacing: 8
                RowLayout {
                    Layout.fillWidth: true; spacing: 10
                    Rectangle {
                        implicitHeight: 35; implicitWidth: 35; radius: 9; color: shelf.d.panel
                        Glyph { name: "grid"; ink: shelf.d.accent; anchors.centerIn: parent }
                    }
                    ColumnLayout {
                        Layout.fillWidth: true; Layout.minimumWidth: 0; spacing: 4
                        ZText { d: shelf.d; Layout.fillWidth: true; text: box.modelData.title; strong: true }
                        ZText { d: shelf.d; Layout.fillWidth: true; text: box.modelData.deviceName; muted: true; px: 12 }
                        ZText {
                            d: shelf.d; Layout.fillWidth: true; wrap: true; muted: true; px: 12
                            visible: box.useCurrent
                            text: d.t("同一台电脑，连接方式不同。仅本次使用当前连接，文件打开方式不变。",
                                      "同一部電腦，連線方式不同。僅本次使用目前連線，檔案開啟方式不變。",
                                      "Same PC, different connection. Open here once without changing file associations.")
                        }
                        ZText {
                            d: shelf.d; Layout.fillWidth: true; wrap: true; px: 12; muted: true
                            visible: box.ready && (box.modelData.extensions || []).length > 0
                            text: d.t("打开方式 · ","打開方式 · ","Open With · ") + (box.modelData.extensions || []).join(", ")
                        }
                    }
                    ZButton {
                        d: shelf.d; small: true; glyph: "folder"; quiet: true
                        visible: box.modelData.exists && !box.confirm
                        hint: d.t("在 Finder 中显示","在 Finder 中顯示","Show in Finder")
                        onClicked: shelf.showInside(box.token)
                    }
                    ZButton {
                        d: shelf.d; small: true
                        visible: box.ready || box.confirm || !!box.modelData.repairable
                        enabled: box.confirm || (!shelf.s.creatingShortcut && !shelf.connecting)
                        primary: !box.confirm
                        text: box.confirm ? d.t("取消","取消","Cancel") : shelf.updating === box.token ? d.t("更新中…","更新中…","Updating…")
                              : box.outdated ? d.t("更新","更新","Update")
                              : !box.ready ? d.t("重新创建","重新建立","Recreate")
                              : box.useCurrent ? d.t("用当前连接打开","用目前連線開啟","Open here")
                              : !shelf.s.connected ? (box.direct ? d.t("连接并打开","連線並開啟","Connect & open") : d.t("连接","連線","Connect"))
                              : !shelf.s.fusion ? (box.direct ? d.t("切到融合并打开","切至融合並開啟","Open in Fusion") : d.t("进入融合","進入融合","Enter Fusion"))
                              : d.t("打开","開啟","Open")
                        onClicked: {
                            const cancel = box.confirm
                            shelf.removing = ""; shelf.repairing = ""
                            if (cancel) return
                            if (box.useCurrent) {
                                shelf.success = false
                                if (shelf.s.openShortcutHere(box.token, box.modelData.currentChoice)) shelf.close()
                                else shelf.message = d.t("连接或应用已变化，请重新选择。","連線或應用程式已變更，請重新選取。","The connection or app changed. Select it again.")
                            }
                            else if (box.ready) shelf.run(box.token, box.direct)
                            else if (box.outdated) shelf.repairing = box.token
                            else shelf.recreate(box.token)
                        }
                    }
                    ZButton {
                        d: shelf.d; quiet: !box.confirm; small: true
                        glyph: box.confirm ? "" : "trash"; danger: !box.repairing; primary: box.repairing
                        enabled: !shelf.s.creatingShortcut && !shelf.connecting
                        hint: d.t("移除入口","移除捷徑","Remove shortcut")
                        text: box.repairing ? d.t("确认更新","確認更新","Update")
                            : !box.removing ? "" : box.modelData.exists ? d.t("移到废纸篓","移至垃圾桶","Move to Trash") : d.t("移除记录","移除記錄","Remove")
                        onClicked: {
                            if (box.repairing) { shelf.recreate(box.token); return }
                            shelf.repairing = ""
                            if (!box.removing) { shelf.removing = box.token; return }
                            shelf.success = false
                            if (!shelf.s.removeShortcut(box.token)) shelf.message = d.t("入口文件已改变，未移除。","捷徑檔案已變更，未移除。","The shortcut changed. It was left untouched.")
                            else shelf.message = ""
                            shelf.removing = ""
                        }
                    }
                }
                ZText {
                    d: shelf.d; Layout.fillWidth: true; wrap: true; px: 12
                    visible: !box.ready || box.confirm; color: box.confirm ? d.ink : d.warning
                    text: box.repairing ? d.t("在原位置更新快捷应用。旧入口将移到废纸篓，不改变关联设备。","在原位置更新捷徑。舊捷徑將移至垃圾桶，不變更關聯裝置。","Update in place and move the old launcher to Trash. The device binding stays the same.")
                        : box.removing ? d.t("仅移除 Mac 快捷应用，保留 Windows 上的应用和数据。","只移除 Mac 捷徑，保留 Windows 上的應用程式和資料。","Remove only the Mac shortcut. The Windows app and data are kept.")
                        : box.modelData.typesChanged ? d.t("可更新访达的打开方式，保留 Dock 位置。","可更新 Finder 的開啟方式，保留 Dock 位置。","Refresh Open With in Finder and keep the Dock position.")
                        : box.outdated ? d.t("这个入口由旧版创建，需要更新。","這個捷徑由舊版建立，需要更新。","Created by an earlier version. Update this shortcut.")
                        : box.modelData.repairable ? d.t("未找到本地入口，可重新创建。","找不到本機捷徑，可以重新建立。","The shortcut is missing. You can recreate it.")
                        : d.t("同名文件无法核对。请在 Finder 检查，原文件已保留。","無法核對同名檔案，請在 Finder 檢查。","Check the file in Finder. It could not be verified.")
                }
            }
        }
    }
    actions: [
        ZButton { d: shelf.d; small: true; glyph: "folder"; quiet: true; visible: shelf.cards.length > 0
            text: d.t("打开所在目录","開啟所在資料夾","Open folder"); hint: shelf.home
            onClicked: shelf.showInside("") },
        Item { Layout.fillWidth: true },
        ZButton { d: shelf.d; glyph: "plus"; primary: true; enabled: !shelf.batch && !shelf.s.creatingShortcut
            text: d.t("添加快捷应用","新增捷徑應用程式","Add shortcut")
            onClicked: { shelf.close(); shelf.add() } }
    ]
}
