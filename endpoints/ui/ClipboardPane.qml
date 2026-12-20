pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

PageFlow {
    id: pane
    inset: 1
    readonly property var api: d.session.sharing
    readonly property var fileApi: d.session.transfers
    readonly property var sessionInfo: api.clip
    readonly property int granted: sessionInfo.grants
    property int formats: 0
    property bool styled: false
    signal requestFiles()
    signal toast(string message)
    function reset() {
        formats = granted
        styled = false
    }
    onGrantedChanged: reset()
    Component.onCompleted: reset()
    function apply(mode: int) {
        if (!api.synchronize(formats ? mode : 0, formats, styled))
            toast(d.t("暂时无法连接剪贴板","暫時無法連線剪貼簿","Clipboard channel unavailable"))
    }
    function allow(bit: int, value: bool) {
        formats = value ? formats | bit : formats & ~bit
        if (sessionInfo.mode) apply(sessionInfo.mode)
    }
    ZText { d: pane.d; Layout.fillWidth: true; muted: true; wrap: true
        visible: !!pane.sessionInfo.staging || !!pane.sessionInfo.pastedFiles || !!pane.sessionInfo.copyFailed
        text: pane.sessionInfo.staging ? d.t("正在准备文件…","正在準備檔案…","Preparing files…")
            : pane.sessionInfo.copyFailed ? d.t("本次文件复制失败，请重新复制后再粘贴。","這次檔案複製失敗，請重新複製後再貼上。","Files weren’t copied. Copy them again before pasting.")
            : d.t("可以在访达中粘贴了","可以在 Finder 中貼上了","Ready to paste in Finder") }
    Box {
        d: pane.d
        PanelTitle { d: pane.d; glyph: "copy"; text: d.t("同步方向","同步方向","Direction")
            hint: pane.sessionInfo.mode ? (pane.sessionInfo.ready ? d.t("已连接","已連線","Active") : d.t("等待确认","等候確認","Pending")) : d.t("已关闭","已關閉","Off") }
        ZChoice {
            d: pane.d; enabled: !!pane.formats; current: pane.sessionInfo.mode
            options: [[0,d.t("关闭","關閉","Off")],[1,"Mac → Windows"],[2,"Windows → Mac"],[3,d.t("双向","雙向","Both ways")]]
            onPicked: value => pane.apply(value)
        }
        ZText { d: pane.d; Layout.fillWidth: true; muted: true; wrap: true
            text: !pane.granted ? d.t("连接时在 Windows 分项允许剪贴板后，才能在此开启。","連線時在 Windows 個別允許剪貼簿後，才能在此開啟。","Allow individual clipboard types on Windows when connecting.")
             : d.t("只同步双方确认后新复制的内容。接收会替换系统剪贴板，已标为保密的内容会跳过。","只同步雙方確認後新複製的內容。接收會取代系統剪貼簿，已標為保密的內容會略過。","Only new copies after confirmation are shared. Incoming items replace the clipboard. Marked confidential items are skipped.") }
    }
    Rectangle {
        visible: !!pane.sessionInfo.canDrag
        Layout.fillWidth: true; implicitHeight: 49; color: pane.d.active; radius: 10
        objectName: "receivedDrag"
        ZText { d: pane.d; anchors.fill: parent; anchors.margins: 10; color: d.accent; strong: true
            text: d.t("从这里拖出刚接收的文字或图片","從此處拖出剛接收的文字或圖片","Drag the latest received text or image from here") }
        HoverHandler { cursorShape: Qt.OpenHandCursor }
        DragHandler {
            target: null
            onActiveChanged: if (active && !pane.d.session.drops.dragReceived())
                pane.toast(pane.d.t("内容已变化","內容已變更","Clipboard changed"))
        }
    }
    Box {
        d: pane.d; gap: 7
        ZToggle { d: pane.d; Layout.fillWidth: true; enabled: !!(pane.granted & 512); on: !!(pane.formats & 512)
            text: d.t("文字","文字","Text"); onUpdateValue: value => pane.allow(512,value) }
        ZToggle { d: pane.d; Layout.fillWidth: true; enabled: !!(pane.formats & 512); on: enabled && pane.styled
            text: d.t("简单富文本与 HTML","簡易 RTF 與 HTML","Basic rich text and HTML")
            caption: d.t("不支持的格式按纯文本发送。","不支援的格式會以純文字傳送。","Other formatting falls back to plain text.")
            onUpdateValue: value => { pane.styled = value; if (pane.sessionInfo.mode) pane.apply(pane.sessionInfo.mode) } }
        ZToggle { d: pane.d; Layout.fillWidth: true; enabled: !!(pane.granted & 1024); on: !!(pane.formats & 1024)
            text: d.t("图片","圖片","Images"); onUpdateValue: value => pane.allow(1024,value) }
        ZToggle { d: pane.d; Layout.fillWidth: true; enabled: !!(pane.granted & 2048); on: !!(pane.formats & 2048)
            text: d.t("文件与文件夹","檔案與資料夾","Files and folders")
            caption: pane.sessionInfo.personal && (pane.granted & 2048)
                ? d.t("在 Finder 和 Windows 窗口间用 ⌘C、⌘V 复制文件，每次最多 32 项。从 Windows 复制后，请等文件准备好再粘贴。","在 Finder 和 Windows 視窗間用 ⌘C、⌘V 複製檔案，每次最多 32 項。從 Windows 複製後，請等檔案準備好再貼上。","Use ⌘C and ⌘V between Finder and Windows for up to 32 items. Wait for files from Windows to be ready before pasting.")
                : d.t("仅限已授权的同一目录，在这里粘贴才传输。","僅限已授權的同一目錄，在此貼上才傳送。","Copy items from one authorized folder. Transfer starts when you paste here.")
            onUpdateValue: value => pane.allow(2048,value) }
        RowLayout {
            visible: pane.sessionInfo.files > 0
            ZText { d: pane.d; Layout.fillWidth: true
                text: d.t("等待粘贴  ","等待貼上  ","Ready to paste  ") + pane.sessionInfo.files + (pane.sessionInfo.fromHost ? "    Windows → Mac" : "    Mac → Windows") }
            ZButton { d: pane.d; visible: !pane.fileApi.state.open
                text: d.t("连接交换目录","連線交換目錄","Connect folders")
                onClicked: pane.fileApi.start() }
            ZButton { d: pane.d; visible: pane.fileApi.state.open; enabled: !pane.fileApi.state.loading; primary: true
                text: d.t("粘贴到当前目录","貼到目前目錄","Paste into current folder")
                onClicked: {
                    if (pane.api.pasteFiles()) pane.requestFiles()
                    else pane.toast(d.t("请选择同一目录下的项目","請選擇同一目錄的項目","Select items from one folder"))
                } }
        }
    }
    ZText { d: pane.d; Layout.fillWidth: true; muted: true; px: 12; wrap: true
        text: d.t("已发 ","已傳送 ","Sent ") + pane.sessionInfo.sent + d.t("   已收 ","   已接收 ","   Received ") + pane.sessionInfo.received
            + d.t("   写入本机 ","   寫入本機 ","   Written here ") + pane.sessionInfo.written
            + d.t("   已跳过 ","   已略過 ","   Skipped ") + pane.sessionInfo.skipped }
    ZText { d: pane.d; Layout.fillWidth: true; px: 12; wrap: true; color: d.warning
        visible: !!pane.sessionInfo.replaced || !!pane.sessionInfo.writeFailed
        text: pane.sessionInfo.replaced
            ? d.t("本机剪贴板有新内容，已保留。需要原内容时请在 Windows 重新复制。","本機剪貼簿有新內容，已保留。需要原內容時請在 Windows 重新複製。","The local clipboard changed. To get the previous item, copy it again on Windows.")
            : d.t("上次接收的内容未能写入本机剪贴板，请重新复制。","上次接收的內容未能寫入本機剪貼簿，請重新複製。","The last item could not be written to this clipboard. Copy it again.") }
}
