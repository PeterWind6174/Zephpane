pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ZPopup {
    id: chooser
    required property Design d
    readonly property var api: d.session.documents
    readonly property var item: api.offer
    readonly property var rows: item.files ?? []
    property string mode: "copy"
    property bool remember: false
    property bool recursive: false
    property bool failed: false
    property string selected: ""
    readonly property string transferOnly: d.t("仅发送，不打开","僅傳送，不開啟","Transfer only")
    readonly property var options: [{label: transferOnly, id: ""}].concat(Array.from(item.apps ?? []))
    readonly property bool offered: !!item.token
    readonly property bool needsConnection: !!item.connectToken
    objectName: "documentReview"
    parent: Overlay.overlay; anchors.centerIn: Overlay.overlay
    width: 565; padding: 20; modal: true; focus: true
    closePolicy: Popup.CloseOnEscape
    popupDesign: chooser.d
    function warning(): string {
        if (needsConnection) return d.t("将请求 Windows 临时允许接收文件。连接后再核对文件和打开方式，确认前不会发送。","將要求 Windows 暫時允許接收檔案。連線後再核對檔案和開啟方式，確認前不會傳送。","Ask Windows to allow files for this session. Review the files and app after connecting. Nothing is sent until you confirm.")
        switch (item.error) {
        case "expired": return d.t("请求已过期，请在 Finder 中重新打开。","要求已過期，請在 Finder 中重新開啟。","The request expired. Open the item again in Finder.")
        case "pending": return d.t("请先结束当前连接或交接。","請先結束目前連線或交接。","Finish the current connection or handoff first.")
        case "extended": return d.t("请用包含文件权限的配置登录自建服务，再从 Finder 打开。","請用包含檔案權限的設定登入自建服務，再從 Finder 開啟。","Sign in with a profile that allows files, then open the item again in Finder.")
        case "offline": return d.t("请先连接设备并允许 Windows 接收文件，再重新选择。","請先連線並允許 Windows 接收檔案，再重新選取。","Connect and allow Windows to receive files, then select again.")
        case "shortcut": return d.t("固定入口无效，请在应用列表中重新创建。","固定入口無效，請在應用程式列表中重新建立。","This shortcut is invalid. Recreate it in the app list.")
        case "device": return d.t("当前设备与固定的应用不匹配。","目前的裝置與固定的應用程式不相符。","Connect to the device used by this shortcut.")
        case "limit": return d.t("每次最多选择 32 项。本次记录已满时请先移除旧记录。","每次最多選取 32 項，記錄已滿時請先移除舊記錄。","Choose up to 32 items. Remove old entries if the list is full.")
        case "busy": return d.t("请等待目录操作完成后重试。","請等候目錄操作完成後重試。","Finish the current folder operation, then try again.")
        default: return d.t("请选择可读的本地文件或文件夹，避开链接、应用包和不兼容的名称。","請選取可讀取的本機檔案或資料夾，避開連結、應用程式套件與不相容的名稱。","Select readable local files or folders. Exclude links, application bundles and incompatible names.")
        }
    }
    function detail(): string {
        if (mode === "edit") return d.t("编辑完成后，在文档页取回副本。再次确认才会备份并更新 Mac 原件。","編輯完成後，在文件頁取回副本。再次確認才會備份並更新 Mac 原檔。","Retrieve a copy when done. Back up and update the Mac original only after another confirmation.")
        if (mode === "temporary") return d.t("放入独立的 Temporary 子目录。断开后仍保留，确认无需保存后可手动清理。","放入獨立的 Temporary 子目錄。中斷後仍保留，確認無需儲存後可手動清理。","Use a separate Temporary folder. Files stay after disconnect until you remove them.")
        return d.t("Windows 保留独立副本。同名时另存，Mac 原件不变。","Windows 保留獨立副本。同名時另存，Mac 原檔不變。","Keep a separate copy on Windows. The Mac original stays unchanged.")
    }
    Connections {
        target: chooser.api
        function onPresented() {
            chooser.mode = chooser.item.mode ?? "copy"
            chooser.remember = !!chooser.item.remember
            chooser.recursive = false
            chooser.failed = false
            chooser.selected = chooser.item.selected ?? ""
            chooser.open()
        }
        function onOfferChanged() {
            if (!chooser.offered && !chooser.needsConnection && !chooser.item.error && chooser.visible) chooser.close()
        }
    }
    onClosed: api.dismiss()
    contentItem: ColumnLayout {
        spacing: 11
        PanelTitle { framed: true; d: chooser.d; glyph: "transfer"
            text: chooser.needsConnection ? d.t("连接至 ","連線至 ","Connect to ") + chooser.item.device
                  : chooser.offered ? d.t("发送到 ","傳送至 ","Send to ") + chooser.item.device : d.t("无法发送","無法傳送","Cannot send")
            hint: chooser.needsConnection ? chooser.item.app + "  ·  " + chooser.item.count + d.t(" 个项目"," 個項目",chooser.item.count === 1 ? " item" : " items")
                  : chooser.offered ? chooser.rows.length + d.t(" 个项目"," 個項目",chooser.rows.length === 1 ? " item" : " items") : "" }
        ZText { d: chooser.d; Layout.fillWidth: true; wrap: true; visible: !chooser.offered; text: chooser.warning() }
        ZText { d: chooser.d; Layout.fillWidth: true; muted: true; visible: chooser.offered; elide: Text.ElideMiddle
            text: "Windows   /   " + d.windowsFolder + (chooser.item.remote ? " / " + chooser.item.remote : "") + (chooser.mode === "temporary" ? " / Temporary" : chooser.item.recursive ? " / Projects" : "") }
        ListView {
            Layout.fillWidth: true; Layout.preferredHeight: Math.min(105, count*35); clip: true
            visible: chooser.offered; model: chooser.rows
            ScrollBar.vertical: ScrollBar {}
            delegate: Rectangle {
                id: file
                required property var modelData
                width: ListView.view.width - 10; height: 34; color: chooser.d.faint; radius: 7
                ZText { d: chooser.d; text: file.modelData.path; elide: Text.ElideMiddle; px: 12
                    anchors.fill: parent; anchors.margins: 8
                    HoverHandler { id: hover }
                    ToolTip.visible: hover.hovered && truncated; ToolTip.text: text }
            }
        }
        ZChoice {
            d: chooser.d; visible: chooser.offered; current: chooser.mode
            options: [["copy",d.t("独立副本","獨立副本","Copy")],["temporary",d.t("临时目录","暫存目錄","Temporary")]].concat(chooser.item.canEdit ? [["edit",d.t("编辑后回传","編輯後回傳","Edit and return")]] : [])
            onPicked: value => chooser.mode = value
        }
        ZText { d: chooser.d; Layout.fillWidth: true; visible: chooser.offered; muted: true; wrap: true; text: chooser.detail() }
        ZToggle { d: chooser.d; visible: !!chooser.item.recursive; Layout.fillWidth: true
            text: d.t("包含选中目录内的文件和子目录","包含所選目錄內的檔案和子目錄","Include all files and subfolders")
            caption: d.t("包括隐藏文件。请检查密钥和私有配置。链接会跳过。","包含隱藏檔案。請檢查金鑰和私人設定。連結會略過。","Includes hidden files. Check for keys or private settings. Links are skipped.")
            objectName: "approveFolder"; on: chooser.recursive; onUpdateValue: value => chooser.recursive = value }
        RowLayout {
            visible: chooser.options.length > 1
            ZText { d: chooser.d; text: d.t("打开方式","開啟方式","Open with") }
            ComboBox {
                id: apps; objectName: "documentApplications"
                implicitHeight: 36; leftPadding: 12; rightPadding: 34
                Layout.fillWidth: true; textRole: "label"; valueRole: "id"; model: chooser.options
                currentIndex: Math.max(0,chooser.options.findIndex(row => row.id === chooser.selected))
                onActivated: index => chooser.selected = chooser.options[index].id
                Accessible.name: chooser.d.t("Windows 应用","Windows 應用程式","Windows application")
                indicator: Glyph {
                    name: "down"; ink: chooser.d.quiet; size: 14
                    x: apps.width - width - 12; y: (apps.height - height) / 2
                    rotation: apps.popup.visible ? 180 : 0
                }
                background: Rectangle { radius: chooser.d.controlRadius; color: apps.hovered ? chooser.d.faint : chooser.d.panel; border.width: apps.visualFocus ? 2 : 1
                    border.color: apps.visualFocus ? chooser.d.accent : chooser.d.line }
                contentItem: ZText { d: chooser.d; text: apps.displayText }
                popup: ZPopup {
                    popupDesign: chooser.d; menuSurface: true; padding: 6; margins: 8
                    y: apps.height + 5; width: apps.width
                    implicitHeight: Math.min(246, choices.contentHeight + 2 * padding)
                    contentItem: ListView {
                        id: choices; clip: true
                        model: apps.popup.visible ? apps.delegateModel : null
                        currentIndex: apps.highlightedIndex
                        ScrollBar.vertical: ScrollBar {}
                    }
                }
                delegate: ItemDelegate {
                    id: choice
                    required property int index
                    required property var modelData
                    width: apps.popup.availableWidth; height: 35; leftPadding: 11; rightPadding: 11
                    highlighted: apps.highlightedIndex === index
                    contentItem: RowLayout {
                        ZText { d: chooser.d; text: choice.modelData.label; Layout.fillWidth: true
                            color: choice.highlighted || choice.index === apps.currentIndex ? d.accent : d.ink }
                        Glyph { name: "tick"; ink: chooser.d.accent; size: 15; visible: choice.index === apps.currentIndex }
                    }
                    background: Rectangle { radius: 8; color: choice.highlighted ? chooser.d.active : chooser.d.panel }
                }
            }
        }
        ZText { d: chooser.d; visible: !!chooser.item.unavailable; wrap: true; color: d.warning; Layout.fillWidth: true
            text: d.t("目标应用不可用，可以只发送副本。","目標應用程式無法使用，可以只傳送副本。","The requested app is unavailable. You can still send a copy.") }
        ZToggle { d: chooser.d; visible: !!chooser.item.canRemember; Layout.fillWidth: true
            text: d.t("为此设备记住选择，每次仍需确认","為此裝置記住選擇，每次仍須確認","Remember this choice, always ask before sending") + "  ." + (chooser.item.extension ?? "")
            on: chooser.remember; onUpdateValue: value => chooser.remember = value }
        ZText { d: chooser.d; visible: chooser.failed; color: d.danger; wrap: true; Layout.fillWidth: true
            text: d.t("文件、目录或权限已改变。关闭后重新选择。","檔案、目錄或權限已變更。關閉後重新選取。","The file, folder or access changed. Close and select again.") }
        RowLayout {
            Layout.alignment: Qt.AlignRight
            ZButton { d: chooser.d; text: chooser.offered ? d.t("取消","取消","Cancel") : d.t("关闭","關閉","Close")
                onClicked: chooser.close() }
            ZButton {
                d: chooser.d; primary: true; visible: chooser.needsConnection
                objectName: "requestFileSession"
                text: d.t("连接并核对文件","連線並核對檔案","Connect and review")
                onClicked: chooser.api.connectForReview(chooser.item.connectToken)
            }
            ZButton { d: chooser.d; primary: true; visible: chooser.offered; objectName: "commitSend"
                enabled: !chooser.item.recursive || chooser.recursive
                text: chooser.selected ? d.t("发送并打开","傳送並開啟","Send and open") : d.t("发送","傳送","Send")
                onClicked: if (!chooser.api.accept(chooser.item.token,chooser.mode,chooser.selected,chooser.remember,chooser.recursive)) chooser.failed = true }
        }
    }
}
