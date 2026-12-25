pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ZPopup {
    id: editor
    required property Design d
    readonly property var store: d.session.scope
    readonly property var info: store.item
    property bool agent: false
    function edit(forAgent, name) {
        if (visible || !d.session.editApps()) return
        agent = forAgent
        query.text = name || ""
        store.search(query.text)
        open()
    }
    function step(direction: int) {
        const next = Math.max(0, Math.min(list.count - 1, store.current + direction))
        if (store.choose(next)) list.positionViewAtIndex(next, ListView.Contain)
    }
    function problem(code: string): string {
        switch (code) {
        case "changed": return d.t("应用已变化，未保存。请重新打开应用并刷新。","應用程式已變更，未儲存。請重新開啟並重新整理。","App changed. Reopen it and refresh before saving.")
        case "load": return d.t("未能读取应用，请刷新。","無法讀取應用程式，請重新整理。","Could not read the app list. Try refreshing.")
        case "conflict": return d.t("本机设置已更改。请取消并重新打开应用范围。","本機設定已變更。請取消並重新開啟應用程式範圍。","Settings changed. Cancel and reopen app permissions.")
        case "store": return d.t("未保存，请检查本机设置目录。","未儲存，請檢查本機設定目錄。","Could not save. Check the settings folder.")
        default: return ""
        }
    }
    anchors.centerIn: Overlay.overlay
    width: Math.min(818, parent.width - 48)
    height: Math.min(550, parent.height - 42)
    padding: 22; modal: true; focus: true
    closePolicy: Popup.CloseOnEscape
    onOpened: query.forceActiveFocus()
    onClosed: { store.cancel(); query.clear() }
    onAgentChanged: details.contentY = 0
    Connections {
        target: editor.store
        function onFinished(saved: bool) { if (editor.visible) editor.close() }
        function onListChanged() { list.positionViewAtBeginning() }
    }
    popupDesign: editor.d
    component Setting: ZToggle {
        required property string option
        property string pressedTicket: ""
        objectName: "scope_" + option
        Layout.fillWidth: true; d: editor.d
        enabled: !editor.store.loading && editor.store.error !== "conflict" && !!editor.info[option + "Editable"]
        on: !!editor.info[option]
        onPressed: pressedTicket = editor.info.ticket || ""
        onUpdateValue: value => editor.store.change(pressedTicket, option, value)
    }
    contentItem: ColumnLayout {
        spacing: 14
        PanelTitle {
            framed: true
            d: editor.d; glyph: "shield"
            text: d.t("应用范围","應用程式範圍","App permissions")
            ZButton {
                d: editor.d; small: true; enabled: !editor.store.loading && editor.store.error !== "conflict"
                text: d.t("刷新应用","重新整理","Refresh apps")
                onClicked: editor.store.refresh()
            }
        }
        RowLayout {
            Layout.fillWidth: true; Layout.fillHeight: true; spacing: 16
            ColumnLayout {
                Layout.preferredWidth: 246; Layout.maximumWidth: 246
                Layout.fillHeight: true; spacing: 9
                ZInput {
                    id: query
                    objectName: "scopeQuery"; d: editor.d; Layout.fillWidth: true
                    glyph: "search"; maximumLength: 160
                    placeholderText: d.t("搜索应用或文件名","搜尋程式或檔名","Search apps or files")
                    onTextChanged: editor.store.search(text)
                    Keys.onDownPressed: editor.step(1)
                    Keys.onUpPressed: editor.step(-1)
                }
                ListView {
                    id: list
                    objectName: "scopeList"
                    Layout.fillWidth: true; Layout.fillHeight: true
                    clip: true; spacing: 4
                    boundsBehavior: Flickable.StopAtBounds
                    model: editor.store.apps; currentIndex: -1
                    ScrollBar.vertical: ScrollBar {}
                    delegate: ZButton {
                        required property int index
                        required property var modelData
                        objectName: "scopeRow" + index
                        d: editor.d; width: list.width - 10; height: 39
                        glyph: modelData.live ? "pc" : "grid"
                        text: modelData.label; quiet: true; start: true
                        enabled: !editor.store.loading
                        selected: index === editor.store.current
                        onClicked: editor.store.choose(index)
                    }
                    ZText {
                        d: editor.d; muted: true; anchors.centerIn: parent; visible: list.count === 0
                        text: editor.store.loading ? d.t("正在读取…","正在讀取…","Loading…") : d.t("没有匹配项","沒有相符項目","No matches")
                    }
                }
            }
            Rectangle { implicitWidth: 1; Layout.fillHeight: true; color: editor.d.line }
            ColumnLayout {
                Layout.fillWidth: true; Layout.fillHeight: true; spacing: 14
                RowLayout {
                    Layout.fillWidth: true; spacing: 7
                    ZButton {
                        objectName: "scopeAppTab"; d: editor.d; selected: !editor.agent; glyph: "grid"
                        text: d.t("融合与启动","融合與啟動","Fusion and launch")
                        onClicked: editor.agent = false
                    }
                    ZButton {
                        objectName: "scopeAgentTab"; d: editor.d; selected: editor.agent; glyph: "agent"
                        text: d.t("Agent 访问","Agent 存取","Agent access")
                        onClicked: editor.agent = true
                    }
                }
                PageFlow {
                    id: details
                    d: editor.d; inset: 7; Layout.fillWidth: true; Layout.fillHeight: true
                    visible: !!editor.info.ticket
                    property string selection: editor.info.ticket || ""
                    onSelectionChanged: contentY = 0
                    ColumnLayout {
                        spacing: 6; Layout.fillWidth: true
                        ZText { d: editor.d; Layout.fillWidth: true; strong: true; wrap: true; px: 16; text: editor.info.label || "" }
                        ZText { d: editor.d; Layout.fillWidth: true; muted: true; wrap: true; px: 12; text: editor.info.location || "" }
                    }
                    ColumnLayout {
                        visible: !editor.agent; Layout.fillWidth: true; spacing: 8
                        Setting { option: "hidden"; text: d.t("从窗口融合中排除","從視窗融合中排除","Hide from Fusion") }
                        Setting { option: "noLaunch"; text: d.t("禁止远程启动","禁止遠端啟動","Block remote launch") }
                        ZText {
                            d: editor.d; muted: true; Layout.fillWidth: true; wrap: true; px: 12
                            text: d.t("被排除的应用也无法远程启动。共享整个桌面时，屏幕上的窗口仍然可见。","排除的程式也無法遠端啟動。分享整個桌面時，螢幕上的視窗仍然可見。","Hidden apps cannot be launched remotely. The desktop still shows all visible windows.")
                        }
                        ZText {
                            d: editor.d; color: d.warning; Layout.fillWidth: true; wrap: true; px: 12; visible: !!editor.info.legacy
                            text: d.t("旧版限制仍生效，请搜索并修改对应记录。","舊版限制仍生效，請搜尋並修改對應記錄。","An older restriction applies. Find and edit this entry.") + " " + (editor.info.legacy || "")
                        }
                    }
                    ColumnLayout {
                        visible: editor.agent; Layout.fillWidth: true; spacing: 8
                        Setting { option: "deny"; text: d.t("禁止 Agent 访问","禁止 Agent 存取","Block agent access") }
                        Setting { option: "inspect"; text: d.t("允许 Agent 查询控件","允許 Agent 查詢控制項","Allow inspection") }
                        Setting { option: "capture"; text: d.t("允许 Agent 获取窗口截图","允許 Agent 取得視窗截圖","Allow window capture") }
                        ZText {
                            d: editor.d; Layout.fillWidth: true; wrap: true; muted: true; px: 12
                            text: !editor.info.live ? d.t("请先打开应用再刷新。已保存的权限可直接撤销。","請先開啟程式再重新整理。已儲存的權限可直接撤銷。","Open the app and refresh to verify it. You can still revoke saved access.")
                                : editor.info.framed ? d.t("系统外框不支持窗口截图。仍需在每次连接时授权。","系統外框不支援視窗截圖。仍須在每次連線時授權。","System frames do not support capture. Each session needs approval.")
                                : d.t("按实际程序路径设置。禁止访问会清除查询和截图权限，每次连接仍需授权。","依程式路徑設定。禁止存取會移除查詢及截圖權限，每次連線仍須授權。","Access follows the executable path. Blocking clears inspection and capture. Each session needs approval.")
                        }
                    }
                }
                Item { visible: !details.visible; Layout.fillWidth: true; Layout.fillHeight: true }
            }
        }
        RowLayout {
            Layout.fillWidth: true; spacing: 9
            ZText {
                d: editor.d; Layout.fillWidth: true; wrap: true; px: 12; color: editor.store.error ? d.warning : d.quiet
                text: editor.store.error ? editor.problem(editor.store.error) :
                      editor.store.saving ? d.t("正在核对应用…","正在核對應用程式…","Checking apps…") :
                      editor.store.dirty ? d.t("有尚未保存的更改","有尚未儲存的更改","Unsaved changes") : ""
            }
            ZButton { d: editor.d; objectName: "scopeCancel"; text: d.t("取消","取消","Cancel"); onClicked: editor.store.cancel() }
            ZButton {
                d: editor.d; objectName: "scopeSave"; primary: true
                enabled: editor.store.dirty && !editor.store.loading && editor.store.error !== "conflict"
                text: d.t("保存","儲存","Save"); onClicked: editor.store.save()
            }
        }
    }
}
