pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ZSheet {
    id: sheet
    objectName: "workspaceSheet"
    required property string deviceId
    required property string cardToken
    property string openedCard: ""
    property string deviceName: ""
    readonly property var s: d.session
    property string target: ""
    property var sets: []
    property var choices: []
    property var picked: []
    property var beforeClear: []
    readonly property string pickedText: d.t("已选 %1 / 12","已選 %1 / 12","%1 / 12 selected").arg(picked.length)
    function selectApps(keys) {
        picked = keys
        beforeClear = []
        if (!picked.length) showOrder = false
    }
    function clearOrUndo() {
        if (picked.length) {
            beforeClear = picked.slice()
            picked = []
        } else selectApps(beforeClear.slice())
    }
    property bool showOrder: false
    property bool updateLayout: false
    readonly property var ordered: showOrder
        ? picked.map(key => choices.find(app => app.key === key)).filter(app => !!app) : []
    function move(index, delta) {
        const dest = index + delta
        if (index < 0 || index >= picked.length || dest < 0 || dest >= picked.length) return
        const copy = picked.slice()
        copy.splice(dest, 0, copy.splice(index, 1)[0])
        picked = copy
        choicesView.positionViewAtIndex(dest, ListView.Contain)
    }
    property string previous: ""
    property string removing: ""
    property bool editing: false
    property string error: ""
    readonly property bool running: !!s.restoringWorkspace
    readonly property var progress: s.workspaceProgress
    readonly property var issues: s.canSaveWorkspace && !target ? s.workspaceIssues : []
    function problem(code) {
        switch (code) {
        case "missing": return d.t("应用目录有变化，请检查共享范围或编辑工作区。","應用程式目錄有變更，請檢查分享範圍或編輯工作區。","Check shared apps or edit the workspace.")
        case "placement": return d.t("窗口已打开，未能放回原位。","視窗已打開，無法放回原位。","Window open, placement incomplete.")
        case "unconfirmed": return d.t("未收到结果，请先确认应用是否已打开。","未收到結果，請先確認應用程式是否已打開。","No reply. Check whether the app opened first.")
        case "track": return d.t("窗口正在运行，暂时没有画面。","視窗正在執行，暫時沒有畫面。","Window found, picture not ready.")
        case "closed": return d.t("所选窗口已关闭，未重新启动。","所選視窗已關閉，未重新啟動。","The selected window closed. It was not reopened.")
        case "pending": return d.t("恢复中断，尚未打开。","還原中斷，尚未打開。","Not opened before restore stopped.")
        default: return d.t("未能启动，请检查应用权限。","未能啟動，請檢查應用程式權限。","Check app launch permissions.")
        }
    }
    title: !editing ? d.t("工作区","工作區","Workspaces") + (target && deviceName ? " · " + deviceName : "") : previous
           ? d.t("编辑工作区","編輯工作區","Edit workspace") : d.t("新建工作区","新增工作區","New workspace")
    glyph: "group"; preferredWidth: 560; minimumBody: 280
    function manage() {
        target = deviceId
        openedCard = cardToken
        reset()
        open()
    }
    function reconcileDevice() {
        if (!visible) return
        if (openedCard !== cardToken) { close(); return }
        if (target === deviceId) return
        // A matching device may now prefer LAN. Replace the rows and
        // their route-specific confirmation tokens together before use.
        if (!openedCard || !target || !deviceId || editing || s.connected || s.opening) {
            close()
            return
        }
        const current = s.workspaces(deviceId)
        if (!current.length) { close(); return }
        target = deviceId
        sets = current
        error = ""
    }
    onDeviceIdChanged: if (visible) Qt.callLater(reconcileDevice)
    onCardTokenChanged: if (visible) Qt.callLater(reconcileDevice)
    function reset() {
        editing = false; error = ""; removing = ""; previous = ""
        sets = s.workspaces(target)
        showOrder = false; updateLayout = false
        choices = []; selectApps([]); query.clear()
    }
    function edit(set) {
        error = ""; removing = ""; editing = true
        previous = set?.name || ""; label.text = previous
        const items = s.workspaceChoices().slice()
        if (set) {
            set.keys.forEach((key, index) => {
                const pos = items.findIndex(app => app.key === key)
                if (pos >= 0 && items[pos].title === set.names[index]) return
                const missing = {key, title: set.names[index], terms: "", missing: true}
                if (pos < 0) items.push(missing)
                else items[pos] = missing
            })
        }
        choices = items
        selectApps(set ? set.keys.slice() : items.filter(x => x.open).map(x => x.key).slice(0, 12))
        showOrder = !!set; updateLayout = false
        query.clear(); label.forceActiveFocus()
    }
    function restore(row) {
        if (target === deviceId && openedCard === cardToken && row.choice &&
                s.restoreWorkspace(row.name, target, row.choice)) close()
        else error = d.t("请检查设备和启动应用权限。","請檢查裝置與啟動權限。","Check the device and app launch access.")
    }
    Connections {
        target: sheet.s
        function onChanged() {
            if (sheet.visible && sheet.editing && !sheet.s.canSaveWorkspace) sheet.close()
        }
        function onWorkspacesChanged() {
            if (sheet.visible && !sheet.running) sheet.reset()
        }
        function onMacScreensChanged() {
            if (!sheet.visible) return
            if (!sheet.editing) sheet.sets = sheet.s.workspaces(sheet.target)
            else if (sheet.updateLayout) {
                sheet.updateLayout = false
                sheet.error = sheet.d.t("显示器已变化。如需更新布局，请重新勾选。","顯示器已變更。如需更新佈局，請重新勾選。","Displays changed. Select Update layout again to save positions.")
            }
        }
    }
    ZText {
        d: sheet.d; Layout.fillWidth: true; wrap: true; muted: true
        text: sheet.running ? d.t("正在恢复「%1」，取消只会停止后续启动。","正在還原「%1」，取消只會停止後續啟動。","Restoring “%1”. Cancel to stop remaining launches.").arg(sheet.s.restoringWorkspace)
            : sheet.editing && sheet.showOrder ? d.t("应用将按此顺序打开。已打开的窗口会直接唤回。","應用程式將依此順序開啟。已開啟的視窗會直接喚回。","Apps open in this order. Existing windows are brought forward.")
            : sheet.editing && !sheet.previous && sheet.choices.some(item => item.open) ?
                d.t("已预选当前打开的应用。点应用可切换选择。","已預選目前開啟的應用程式。點選項目可變更選擇。","Open apps are selected initially. Click an app to toggle it.")
            : sheet.editing ? d.t("选择应用，再调整启动顺序。","選擇應用程式，再調整啟動順序。","Select apps, then adjust their launch order.")
            : sheet.target ? d.t("选择工作区即可连接。连接后可以新建或编辑。","選取工作區即可連線。連線後可以新增或編輯。","Choose a workspace to connect. Create or edit when connected.")
            : sheet.s.canSwitchWorkspace ? d.t("将从整屏切回融合，再按顺序打开应用。","將從整個桌面切回融合，再依序開啟應用程式。","Switch back to Fusion, then open your apps in order.")
            : d.t("一键打开一组应用，复用已打开的窗口。其他窗口保持原样。","一鍵開啟一組應用，重用已開啟的視窗。其他視窗保持原樣。","Open a group of apps, reusing existing windows. Other windows stay as they are.")
    }
    ZText {
        visible: sheet.running
        d: sheet.d; Layout.fillWidth: true; strong: true
        text: !sheet.running ? "" : (!sheet.s.connected ?
              d.t("正在连接…","正在連線…","Connecting…") : sheet.progress.waitingForPicture
                  ? d.t("等待 %1 的画面","等待 %1 的畫面","Waiting for %1 to appear").arg(sheet.progress.app)
                  : sheet.progress.app || "") +
              "   ·   " + (sheet.progress.done + 1) + " / " + sheet.progress.total
    }
    Rectangle {
        visible: sheet.running; Layout.fillWidth: true
        implicitHeight: 5; radius: 2.5; color: sheet.d.line
        Rectangle {
            height: parent.height; radius: parent.radius; color: sheet.d.focus
            width: sheet.running ? parent.width * sheet.progress.done / Math.max(1, sheet.progress.total) : 0
        }
    }
    ZText {
        visible: !!sheet.error
        d: sheet.d; Layout.fillWidth: true; wrap: true; text: sheet.error
    }
    ColumnLayout {
        visible: !sheet.running && !sheet.editing
        Layout.fillWidth: true; spacing: 6
        RowLayout {
            Layout.fillWidth: true; visible: sheet.issues.length > 0
            ZText {
                d: sheet.d; strong: true; Layout.fillWidth: true; color: sheet.d.warning
                text: (sheet.issues[0]?.name || "") + d.t(" · 未完成"," · 未完成"," · Incomplete")
            }
            ZButton {
                d: sheet.d; small: true; quiet: true
                text: d.t("清除提示","清除提示","Dismiss")
                onClicked: sheet.s.clearWorkspaceIssues()
            }
        }
        Repeater {
            model: sheet.issues
            RowLayout {
                id: failure
                required property var modelData
                Layout.fillWidth: true; spacing: 8
                ColumnLayout {
                    Layout.fillWidth: true; spacing: 2
                    ZText { d: sheet.d; Layout.fillWidth: true; strong: true; text: failure.modelData.title }
                    ZText { d: sheet.d; Layout.fillWidth: true; px: 12; wrap: true; muted: true; text: sheet.problem(failure.modelData.reason) }
                }
                ZButton {
                    d: sheet.d; small: true; glyph: "refresh"
                    text: d.t("单独重试","單獨重試","Retry app")
                    onClicked: {
                        if (sheet.s.retryWorkspaceApp(failure.modelData.key)) sheet.close()
                        else sheet.error = d.t("应用或设备已变化，请重新选择。","應用程式或裝置已變更，請重新選擇。","App or device changed. Select it again.")
                    }
                }
            }
        }
        Rectangle { visible: sheet.issues.length > 0; Layout.fillWidth: true; implicitHeight: 1; color: sheet.d.line }
        ZText {
            d: sheet.d; visible: sheet.sets.length === 0
            text: d.t("这台设备还没有工作区","這部裝置還沒有工作區","No workspaces on this device")
            Layout.fillWidth: true; muted: true; horizontalAlignment: Text.AlignHCenter
            Layout.preferredHeight: 116
        }
        Repeater {
            model: sheet.sets
            RowLayout {
                id: entry
                required property var modelData
                Layout.fillWidth: true; spacing: 5
                ColumnLayout {
                    Layout.fillWidth: true; spacing: 3
                    RowLayout {
                        Layout.fillWidth: true; spacing: 6
                        ZText { d: sheet.d; Layout.fillWidth: true; strong: true; text: entry.modelData.name }
                        ZText {
                            d: sheet.d; px: 11; muted: true
                            visible: !!sheet.d.pref.rememberMacFrames && entry.modelData.layoutCount > 0 &&
                                     (!entry.modelData.knownLayout || entry.modelData.layoutCount > 1)
                            text: !entry.modelData.knownLayout ?
                                  d.t("沿用最近布局","沿用最近佈局","Last layout") :
                                  d.t("%1 套布局","%1 套佈局","%1 layouts").arg(entry.modelData.layoutCount)
                        }
                    }
                    ZText {
                        d: sheet.d; Layout.fillWidth: true; px: 12; muted: true
                        text: (sheet.target && entry.modelData.hd ? "HD  ·  " : "") + entry.modelData.names.join(" · ")
                    }
                }
                ZButton {
                    d: sheet.d; small: true; quiet: true; visible: sheet.s.canSaveWorkspace
                    glyph: "prefs"; hint: d.t("编辑","編輯","Edit")
                    onClicked: sheet.edit(entry.modelData)
                }
                ZButton {
                    d: sheet.d; small: true; quiet: true; visible: sheet.s.canSaveWorkspace
                    danger: true; glyph: "trash"; hint: d.t("删除工作区","刪除工作區","Delete workspace")
                    text: sheet.removing === entry.modelData.name ? d.t("确认删除","確認刪除","Delete?") : ""
                    onClicked: {
                        const name = entry.modelData.name
                        if (sheet.removing === name) sheet.s.removeWorkspace(name)
                        else sheet.removing = name
                    }
                }
                ZButton {
                    d: sheet.d; small: true; selected: true
                    text: sheet.target ? d.t("连接并恢复","連線並還原","Connect and restore")
                        : entry.modelData.switchView ? d.t("切到融合并恢复","切到融合並還原","Switch and restore")
                        : d.t("恢复","還原","Restore")
                    onClicked: sheet.restore(entry.modelData)
                }
            }
        }
    }
    ColumnLayout {
        visible: sheet.editing; Layout.fillWidth: true
        ZInput {
            id: label; d: sheet.d; Layout.fillWidth: true; maximumLength: 42
            placeholderText: d.t("工作区名称，如 办公、编程、科研","工作區名稱，如 辦公、程式設計、研究","Name, e.g. Office, Coding, Research")
        }
        RowLayout {
            ZInput {
                visible: !sheet.showOrder
                id: query; d: sheet.d; Layout.fillWidth: true; glyph: "search"
                placeholderText: d.t("搜索可启动的应用","搜尋可啟動的應用程式","Search launchable apps")
            }
            ZText {
                d: sheet.d; Layout.fillWidth: true; strong: true; visible: sheet.showOrder
                text: d.t("启动顺序","啟動順序","Launch order")
            }
            ZText {
                d: sheet.d; strong: true; color: sheet.picked.length ? d.accent : d.quiet
                text: sheet.pickedText
            }
            ZButton {
                d: sheet.d; small: true; glyph: sheet.showOrder ? "grid" : "list"
                enabled: sheet.showOrder || sheet.picked.length > 0
                text: sheet.showOrder ? d.t("选择应用","選取應用程式","Choose apps")
                                      : d.t("启动顺序","啟動順序","Launch order")
                onClicked: { sheet.showOrder = !sheet.showOrder; choicesView.positionViewAtBeginning() }
            }
        }
        ListView {
            id: choicesView; Layout.fillWidth: true; Layout.preferredHeight: 244
            clip: true; spacing: 4
            ScrollBar.vertical: ScrollBar {}
            model: sheet.showOrder ? sheet.ordered : sheet.choices.filter(item => !query.text.trim() ||
                   (item.title + " " + item.terms).toLowerCase().includes(query.text.trim().toLowerCase()))
            delegate: RowLayout {
                id: option
                required property int index
                required property var modelData
                width: choicesView.width - 12; spacing: 4
                ZText {
                    d: sheet.d; visible: sheet.showOrder; muted: true; Layout.preferredWidth: 20
                    text: (option.index + 1).toString()
                }
                ZButton {
                    d: sheet.d; start: true; quiet: true; Layout.fillWidth: true; Layout.minimumWidth: 0
                    text: option.modelData.title + (option.modelData.missing
                        ? d.t(" · 暂不可用"," · 暫不可用"," · Unavailable") : "")
                    selected: sheet.picked.includes(option.modelData.key)
                    applicationIcon: option.modelData.icon || ""
                    glyph: applicationIcon ? "" : "grid"
                    trailingGlyph: selected ? "tick" : ""
                    hint: selected ? d.t("已选择，启动顺序 %1","已選取，啟動順序 %1","Selected, launch order %1")
                                     .arg(sheet.picked.indexOf(option.modelData.key) + 1) : ""
                    Accessible.checkable: true; Accessible.checked: selected
                    enabled: selected || sheet.picked.length < 12
                    onClicked: {
                        sheet.selectApps(selected ? sheet.picked.filter(x => x !== option.modelData.key)
                                                  : sheet.picked.concat([option.modelData.key]))
                    }
                }
                ZButton {
                    d: sheet.d; visible: sheet.showOrder; small: true; quiet: true; glyph: "caretUp"
                    hint: d.t("提前启动","提前啟動","Open earlier"); enabled: option.index > 0
                    onClicked: sheet.move(option.index, -1)
                }
                ZButton {
                    d: sheet.d; visible: sheet.showOrder; small: true; quiet: true; glyph: "down"
                    hint: d.t("延后启动","延後啟動","Open later"); enabled: option.index + 1 < sheet.picked.length
                    onClicked: sheet.move(option.index, 1)
                }
            }
        }
        ZToggle {
            d: sheet.d; Layout.fillWidth: true; visible: !!sheet.previous && !!sheet.d.pref.rememberMacFrames
            text: d.t("更新当前显示器布局","更新目前顯示器佈局","Update this display layout")
            caption: d.t("保存窗口位置和下次连接的融合模式。其他显示器组合的位置不变。","儲存視窗位置與下次連線的融合模式。其他顯示器組合的位置不變。","Save positions and the next fusion mode. Keep positions for other display setups.")
            on: sheet.updateLayout
            onUpdateValue: value => sheet.updateLayout = value
        }
    }
    actions: [
        ZButton {
            d: sheet.d; small: true; quiet: true; objectName: "clearWorkspaceApps"
            visible: sheet.editing && !sheet.showOrder && (sheet.picked.length > 0 || sheet.beforeClear.length > 0)
            text: sheet.picked.length ? d.t("清空选择","清空選擇","Clear selection") : d.t("撤销清空","復原清空","Undo clear")
            onClicked: sheet.clearOrUndo()
        },
        ZButton {
            d: sheet.d; small: true; visible: sheet.running
            text: d.t("停止恢复","停止還原","Stop restoring")
            onClicked: { sheet.s.cancelWorkspace(); sheet.close() }
        },
        Item { Layout.fillWidth: true },
        ZButton {
            d: sheet.d; small: true
            text: sheet.editing ? d.t("取消","取消","Cancel") : d.t("关闭","關閉","Close")
            onClicked: sheet.editing ? sheet.reset() : sheet.close()
        },
        ZButton {
            d: sheet.d; small: true; primary: true; visible: sheet.s.canSaveWorkspace
            enabled: !sheet.editing || (label.text.trim().length > 0 && sheet.picked.length > 0)
            text: sheet.editing ? d.t("保存","儲存","Save") : d.t("新建工作区","新增工作區","New workspace")
            onClicked: {
                if (!sheet.editing) sheet.edit(null)
                else if (!sheet.s.saveWorkspace(label.text, sheet.picked, sheet.previous, sheet.updateLayout))
                    sheet.error = d.t("请检查是否重名，或重新选择应用。最多保存 24 个工作区。","請檢查是否重名，或重新選取應用。最多儲存 24 個工作區。","Check the name and selected apps. Limit of 24 workspaces.")
            }
        }
    ]
}
