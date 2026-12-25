pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ZSheet {
    id: shelf
    signal add()
    title: d.t("Mac 快捷应用","Mac 捷徑應用程式","Mac shortcuts")
    glyph: "pin"; preferredWidth: 574
    property string repairing: ""
    property string updating: ""
    property bool success: false
    readonly property var s: d.session
    property string message: ""
    property string requested: ""
    property bool connecting: false
    property string removing: ""
    readonly property var cards: {
        const rows = s.shortcuts
        if (!requested) return rows
        return rows.filter(x => x.key === requested).concat(rows.filter(x => x.key !== requested))
    }
    property string home: "~/Applications/Zephpane"
    onClosed: { connecting = false; message = ""; requested = ""; removing = ""; repairing = ""; updating = ""; success = false }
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
    function run(key: string) {
        success = false
        const result = s.openShortcut(key)
        if (result === "open" || result === "launch") { close(); return }
        if (result === "pair") {
            connecting = true
            message = d.t("正在连接，连接后可点「打开」。","正在連線，連線後可按「開啟」。","Connecting. Select Open when ready.")
        }
        else if (result === "pending") message = d.t("请先完成当前连接。","請先完成目前的連線。","Finish the current connection first.")
        else if (result === "offline") message = d.t("请先在「设备」页连接这台 Windows。","請先在「裝置」頁連線至這台 Windows。","Connect to this Windows PC from Devices first.")
        else if (result === "fusion") message = d.t("正在进入融合。应用列表就绪后即可打开。","正在進入融合。應用清單就緒後即可開啟。","Entering Fusion. Open the app once the list is ready.")
        else if (result === "different") message = d.t("当前连接的是另一台设备。","目前連線至另一台裝置。","A different device is connected.")
        else if (result === "missing") message = d.t("找不到这个入口，请重新创建。","找不到此捷徑，請重新建立。","Shortcut missing. Create it again.")
        else message = d.t("应用不可用，请检查融合、启动权限和控制状态。","應用程式不可用，請檢查融合、啟動權限與控制狀態。","App unavailable. Check control, Fusion and launch permissions.")
    }
    Connections {
        target: shelf.s
        function onShortcutFinished(saved: bool) {
            if (!shelf.visible || !shelf.updating) return
            shelf.updating = ""
            shelf.success = saved
            shelf.message = saved ? shelf.d.t("快捷应用已更新，可以从 Finder 或 Dock 启动。","捷徑已更新，可從 Finder 或 Dock 啟動。","Shortcut updated. Open it in Finder or from the Dock.")
                : shelf.d.t("未更新入口。请检查应用目录后再试。","未更新捷徑。請檢查應用程式目錄再試。","Check the Applications folder and try again.")
        }
        function onShortcutRequested(key: string) { shelf.openFor(key) }
        function onCodesReady() { if (shelf.visible) shelf.close() }
        function onChanged() {
            if (!shelf.visible || !shelf.connecting) return
            if (!shelf.s.busy || (!shelf.s.connected && !shelf.s.opening)) {
                shelf.connecting = false
                shelf.message = shelf.d.notice
            } else if (shelf.s.connected) {
                shelf.connecting = false
                shelf.message = ""
            }
        }
    }
    ZText {
        d: shelf.d; Layout.fillWidth: true; wrap: true; muted: true
        text: d.t("可将入口拖到 Dock。打开时会核对设备和权限。","可以將捷徑拖至 Dock。開啟時會核對裝置與權限。","Drag a shortcut to the Dock. The device and access are checked on launch.")
    }
    ZText {
        d: shelf.d; wrap: true; Layout.fillWidth: true; color: shelf.success ? d.success : d.warning
        visible: !!shelf.message; text: shelf.message; Accessible.role: Accessible.AlertMessage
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
            readonly property string token: modelData.key
            readonly property bool removing: shelf.removing === token
            readonly property bool repairing: shelf.repairing === token
            readonly property bool confirm: removing || repairing
            readonly property bool outdated: !!modelData.outdated
            readonly property bool ready: !outdated && !!modelData.exists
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
                              : !box.ready ? d.t("重新创建","重新建立","Recreate")
                              : !shelf.s.connected ? d.t("连接","連線","Connect") : !shelf.s.fusion ? d.t("进入融合","進入融合","Enter Fusion") : d.t("打开","開啟","Open")
                        onClicked: {
                            const cancel = box.confirm
                            shelf.removing = ""; shelf.repairing = ""
                            if (cancel) return
                            if (box.ready) shelf.run(box.token)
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
        ZButton { d: shelf.d; glyph: "plus"; primary: true
            text: d.t("添加快捷应用","新增捷徑應用程式","Add shortcut")
            onClicked: { shelf.close(); shelf.add() } }
    ]
}
