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
    readonly property bool idle: !info.loading && !info.active && !info.pending && !info.paused && !info.mutating
    property var selected: []
    property var edit: null
    function toggle(row: var) {
        if (selected.includes(row.path)) {
            selected = selected.filter(p => p !== row.path)
            edit = null
        } else {
            selected = selected.concat(row.path)
            edit = row.edit ? row : null
        }
    }
    function visit(where: string) {
        if (api.browse(host,where)) { selected = []; edit = null }
    }
    Connections {
        target: pane.api
        function onListsChanged() {
            const rows = pane.host ? pane.api.remote : pane.api.local
            pane.selected = pane.selected.filter(p => rows.some(r => r.path === p))
            pane.edit = rows.find(r => r.edit && pane.selected.includes(r.path)) || null
        }
    }
    Layout.fillWidth: true; Layout.preferredWidth: 310; Layout.fillHeight: true
    radius: 14; color: d.panel; border.color: d.line
    ColumnLayout {
        anchors.fill: parent; anchors.margins: 13; spacing: 8
        RowLayout {
            Glyph { name: pane.host ? "pc" : "devices"; size: 17; ink: pane.d.accent }
            ZText { d: pane.d; text: pane.host ? "Windows" : "Mac"; strong: true; px: 15; Layout.fillWidth: true }
            ZText { d: pane.d; visible: pane.host && pane.info.selectedFolder; muted: true; px: 11
                text: !pane.info.download ? d.t("仅新建","僅新增","Create only") : !pane.info.upload ? d.t("只读","唯讀","Read only")
                    : pane.info.writeback ? d.t("读写","讀寫","Read & write") : d.t("可新建","可新增","Add files") }
            ZButton { d: pane.d; glyph: "plus"; small: true; quiet: true
                objectName: pane.host ? "remoteNewFolder" : "localNewFolder"
                visible: pane.host ? pane.info.newFolder : pane.info.download; enabled: pane.idle
                hint: d.t("新建文件夹","新增資料夾","New folder")
                onClicked: action.folder(pane.path) }
            ZButton { d: pane.d; glyph: "up"; small: true; quiet: true; enabled: pane.readable && !!pane.subpath && !pane.info.loading
                hint: d.t("上级目录","上層目錄","Parent folder")
                onClicked: pane.visit(pane.path.split("/").slice(0,-1).join("/")) }
            ZButton { d: pane.d; glyph: "refresh"; small: true; quiet: true; enabled: pane.readable && !pane.info.loading
                hint: d.t("刷新","重新整理","Refresh"); onClicked: pane.visit(pane.path) }
        }
        Flickable {
            objectName: "fileLocations"
            visible: pane.locations.length > 0
            Layout.fillWidth: true; Layout.preferredHeight: picker.implicitHeight
            contentWidth: picker.implicitWidth; contentHeight: picker.implicitHeight
            boundsBehavior: Flickable.StopAtBounds; clip: true
            ScrollBar.horizontal: ScrollBar {}
            ZChoice {
                id: picker
                d: pane.d; enabled: pane.readable && !pane.info.loading && !pane.info.syncing
                options: [""].concat(Array.from(pane.locations)).map(id => [id,pane.label(id)])
                current: pane.place
                onPicked: value => pane.visit(value)
            }
        }
        ZText { d: pane.d; objectName: pane.host ? "remoteRootLabel" : "localRootLabel"
            text: pane.label(pane.place) + (pane.subpath ? " / " + pane.subpath : ""); px: 12; muted: true
            Layout.fillWidth: true; elide: Text.ElideLeft }
        Rectangle { color: pane.d.line; implicitHeight: 1; Layout.fillWidth: true }
        ListView {
            id: entries
            model: pane.host ? pane.api.remote : pane.api.local
            Layout.fillWidth: true; Layout.fillHeight: true; clip: true; spacing: 1; currentIndex: -1
            ScrollBar.vertical: ScrollBar {}
            ZText {
                d: pane.d; visible: !entries.count; muted: true; horizontalAlignment: Text.AlignHCenter
                width: Math.max(20, parent.width-26); anchors.centerIn: parent; wrap: true
                text: !pane.readable ? d.t("仅允许向此目录发送文件","僅允許傳送至此目錄","Upload only. File listing is off.")
                  : pane.info.loading ? d.t("正在读取…","正在讀取…","Loading…")
                  : pane.place ? d.t("此文件夹中没有可显示的项目","此資料夾中沒有可顯示的項目","No items to show in this folder")
                  : (pane.host ? d.t("从 Windows 共享条打开目录，添加文件后刷新。","從 Windows 共享列開啟目錄，加入檔案後重新整理。","Open the folder on the Windows sharing bar. Add files and refresh.")
                     : d.t("在 Finder 打开交换目录，添加文件后刷新。","在 Finder 開啟交換目錄，加入檔案後重新整理。","Use Show in Finder to add items, then refresh."))
            }
            delegate: RowLayout {
                id: row
                required property var modelData
                width: entries.width-10; height: 33; spacing: 2
                ZButton {
                    d: pane.d; small: true; quiet: true; start: true; Layout.fillWidth: true; Layout.minimumWidth: 24
                    Accessible.checkable: true; Accessible.checked: selected
                    glyph: selected ? "tick" : row.modelData.folder ? "folder" : "doc"
                    selected: pane.selected.includes(row.modelData.path); text: row.modelData.name
                    hint: row.modelData.path + (pane.host && pane.info.download
                        ? pane.d.t(" · 拖到 Finder 以复制"," · 拖曳到 Finder 來複製"," · Drag to Finder to copy") : "")
                    detail: row.modelData.folder ? "" : pane.center.bytes(row.modelData.size)
                    onClicked: pane.toggle(row.modelData)
                    DragHandler {
                        target: null
                        enabled: !pane.info.loading && (!pane.host || pane.info.download)
                        onActiveChanged: {
                            if (!active) return
                            const files = pane.selected.includes(row.modelData.path) ? pane.selected : [row.modelData.path]
                            const ok = pane.host ? pane.d.session.drops.dragRemoteFiles(files)
                                                 : pane.d.session.drops.dragFiles(files)
                            if (!ok)
                                pane.center.toast(pane.d.t("请刷新后重新选择，最多 32 项。","請重新整理後選取，最多 32 項。","Refresh and select up to 32 items."))
                        }
                    }
                }
                ZButton { d: pane.d; visible: row.modelData.folder; small: true; quiet: true; glyph: "chevron"
                    hint: d.t("打开 ","開啟 ","Open ") + row.modelData.name; enabled: !pane.info.loading
                    onClicked: pane.visit(row.modelData.path) }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            ZButton {
                d: pane.d; text: pane.host ? d.t("下载到 Mac","下載到 Mac","Copy to Mac") : d.t("发送到 Windows","傳送到 Windows","Copy to Windows")
                primary: true; enabled: pane.canCopy && !!pane.selected.length && !pane.info.loading
                detail: pane.selected.length ? String(pane.selected.length) : ""
                onClicked: {
                    const n = pane.api.copyItems(pane.host,pane.selected)
                    if (n) { pane.selected = []; pane.edit = null }
                }
            }
            ZButton {
                d: pane.d; visible: pane.host && pane.info.recycle; danger: true
                objectName: pane.host ? "remoteRemoveFile" : ""
                text: d.t("移除…","移除…","Remove…")
                enabled: pane.host && pane.idle && pane.selected.length === 1
                    && pane.api.remote.some(r => !r.folder && r.path === pane.selected[0])
                onClicked: action.removeFile(pane.selected[0])
            }
            ZButton {
                d: pane.d; visible: !pane.host && pane.info.writeback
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
    FileAction { id: action; d: pane.d; host: pane.host; center: pane.center }
    Popup {
        id: confirm
        anchors.centerIn: Overlay.overlay; parent: Overlay.overlay; modal: true; width: 440; padding: 20
        background: Rectangle { color: pane.d.panel; radius: 15; border.color: pane.d.line }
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
