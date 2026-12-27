pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Rectangle {
    id: pane
    required property Design d
    required property bool host
    required property var center
    readonly property var api: d.session.transfers
    readonly property var info: api.state
    readonly property string path: host ? info.remote : info.local
    readonly property var locations: host && info.locations ? info.locations : []
    readonly property string place: locations.includes(path.split("/")[0]) ? path.split("/")[0] : ""
    readonly property string subpath: place ? path.slice(place.length + 1) : path
    function label(id: string): string {
        if (!host) return "Exchange"
        if (!id) return d.windowsFolder
        return id === "@home" ? d.t("用户目录","使用者目錄","Home") : id.slice(-1) + ":"
    }
    readonly property bool readable: !host || info.download
    readonly property bool canCopy: host ? info.download : info.upload
    readonly property bool personal: !!d.session.sharing.clip.personal && !!info.canRestore
    readonly property bool idle: !info.loading && !info.paused && !center.queueBusy
    property var selected: []
    property string locatedPath: ""
    Timer { id: highlight; interval: 3800; onTriggered: pane.locatedPath = "" }
    property var edit: null
    readonly property var rows: host ? api.remote : api.local
    readonly property bool accepting: !!center.overTarget && center.targetPane === pane &&
                                       !!center.fileDrag?.source.canCopy && !info.loading
    readonly property string copyTitle: host ? d.t("下载到 Mac","下載到 Mac","Copy to Mac") : d.t("发送到 Windows","傳送到 Windows","Copy to Windows")
    function choose(paths: var) {
        selected = paths
        edit = paths.length === 1 ? rows.find(r => r.edit && r.path === paths[0]) || null : null
    }
    function toggle(row: var) {
        choose(selected.includes(row.path) ? selected.filter(p => p !== row.path) : selected.concat(row.path))
    }
    function copySelected(paths: var) {
        if (!canCopy || info.loading || !paths.length) return
        const n = api.copyItems(host, paths)
        if (n === paths.length) {
            choose(selected.filter(p => !paths.includes(p)))
        } else {
            center.toast(n ? d.t("部分项目未加入队列，请查看传输记录。","部分項目未加入佇列，請查看傳輸記錄。","Some items were not queued. Check Transfers.")
                           : d.t("未能复制，请刷新目录后重试。","無法複製，請重新整理目錄後再試。","Could not copy. Refresh both folders and try again."))
        }
    }
    function openItem(item: var) {
        if (info.loading || !item) return
        if (item.folder) visit(item.path)
        else { details.file = item; details.open() }
    }
    function review(item: var) {
        if (!host && item && !item.folder && !d.session.drops.reviewFile(item.path))
            center.toast(d.t("无法读取这份文件，请刷新后重试。","無法讀取這份檔案，請重新整理後再試。","Can’t read this file. Refresh and try again."))
    }
    function visit(where: string) {
        if (api.browse(host,where)) { selected = []; edit = null }
    }
    Connections {
        target: pane.api
        function onLocated(remote: bool, file: string) {
            if (remote !== pane.host || !pane.visible) return
            pane.choose([])
            const index = file ? pane.rows.findIndex(row => row.path === file) : -1
            if (index < 0) {
                pane.center.toast(pane.d.t("当前位置没有找到该项目。","目前位置沒有找到該項目。","Item not found in this folder."))
                return
            }
            pane.locatedPath = file
            highlight.restart()
            entries.positionViewAtIndex(index, ListView.Center)
        }
        function onListsChanged() {
            pane.locatedPath = ""
            pane.center.fileDrag = null
            fileMenu.close()
            details.close()
            pane.choose(pane.selected.filter(p => pane.rows.some(r => r.path === p)))
        }
        function onClosed() {
            pane.center.fileDrag = null
            fileMenu.close()
            details.close()
            locationsSheet.close()
            confirm.close()
            pane.choose([])
        }
    }
    Layout.fillWidth: true; Layout.preferredWidth: 310; Layout.fillHeight: true
    radius: 14; color: d.panel; border.color: d.line
    ColumnLayout {
        anchors.fill: parent; anchors.margins: 13; spacing: 8
        RowLayout {
            Glyph { name: pane.host ? "pc" : "devices"; size: 17; ink: pane.d.accent }
            ZText { d: pane.d; text: pane.host ? "Windows" : "Mac"; strong: true; px: 15; Layout.fillWidth: true }
            ZText {
                d: pane.d; visible: pane.readable && !pane.info.loading; muted: true; px: 11
                readonly property int count: pane.selected.length || entries.count
                text: pane.selected.length ? d.t("已选 ","已選 ","Selected ") + count
                      : count + d.t(" 项"," 項",count === 1 ? " item" : " items")
            }
            ZButton { d: pane.d; glyph: "plus"; small: true; quiet: true
                objectName: pane.host ? "remoteNewFolder" : "localNewFolder"
                visible: pane.host ? pane.info.newFolder : pane.info.download; enabled: pane.idle
                hint: d.t("新建文件夹","新增資料夾","New folder")
                onClicked: action.folder(pane.path) }
            ZButton { d: pane.d; glyph: "refresh"; small: true; quiet: true; enabled: pane.readable && !pane.info.loading
                hint: d.t("刷新","重新整理","Refresh"); onClicked: pane.visit(pane.path) }
        }
        RowLayout {
            Layout.fillWidth: true; spacing: 3
            ZButton {
                d: pane.d; glyph: "up"; small: true; quiet: true
                enabled: pane.readable && !!pane.subpath && !pane.info.loading
                hint: d.t("上级目录","上層目錄","Parent folder")
                onClicked: pane.visit(pane.path.split("/").slice(0,-1).join("/"))
            }
            ZButton {
                id: rootPick
                objectName: pane.host ? "remoteRootLabel" : "localRootLabel"
                d: pane.d; quiet: true; small: true; start: true; trailingGlyph: "down"
                Layout.fillWidth: true; Layout.minimumWidth: 54
                text: pane.label(pane.place) + (pane.subpath ? " / " + pane.subpath : "")
                hint: text; enabled: pane.readable && !pane.info.loading && !pane.info.syncing
                onClicked: locationsSheet.open()
            }
            Rectangle {
                visible: pane.host && !!pane.info.selectedFolder
                color: pane.info.upload && pane.info.download ? pane.d.active : pane.d.faint
                radius: 6; implicitHeight: 21; implicitWidth: status.implicitWidth + 12
                ZText {
                    id: status; d: pane.d; anchors.centerIn: parent; muted: true; px: 11
                    text: !pane.info.download ? d.t("仅新建","僅新增","Add only") : !pane.info.upload ? d.t("只读","唯讀","Read only")
                        : pane.info.writeback ? d.t("读写","讀寫","Read & write") : d.t("可新建","可新增","Add files")
                }
            }
        }
        Rectangle { color: pane.d.line; implicitHeight: 1; Layout.fillWidth: true }
        ListView {
            id: entries
            model: pane.host ? pane.api.remote : pane.api.local
            Layout.fillWidth: true; Layout.fillHeight: true; clip: true; spacing: 1; currentIndex: -1
            ScrollBar.vertical: ScrollBar {}
            ZText {
                d: pane.d; visible: !entries.count && !pane.accepting; muted: true; horizontalAlignment: Text.AlignHCenter
                width: Math.max(20, parent.width-26); anchors.centerIn: parent; wrap: true
                text: !pane.readable ? d.t("仅允许向此目录发送文件","僅允許傳送至此目錄","Upload only. File listing is off.")
                  : pane.info.loading ? d.t("正在读取…","正在讀取…","Loading…")
                  : (pane.host ? pane.info.upload : pane.info.download) ? d.t("目录为空，可从另一栏拖入文件。","目錄空白，可從另一欄拖入檔案。","Empty folder. Drag items here from the other pane.")
                  : pane.place || pane.subpath ? d.t("此文件夹中没有可显示的项目","此資料夾中沒有可顯示的項目","No items to show in this folder")
                  : (pane.host ? d.t("从 Windows 共享条打开目录，添加文件后刷新。","從 Windows 共享列開啟目錄，加入檔案後重新整理。","Open the folder on the Windows sharing bar. Add files and refresh.")
                     : d.t("在 Finder 打开交换目录，添加文件后刷新。","在 Finder 開啟交換目錄，加入檔案後重新整理。","Use Show in Finder to add items, then refresh."))
            }
            delegate: RowLayout {
                id: row
                required property var modelData
                required property int index
                readonly property bool marked: pane.selected.includes(modelData.path)
                width: entries.width-6; height: 36; spacing: 1
                AbstractButton {
                    id: mark
                    objectName: (pane.host ? "remoteMark" : "localMark") + row.index
                    Layout.preferredWidth: 24; Layout.preferredHeight: 34
                    enabled: !pane.info.loading
                    focusPolicy: Qt.StrongFocus
                    Accessible.role: Accessible.CheckBox
                    Accessible.checkable: true
                    Accessible.checked: row.marked
                    Accessible.name: pane.d.t("选择 ","選取 ","Select ") + row.modelData.name
                    Accessible.onPressAction: if (enabled && visible) click()
                    Accessible.onToggleAction: if (enabled && visible) click()
                    Keys.onReturnPressed: click()
                    onClicked: pane.toggle(row.modelData)
                    Rectangle {
                        anchors.centerIn: parent; width: 15; height: 15; radius: 4
                        color: row.marked ? pane.d.focus : pane.d.panel
                        border.color: mark.visualFocus || mark.hovered || row.marked ? pane.d.accent : pane.d.dim
                        Glyph { name: row.marked ? "tick" : ""; size: 12; ink: "white"; anchors.centerIn: parent }
                    }
                }
                ZButton {
                    id: nameButton
                    objectName: (pane.host ? "remoteItem" : "localItem") + row.index
                    d: pane.d; small: true; quiet: true; start: true; Layout.fillWidth: true; Layout.minimumWidth: 24
                    enabled: !pane.info.loading
                    glyph: row.modelData.folder ? "folder" : "doc"
                    selected: row.marked || pane.locatedPath === row.modelData.path; text: row.modelData.name
                    hint: row.modelData.path + (pane.host && pane.info.download
                        ? pane.d.t(" · 拖到 Finder 以复制"," · 拖曳到 Finder 來複製"," · Drag to Finder to copy") : "")
                    detail: row.modelData.folder ? pane.d.t("目录","目錄","Folder") : pane.center.bytes(row.modelData.size)
                    onClicked: pane.openItem(row.modelData)
                    Keys.onSpacePressed: pane.toggle(row.modelData)
                    TapHandler {
                        acceptedButtons: Qt.RightButton
                        onTapped: fileMenu.present(more, row.modelData)
                    }
                    DragHandler {
                        target: null
                        enabled: !pane.info.loading && (!pane.host || pane.info.download)
                        onActiveChanged: {
                            if (active) pane.center.beginFileDrag(pane, row.marked ? pane.selected : [row.modelData.path], centroid.scenePosition)
                        }
                        onCentroidChanged: if (active) pane.center.moveFileDrag(pane, centroid.scenePosition)
                        onGrabChanged: (transition, point) => {
                            if (transition === PointerDevice.UngrabExclusive)
                                pane.center.endFileDrag(pane, point.scenePosition)
                            else if (transition === PointerDevice.CancelGrabExclusive && pane.center.fileDrag?.source === pane)
                                pane.center.fileDrag = null
                        }
                    }
                }
                ZButton {
                    id: more; objectName: (pane.host ? "remoteMore" : "localMore") + row.index
                    d: pane.d; small: true; quiet: true; glyph: "more"; enabled: !pane.info.loading
                    hint: d.t("文件操作","檔案操作","File actions") + " · " + row.modelData.name
                    onClicked: fileMenu.present(more, row.modelData)
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            ZButton {
                d: pane.d; text: pane.copyTitle; small: true; primary: true
                enabled: pane.canCopy && !!pane.selected.length && !pane.info.loading
                onClicked: pane.copySelected(pane.selected)
            }
            ZButton {
                d: pane.d; visible: pane.host && pane.info.recycle; danger: true; small: true
                objectName: pane.host ? "remoteRemoveFile" : ""
                text: d.t("移除…","移除…","Remove…")
                enabled: pane.host && pane.idle && pane.selected.length === 1
                    && pane.api.remote.some(r => !r.folder && r.path === pane.selected[0])
                onClicked: action.removeFile(pane.selected[0])
            }
            ZButton {
                id: writeButton; d: pane.d; visible: !pane.host && pane.info.writeback; small: true
                objectName: pane.host ? "" : "writeBackWindows"
                enabled: pane.selected.length === 1 && !!pane.edit && (!pane.personal ||
                    (pane.idle && !pane.info.syncing && !pane.d.session.paused &&
                     (!pane.d.session.inBackground || pane.d.session.transfersOnly)))
                text: pane.personal ? d.t("写回 Windows","寫回 Windows","Save to Windows") : d.t("写回…","寫回…","Write back…")
                hint: pane.edit ? d.t("备份并更新 %1","備份並更新 %1","Back up and update %1").arg(pane.center.windowsPath(pane.edit.origin)) : ""
                onClicked: {
                    if (!pane.personal) confirm.open()
                    else if (!pane.d.session.documents.saveToWindows(pane.edit.path, pane.edit.origin))
                        pane.center.toast(pane.center.reason(-5))
                }
            }
        }
    }
    Rectangle {
        anchors.fill: parent; visible: pane.accepting
        radius: pane.radius; color: Qt.rgba(pane.d.focus.r, pane.d.focus.g, pane.d.focus.b, .08)
        border.color: pane.d.focus; border.width: 2
    }
    ZSheet {
        id: locationsSheet
        objectName: pane.host ? "fileLocations" : "localLocations"
        d: pane.d; glyph: "folder"; preferredWidth: 372
        title: pane.host ? d.t("Windows 位置","Windows 位置","Windows locations") : d.t("本机位置","本機位置","Mac locations")
        Repeater {
            model: locationsSheet.visible ? [""].concat(Array.from(pane.locations)) : []
            ZButton {
                required property string modelData
                d: pane.d; glyph: "folder"; text: pane.label(modelData)
                selected: pane.place === modelData; trailingGlyph: selected ? "tick" : ""
                Layout.fillWidth: true; start: true; quiet: true
                onClicked: { locationsSheet.close(); pane.visit(modelData) }
            }
        }
        ZButton {
            visible: !pane.host; d: pane.d; start: true; quiet: true; glyph: "expand"; Layout.fillWidth: true
            text: d.t("在访达中打开交换目录","在 Finder 打開交換目錄","Show Exchange in Finder")
            onClicked: { locationsSheet.close(); if (!pane.api.reveal()) pane.center.toast(pane.center.reason(-3)) }
        }
    }
    AnchoredMenu {
        id: fileMenu
        objectName: pane.host ? "remoteFileMenu" : "localFileMenu"
        property ZButton button
        property var item: ({})
        trigger: button || rootPick
        width: pane.d.lang === "en" ? 222 : 192
        modal: true; dim: false
        function present(anchor: ZButton, entry: var) {
            if (visible) { close(); return }
            button = anchor
            item = entry
            open()
        }
        onClosed: { button = null; item = ({}) }
        contentItem: ColumnLayout {
            spacing: 2
            ZText { d: pane.d; muted: true; px: 12; text: fileMenu.item.name || ""; Layout.margins: 7; Layout.fillWidth: true }
            ZButton {
                d: pane.d; small: true; quiet: true; start: true; menuRow: true; Layout.fillWidth: true
                text: fileMenu.item.folder ? d.t("打开文件夹","打開資料夾","Open folder") : d.t("文件详情","檔案資訊","File details")
                glyph: fileMenu.item.folder ? "folder" : "info"
                objectName: pane.host ? "remoteOpenEntry" : "localOpenEntry"
                onClicked: { const item = fileMenu.item; fileMenu.close(); pane.openItem(item) }
            }
            ZButton {
                d: pane.d; small: true; quiet: true; start: true; menuRow: true; Layout.fillWidth: true
                text: pane.copyTitle; glyph: "transfer"; enabled: pane.canCopy
                onClicked: { const path = fileMenu.item.path; fileMenu.close(); pane.copySelected([path]) }
            }
            ZButton {
                d: pane.d; small: true; quiet: true; start: true; menuRow: true; Layout.fillWidth: true
                visible: !pane.host && !fileMenu.item.folder && pane.info.upload && !pane.center.filesOnly
                text: d.t("发送并打开…","傳送並打開…","Send and open…"); glyph: "doc"
                onClicked: { const item = fileMenu.item; fileMenu.close(); pane.review(item) }
            }
            ZButton {
                d: pane.d; small: true; quiet: true; start: true; menuRow: true; Layout.fillWidth: true
                visible: !pane.host && !!fileMenu.item.edit && pane.info.writeback
                enabled: pane.idle && !pane.info.syncing && !pane.d.session.paused
                text: d.t("备份并写回…","備份並寫回…","Back up and update…"); glyph: "edit"
                onClicked: {
                    pane.choose([fileMenu.item.path]); fileMenu.close()
                    if (writeButton.enabled) writeButton.click()
                }
            }
            ZButton {
                d: pane.d; small: true; quiet: true; start: true; menuRow: true; Layout.fillWidth: true
                visible: !pane.host; text: d.t("在访达中显示","在 Finder 中顯示","Show in Finder"); glyph: "expand"
                onClicked: {
                    const path = fileMenu.item.path; fileMenu.close()
                    if (!d.session.drops.revealFile(path)) pane.center.toast(pane.center.reason(-3))
                }
            }
            ZButton {
                d: pane.d; small: true; quiet: true; start: true; menuRow: true; danger: true; Layout.fillWidth: true
                visible: pane.host && pane.info.recycle && !fileMenu.item.folder
                text: d.t("移除…","移除…","Remove…"); glyph: "trash"; enabled: pane.idle
                onClicked: { const path = fileMenu.item.path; fileMenu.close(); action.removeFile(path) }
            }
        }
    }
    ZSheet {
        id: details
        property var file: ({})
        objectName: pane.host ? "remoteFileDetails" : "localFileDetails"
        d: pane.d; title: d.t("文件详情","檔案資訊","File details"); glyph: "doc"
        ZDetail { d: pane.d; label: d.t("文件名","檔名","Name"); value: details.file.name || "" }
        ZDetail { d: pane.d; label: d.t("大小","大小","Size"); value: pane.center.bytes(details.file.size || 0) }
        ZDetail { d: pane.d; label: d.t("位置","位置","Location"); value: (pane.host ? "Windows" : "Mac") + "  ·  " + rootPick.text }
        ZDetail { d: pane.d; label: d.t("原件","原檔","Original"); value: details.file.edit ? pane.center.windowsPath(details.file.origin) : "" }
        actions: [
            ZButton {
                visible: !pane.host && pane.info.upload && !pane.center.filesOnly; d: pane.d
                text: d.t("发送并打开…","傳送並打開…","Send and open…")
                onClicked: { const file = details.file; details.close(); pane.review(file) }
            },
            Item { Layout.fillWidth: true },
            ZButton {
                d: pane.d; primary: true; text: pane.copyTitle; enabled: pane.canCopy && !pane.info.loading
                onClicked: { const path = details.file.path; details.close(); pane.copySelected([path]) }
            }
        ]
        onClosed: file = ({})
    }
    FileAction { id: action; d: pane.d; host: pane.host; center: pane.center }
    ZPopup {
        id: confirm
        anchors.centerIn: Overlay.overlay; parent: Overlay.overlay; modal: true; width: 440; padding: 20
        popupDesign: pane.d
        contentItem: ColumnLayout {
            spacing: 16
            ZText { d: pane.d; px: 16; strong: true; text: d.t("更新 Windows 原文件？","更新 Windows 原檔案？","Update the Windows original?") }
            ZText { d: pane.d; text: pane.edit ? pane.center.windowsPath(pane.edit.origin) : ""; wrap: true; Layout.fillWidth: true }
            ZText { d: pane.d; wrap: true; muted: true; Layout.fillWidth: true
                text: d.t("写回前备份原件。远端版本有变化时，保留两份。","寫回前備份原檔。遠端版本有變更時保留兩份。","Back up the original first. If it changed, keep both versions.") }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                ZButton { d: pane.d; text: d.t("取消","取消","Cancel"); onClicked: confirm.close() }
                ZButton { d: pane.d; enabled: !!pane.edit; text: d.t("备份并写回","備份並寫回","Back up and update"); primary: true
                    onClicked: { if (pane.edit) pane.api.writeBack(pane.edit.path); confirm.close() } }
            }
        }
    }
}
