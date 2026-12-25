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
    readonly property string receipt: sessionInfo.receipt || ""
    property var sample: ({})
    readonly property bool previewing: !!sample.thumbnail || sample.sample !== undefined
    function hideSample() {
        autoHide.stop()
        sample = {}
    }
    function showSample(expected: string) {
        if (!expected || expected !== receipt || !visible) return
        sample = d.session.drops.previewReceived(expected)
        if (previewing) autoHide.restart()
        else toast(d.t("内容已变化","內容已變更","Clipboard changed"))
    }
    onVisibleChanged: if (!visible) hideSample()
    onReceiptChanged: hideSample()
    Timer { id: autoHide; interval: 15000; onTriggered: pane.hideSample() }
    Connections {
        target: pane.Window.window
        function onActiveChanged() { if (!pane.Window.window?.active) pane.hideSample() }
    }
    function reset() {
        formats = sessionInfo.mode ? sessionInfo.formats & granted : granted
        styled = !!(formats & 512) && !!sessionInfo.rich
    }
    onGrantedChanged: reset()
    onSessionInfoChanged: if (sessionInfo.mode) reset()
    Component.onCompleted: reset()
    function apply(mode: int) {
        if (!api.synchronize(formats ? mode : 0, formats, styled)) {
            reset()
            toast(d.t("暂时无法连接剪贴板","暫時無法連線剪貼簿","Clipboard channel unavailable"))
        }
    }
    function allow(bit: int, value: bool) {
        formats = value ? formats | bit : formats & ~bit
        if (!(formats & 512)) styled = false
        if (sessionInfo.mode) apply(sessionInfo.mode)
    }
    ZText { d: pane.d; Layout.fillWidth: true; muted: true; wrap: true
        visible: !!pane.sessionInfo.staging || !!pane.sessionInfo.pastedFiles || !!pane.sessionInfo.copyFailed
        text: pane.sessionInfo.copyPaused ? d.t("复制已暂停，请在「文件」继续传输。","複製已暫停，請在「檔案」繼續傳輸。","Copy paused. Resume the transfer in Files.")
            : pane.sessionInfo.staging && pane.sessionInfo.copyPercent >= 0
              ? d.t("正在复制文件 %1%","正在複製檔案 %1%","Copying files %1%").arg(pane.sessionInfo.copyPercent)
            : pane.sessionInfo.staging ? d.t("正在准备文件 %1 / %2","正在準備檔案 %1 / %2","Preparing files %1 / %2").arg(pane.sessionInfo.fileCount - pane.sessionInfo.pendingFiles).arg(pane.sessionInfo.fileCount)
            : pane.sessionInfo.copyFailed ? d.finderCopyFailure(pane.sessionInfo)
            : d.t("已准备 %1 项，去访达按 ⌘V 粘贴","已準備 %1 個項目，到 Finder 按 ⌘V 貼上","%1 ready. Press ⌘V in Finder to paste.").arg(pane.sessionInfo.fileCount) }
    ZText {
        d: pane.d; Layout.fillWidth: true; wrap: true; muted: true
        visible: !!pane.sessionInfo.pasteRevision
        text: pane.sessionInfo.pasteReady
            ? d.t("剪贴板已同步，在 Windows 窗口按 ⌘V 粘贴。","剪貼簿已同步，在 Windows 視窗按 ⌘V 貼上。","Clipboard ready. Press ⌘V in a Windows window.")
            : pane.sessionInfo.pasteWaiting
            ? d.t("正在同步剪贴板…","正在同步剪貼簿…","Syncing clipboard…")
            : d.t("剪贴板内容已改变或未写入，请重新复制。","剪貼簿內容已變更或未寫入，請重新複製。","Clipboard changed or write failed. Copy again.")
    }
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
            text: pane.granted && !pane.formats
                ? d.t("请先开启下方至少一种内容，再选择同步方向。","請先開啟下方至少一種內容，再選擇同步方向。","Enable at least one type below to choose a sync direction.")
                : !pane.granted ? d.t("连接时在 Windows 分项允许剪贴板后，才能在此开启。","連線時在 Windows 個別允許剪貼簿後，才能在此開啟。","Allow individual clipboard types on Windows when connecting.")
             : d.t("只同步双方确认后新复制的内容。接收会替换系统剪贴板，已标为保密的内容会跳过。","只同步雙方確認後新複製的內容。接收會取代系統剪貼簿，已標為保密的內容會略過。","Only new copies after confirmation are shared. Incoming items replace the clipboard. Marked confidential items are skipped.") }
    }
    Box {
        d: pane.d
        gap: 10
        visible: pane.granted > 0
        PanelTitle {
            d: pane.d
            glyph: "copy"
            text: d.t("最近内容","最近內容","Latest item")
            ZButton {
                d: pane.d; small: true; visible: !!pane.receipt
                objectName: "previewReceived"
                property string selectedReceipt: ""
                text: pane.previewing ? d.t("收起","收起","Hide") : d.t("预览","預覽","Preview")
                onPressed: selectedReceipt = pane.receipt
                onClicked: pane.previewing ? pane.hideSample() : pane.showSample(selectedReceipt)
            }
        }
        ZText {
            d: pane.d; muted: true; wrap: true; Layout.fillWidth: true
            visible: !pane.receipt
            text: pane.sessionInfo.mode & 2
                ? d.t("收到文字或图片后，可以在此预览或拖出。仅保留当前剪贴板内容。","收到文字或圖片後，可在此預覽或拖出。僅保留目前的剪貼簿內容。","Preview or drag the latest text or image received from Windows. No history is kept.")
                : d.t("开启 Windows → Mac 或双向同步后可预览收到的内容。","開啟 Windows → Mac 或雙向同步後可預覽收到的內容。","Enable Windows → Mac or both ways to preview incoming items.")
        }
        ClipboardSample { d: pane.d; item: pane.sample; visible: pane.previewing }
        Rectangle {
            visible: !!pane.receipt
            Layout.fillWidth: true; implicitHeight: 42; color: pane.d.active; radius: 10
            objectName: "receivedDrag"
            ZText { d: pane.d; anchors.fill: parent; anchors.margins: 10; color: d.accent; strong: true
                text: d.t("从这里拖出刚接收的文字或图片","從此處拖出剛接收的文字或圖片","Drag the latest received text or image from here") }
            HoverHandler { cursorShape: Qt.OpenHandCursor }
            DragHandler {
                target: null
                property string selectedReceipt: ""
                onCentroidChanged: {
                    if (!active && centroid.pressedButtons === Qt.NoButton) selectedReceipt = ""
                    else if (!active && !selectedReceipt) selectedReceipt = pane.receipt
                }
                onActiveChanged: {
                    if (active && (selectedReceipt !== pane.receipt || !pane.d.session.drops.dragReceived()))
                        pane.toast(pane.d.t("内容已变化","內容已變更","Clipboard changed"))
                    if (!active) selectedReceipt = ""
                }
            }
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
                ? d.t("用 ⌘C、⌘V 复制，每次最多 32 项。粘贴到访达前请等菜单栏提示就绪，超过 512 MiB 请用文件传输。",
                      "用 ⌘C、⌘V 複製，每次最多 32 項。貼到 Finder 前請等選單列提示就緒，超過 512 MiB 請用檔案傳輸。",
                      "Copy up to 32 items with ⌘C and ⌘V. Wait for the menu bar before pasting in Finder. For more than 512 MiB, use Files.")
                : d.t("仅限已授权的同一目录，在这里粘贴才传输。","僅限已授權的同一目錄，在此貼上才傳送。","Copy items from one authorized folder. Transfer starts when you paste here.")
            onUpdateValue: value => pane.allow(2048,value) }
        ZButton {
            d: pane.d; small: true; objectName: "prepareFinder"
            property string chosenOffer: ""
            property string chosenJob: ""
            readonly property bool cancelling: !!pane.sessionInfo.finderJob
            visible: cancelling || !!pane.sessionInfo.finderOffer
            glyph: cancelling ? "close" : "copy"
            text: cancelling ? d.t("取消复制到访达","取消複製到 Finder","Cancel Finder copy")
                             : d.t("准备在访达粘贴","準備在 Finder 貼上","Prepare for Finder")
            hint: cancelling ? "" : d.t("准备好后到访达按 ⌘V","準備好後到 Finder 按 ⌘V","Press ⌘V in Finder when ready")
            onPressed: {
                chosenOffer = pane.sessionInfo.finderOffer || ""
                chosenJob = pane.sessionInfo.finderJob || ""
            }
            onClicked: {
                if (chosenJob) pane.api.cancelFinder(chosenJob)
                else if (!pane.api.prepareFinder(chosenOffer) && !pane.sessionInfo.copyFailed)
                    pane.toast(d.t("剪贴板已变化，请重新复制。","剪貼簿已變更，請重新複製。","Clipboard changed. Copy again."))
            }
        }
        RowLayout {
            visible: pane.sessionInfo.files > 0 && !pane.sessionInfo.staging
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
