pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ZSheet {
    id: chooser
    readonly property var api: d.session.documents
    readonly property var item: api.offer
    readonly property var rows: item.files ?? []
    property string mode: "copy"
    property bool remember: false
    property bool recursive: false
    property bool failed: false
    property string selected: ""
    readonly property bool usingExchange: !!selected && item.openRemote !== item.remote
    readonly property string destination: d.windowsPath((mode === "temporary" ? item.temporaryRoot : selected ? item.openRemote : item.remote) ?? "") +
                                          (mode === "temporary" ? "/Temporary" : item.recursive && !item.folderCopy ? "/Projects" : "")
    readonly property string transferOnly: d.t("仅发送，不打开","僅傳送，不開啟","Transfer only")
    readonly property var options: [{label: transferOnly, id: ""}].concat(Array.from(item.apps ?? []))
    readonly property bool offered: !!item.token
    readonly property bool needsConnection: !!item.connectToken
    readonly property var targets: item.targets ?? []
    property string target: ""
    objectName: "documentReview"
    glyph: "transfer"
    preferredWidth: 572
    title: needsConnection && item.switchToFusion ? d.t("切到融合打开文件","切換至融合以打開檔案","Open in Fusion")
         : targets.length > 1 ? d.t("选择打开文件的电脑","選擇開啟檔案的電腦","Choose a PC for this file")
         : needsConnection ? d.t("连接至 ","連線至 ","Connect to ") + item.device
         : offered ? d.t("发送到 ","傳送至 ","Send to ") + item.device : d.t("无法发送","無法傳送","Cannot send")
    readonly property bool matched: !!selected && !!item.remember && mode === item.preferredMode &&
        options.some(a => a.id === selected && a.handler === item.preferred)
    readonly property bool shortcut: !!item.explicitOpen
    function warning(): string {
        if (needsConnection && shortcut)
            return d.t("将使用「%1」打开此文件。连接后如与已保存的偏好一致，会直接发送并打开。","將使用「%1」打開此檔案。連線後如與已儲存的偏好一致，會直接傳送並開啟。","Open with %1. After connecting, matching preferences will send and open the file directly.").arg(item.app)
        if (needsConnection && item.switchToFusion)
            return d.t("这台电脑正在整屏显示。切到融合后再核对文件和应用，确认前不会发送。","此電腦正在全螢幕顯示。切換至融合後再核對檔案及應用程式，確認前不會傳送。","This PC is in desktop view. Switch to Fusion to review the files and app. Nothing is sent until you confirm.")
        if (needsConnection && item.savedFiles)
            return d.t("使用这台设备已有的文件权限连接。随后核对文件和应用，确认前不会发送。","使用此裝置現有的檔案權限連線。隨後核對檔案和應用程式，確認前不會傳送。","Connect using this device’s existing file permissions. Review the files and app before sending.")
        if (needsConnection) return d.t("将请求 Windows 临时允许接收文件。连接后再核对文件和打开方式，确认前不会发送。","將要求 Windows 暫時允許接收檔案。連線後再核對檔案和開啟方式，確認前不會傳送。","Ask Windows to allow files for this session. Review the files and app after connecting. Nothing is sent until you confirm.")
        switch (item.error) {
        case "fusion": return d.t("还没切到融合，文件未发送。切换后请重新打开。","尚未切換至融合，檔案未傳送。請切換後重新打開。","Fusion was not ready. Nothing was sent. Switch to Fusion and open the file again.")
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
    Connections {
        target: chooser.api
        function onPresented() {
            chooser.mode = chooser.item.mode ?? "copy"
            chooser.remember = false
            chooser.recursive = false
            chooser.failed = false
            chooser.selected = chooser.item.selected ?? ""
            chooser.target = ""
            apps.reset()
            chooser.open()
        }
        function onOfferChanged() {
            if (!chooser.offered && !chooser.needsConnection && !chooser.item.error && chooser.visible) chooser.close()
        }
    }
    onClosed: api.dismiss()
    ZText { d: chooser.d; Layout.fillWidth: true; wrap: true; visible: !chooser.offered; text: chooser.warning() }
    ListView {
        Layout.fillWidth: true; Layout.preferredHeight: Math.min(168, count * 42); clip: true
        visible: chooser.targets.length > 1
        model: chooser.targets
        ScrollBar.vertical: ScrollBar {}
        delegate: ZButton {
            required property var modelData
            d: chooser.d; start: true; quiet: true; glyph: "pc"
            width: ListView.view.width - 10; height: 40
            text: modelData.label
            selected: chooser.target === modelData.id
            trailingGlyph: selected ? "tick" : ""
            onClicked: chooser.target = modelData.id
        }
    }
    ZText {
        d: chooser.d; Layout.fillWidth: true; visible: chooser.offered; elide: Text.ElideMiddle
        color: chooser.usingExchange ? d.accent : d.quiet
        text: (chooser.usingExchange ? d.t("应用从此处打开","應用程式從此處開啟","Open from") : "Windows") +
              "   /   " + chooser.destination
        HoverHandler { id: hoverPath }
        ToolTip.visible: truncated && hoverPath.hovered
        ToolTip.text: chooser.destination
    }
    ListView {
        Layout.fillWidth: true; Layout.preferredHeight: Math.min(105, count*35); clip: true
        visible: chooser.offered; model: chooser.rows
        ScrollBar.vertical: ScrollBar {}
        delegate: Rectangle {
            id: file
            required property var modelData
            width: ListView.view.width - 10; height: 34; color: chooser.d.faint; radius: 7
            RowLayout {
                anchors.fill: parent; anchors.leftMargin: 10; anchors.rightMargin: 10; spacing: 9
                ZText { d: chooser.d; strong: true; px: 12; Layout.fillWidth: true
                    text: file.modelData.name ?? file.modelData.path; elide: Text.ElideMiddle
                    Accessible.description: file.modelData.path
                    HoverHandler { id: hover }
                    ToolTip.visible: hover.hovered; ToolTip.text: file.modelData.path }
                ZText { d: chooser.d; px: 12; muted: true
                    text: file.modelData.folder ? d.t("文件夹","資料夾","Folder") : d.fileSize(file.modelData.bytes) }
            }
        }
    }
    ZText {
        d: chooser.d; Layout.fillWidth: true; visible: !!chooser.item.solution && !chooser.item.folderCopy; color: d.warning; wrap: true
        text: chooser.options.length > 1
            ? d.t("只发送解决方案文件，不包含项目和源码。请仅用 Visual Studio 打开可信文件。",
                  "只傳送方案檔，不含專案和原始碼。請只用 Visual Studio 開啟可信任的檔案。",
                  "Only the solution file will be sent. Projects and source files stay on this Mac. Open only trusted solutions in Visual Studio.")
            : d.t("仅发送解决方案文件。要直接打开，请连接「我的设备」并允许 Visual Studio 打开文档。",
                  "僅傳送方案檔。要直接開啟，請連線「我的裝置」並允許 Visual Studio 開啟文件。",
                  "Only the solution file will be sent. To open it, connect to one of your devices and allow Visual Studio to open documents.")
    }
    ZToggle { d: chooser.d; visible: !!chooser.item.recursive; Layout.fillWidth: true
        text: d.t("包含选中目录内的文件和子目录","包含所選目錄內的檔案和子目錄","Include all files and subfolders")
        caption: d.t("包括隐藏文件。请检查密钥和私有配置。链接会跳过。","包含隱藏檔案。請檢查金鑰和私人設定。連結會略過。","Includes hidden files. Check for keys or private settings. Links are skipped.")
        objectName: "approveFolder"; on: chooser.recursive; onUpdateValue: value => chooser.recursive = value }

    DocumentPicker {
        id: apps; objectName: "documentApplications"
        d: chooser.d; options: chooser.options; selected: chooser.selected
        visible: chooser.offered && options.length > 1
        onPicked: value => chooser.selected = value
        onTyped: value => chooser.selected = ""
    }
    ZText {
        d: chooser.d; wrap: true; color: d.warning; Layout.fillWidth: true
        visible: chooser.offered && chooser.item.preferredMode === "edit" && !chooser.item.canEdit
        text: d.t("这次连接没有写回权限。继续发送只会在 Windows 留下副本。",
                  "這次連線沒有寫回權限。繼續傳送只會在 Windows 留下副本。",
                  "This session can’t return edits. Sending will only create a copy on Windows.")
    }
    DocumentModes {
        d: chooser.d; mode: chooser.mode
        visible: chooser.offered && !chooser.item.folderCopy
        canEdit: !!chooser.item.canEdit
        automatic: managed && !!chooser.selected && !chooser.item.solution
        onPicked: value => chooser.mode = value
    }
    ZText { d: chooser.d; visible: !!chooser.item.unavailable && !chooser.selected; wrap: true; color: d.warning; Layout.fillWidth: true
        text: d.t("目标应用不可用，可以只发送副本。","目標應用程式無法使用，可以只傳送副本。","The requested app is unavailable. You can still send a copy.") }
    ZText {
        d: chooser.d; visible: chooser.matched; color: d.success; wrap: true; Layout.fillWidth: true
        text: d.t("已使用 .%1 的打开偏好","已使用 .%1 的打開偏好","Using your .%1 preference").arg(chooser.item.extension ?? "")
    }
    ZToggle {
        d: chooser.d; Layout.fillWidth: true
        visible: !!chooser.item.canRemember && !chooser.matched && !!chooser.selected
        text: d.t("记住 .%1 的应用和处理方式","記住 .%1 的應用程式和處理方式","Remember this app and mode for .%1").arg(chooser.item.extension ?? "")
        on: chooser.remember; onUpdateValue: value => chooser.remember = value
    }
    ZText { d: chooser.d; visible: chooser.failed; color: d.danger; wrap: true; Layout.fillWidth: true
        text: d.t("文件、目录或权限已改变。关闭后重新选择。","檔案、目錄或權限已變更。關閉後重新選取。","The file, folder or access changed. Close and select again.") }

    actions: [
        ZText {
            d: chooser.d; muted: true; px: 12; Layout.fillWidth: true
            readonly property int total: chooser.offered ? chooser.rows.length : (chooser.item.count ?? 0)
            text: total ? total + d.t(" 个项目"," 個項目",total === 1 ? " item" : " items") : ""
        },
        ZButton {
            d: chooser.d; text: chooser.offered ? d.t("取消","取消","Cancel") : d.t("关闭","關閉","Close")
            onClicked: chooser.close()
        },
        ZButton {
            d: chooser.d; primary: true; visible: chooser.needsConnection
            objectName: "requestFileSession"
            text: chooser.item.switchToFusion
                ? (chooser.shortcut ? d.t("切换并打开","切換並打開","Switch and open") : d.t("切换并核对文件","切換並核對檔案","Switch and review"))
                : (chooser.shortcut ? d.t("连接并打开","連線並打開","Connect and open") : d.t("连接并核对文件","連線並核對檔案","Connect and review"))
            enabled: chooser.targets.length <= 1 || !!chooser.target
            onClicked: chooser.api.connectForReview(chooser.item.connectToken, chooser.target)
        },
        ZButton {
            d: chooser.d; primary: true; visible: chooser.offered; objectName: "commitSend"
            enabled: (!chooser.item.recursive || chooser.recursive) && (!apps.visible || !apps.editing)
            text: chooser.selected ? d.t("发送并打开","傳送並開啟","Send and open") : d.t("发送","傳送","Send")
            onClicked: if (!chooser.api.accept(chooser.item.token, chooser.mode, chooser.selected,
                                               chooser.remember && !chooser.matched && !!chooser.selected,
                                               chooser.recursive)) chooser.failed = true
        }
    ]
}
