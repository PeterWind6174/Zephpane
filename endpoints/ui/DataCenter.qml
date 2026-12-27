pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Item {
    id: dataPage
    objectName: "dataPage"
    required property Design d
    readonly property var f: d.session.transfers
    readonly property var info: f.state
    readonly property var delivery: info.lastFinished || ({})
    readonly property bool awaitingSave: !!info.open && !info.active && !!info.saving
    readonly property bool queueBusy: !!(info.active || info.pending || info.saving || info.mutating)
    readonly property bool renewData: !!d.session.canRenewData && !info.allowed
    readonly property int waitingCopies: f.waitingCopies ?? 0
    readonly property var receipts: visible && tab === 1 && !d.session.secureDesktop ? d.session.drops.receipts : []
    readonly property bool canSend: !filesOnly && !!info.upload && !d.session.paused
    function sendDocuments(): void {
        if (!canSend) return
        if (tab === 0 && macPane.selected.length === 1) {
            const item = macPane.rows.find(r => r.path === macPane.selected[0])
            if (item && !item.folder) { macPane.review(item); return }
        }
        if (!d.session.drops.chooseDocuments())
            toast(d.t("无法打开文件选择窗口，请检查连接和发送权限。","無法打開檔案選擇視窗，請檢查連線和傳送權限。","Check the connection and file permissions before choosing documents."))
    }
    function clearRecords(): void {
        f.clearHistory()
        d.session.drops.clearReceipts()
    }
    // Keep movement between the two lists in Qt. Only a pointer leaving
    // this window needs a system drag session or a Finder file promise.
    property var fileDrag: null
    property point filePoint
    readonly property var targetPane: fileDrag ? (fileDrag.source.host ? macPane : windowsPane) : null
    readonly property bool overTarget: !!targetPane && targetPane.visible &&
                                       targetPane.contains(targetPane.mapFromItem(null, filePoint))
    function beginFileDrag(source: FilePane, items: var, point: point) {
        if (!visible || tab !== 0 || !source.visible || !items.length || info.loading) return
        fileDrag = {source, items, local: info.local, remote: info.remote}
        moveFileDrag(source, point)
    }
    function moveFileDrag(source: FilePane, point: point) {
        if (!fileDrag || fileDrag.source !== source) return
        filePoint = point
        const content = Window.window?.contentItem
        if (!content || content.contains(content.mapFromItem(null, point))) return
        const items = fileDrag.items
        fileDrag = null
        const ok = source.host ? d.session.drops.dragRemoteFiles(items) : d.session.drops.dragFiles(items)
        if (!ok) toast(d.t("请刷新后重新选择，最多 32 项。","請重新整理後選取，最多 32 項。","Refresh and select up to 32 items."))
    }
    function endFileDrag(source: FilePane, point: point) {
        if (!fileDrag || fileDrag.source !== source) return
        filePoint = point
        const batch = fileDrag
        const copy = overTarget && source.visible && source.canCopy && tab === 0 &&
                     info.open && !info.loading && info.remote === batch.remote && info.local === batch.local
        fileDrag = null
        if (copy) source.copySelected(batch.items)
    }
    onVisibleChanged: if (!visible) { fileDrag = null; copyNotice.stop() }
    // A small copy can finish before the progress bar paints. Keep its
    // actual destination visible in the hint row, without opening a window.
    Timer {
        id: copyNotice
        interval: 7000
        readonly property real sequence: dataPage.delivery.seq ?? 0
        onSequenceChanged: {
            if (dataPage.visible && dataPage.tab === 0 && dataPage.info.open && dataPage.delivery.paneCopy)
                restart()
            else stop()
        }
    }
    Shortcut { sequence: "Escape"; enabled: !!dataPage.fileDrag; onActivated: dataPage.fileDrag = null }
    Rectangle {
        visible: !!dataPage.fileDrag
        z: 8; enabled: false
        color: dataPage.d.panel; border.color: dataPage.d.accent; radius: 10
        width: dragText.implicitWidth + 24; height: 33
        readonly property point cursor: visible ? dataPage.mapFromItem(null, dataPage.filePoint) : Qt.point(0,0)
        x: Math.max(0, Math.min(parent.width - width, cursor.x + 12))
        y: Math.max(0, Math.min(parent.height - height, cursor.y + 18))
        ZText {
            id: dragText
            d: dataPage.d; anchors.centerIn: parent; color: d.accent; strong: true; px: 12
            readonly property int count: dataPage.fileDrag?.items.length || 0
            text: dataPage.overTarget && dataPage.fileDrag.source.canCopy
                ? d.t("松开以复制 ","放開以複製 ","Release to copy ") + count + d.t(" 项"," 項",count === 1 ? " item" : " items")
                : count + d.t(" 个项目"," 個項目",count === 1 ? " item" : " items")
        }
    }
    property int tab: 0
    // Includes the completion tick when the active job leaves the inline queue.
    readonly property bool inlineProgressVisible: visible && info.open && (tab === 0 || tab === 1)
    readonly property bool browsePersonal: visible && !!info.allowed && !info.open &&
        ((tab === 0 && !!info.locations?.length) || (tab === 1 && waitingCopies > 0))
    onBrowsePersonalChanged: if (browsePersonal) Qt.callLater(startPersonal)
    function startPersonal(): void {
        if (browsePersonal && !info.error) f.start()
    }
    readonly property bool filesOnly: d.session.transfersOnly
    onFilesOnlyChanged: if (filesOnly && (tab === 2 || tab === 4)) tab = 0
    onTabChanged: {
        fileDrag = null
        copyNotice.stop()
        if (filesOnly && (tab === 2 || tab === 4)) tab = 0
    }
    Connections {
        target: dataPage.d.session.documents
        function onShowDocuments() { dataPage.tab = 6 }
        function onDirectResult(phase: string) {
            if (phase === "conflict")
                dataPage.toast(dataPage.d.t("已保留原件和冲突副本，可在传输队列查看位置。","已保留原檔和衝突副本，可在傳輸佇列查看位置。","Both versions were kept. See Transfers for the conflict copy."))
            else if (phase === "manualReturn")
                dataPage.toast(dataPage.d.t("无法确认文档已关闭，请在「文件 → 文档」手动取回。","無法確認文件已關閉，請在「檔案 → 文件」手動取回。","Couldn’t confirm the document was closed. Retrieve it in Files → Documents."))
            else if (phase === "openFailed")
                dataPage.toast(dataPage.d.t("文件已送达，Windows 未能打开。请到「文件 → 文档」查看。","檔案已送達，Windows 未能開啟。請到「檔案 → 文件」查看。","File sent, but Windows could not open it. Check Files → Documents."))
            else if (phase === "savedWindows")
                dataPage.toast(dataPage.d.t("已写回 Windows，可在传输队列恢复备份。","已寫回 Windows，可在傳輸佇列回復備份。","Saved to Windows. You can restore the backup in Transfers."))
            else if (phase === "writebackError")
                dataPage.toast(dataPage.d.t("写回未完成，请在传输队列中查看。","寫回未完成，請在傳輸佇列中查看。","Could not save to Windows. Check Transfers."))
            else if (phase === "pasteRejected")
                dataPage.toast(dataPage.d.t("请从访达复制最多 32 个本地文件或文件夹，再到 Windows 粘贴。","請從 Finder 複製最多 32 個本機檔案或資料夾，再到 Windows 貼上。","Copy up to 32 local files or folders from Finder and paste in Windows."))
            else if (phase === "pasteInterrupted")
                dataPage.toast(dataPage.d.t("未收到粘贴确认，请查看 Windows 目标位置再重试。","未收到貼上確認，請先查看 Windows 目標位置再重試。","Paste wasn’t confirmed. Check the Windows destination before retrying."))
            else if (phase === "error")
                dataPage.toast(dataPage.d.t("传输未完成，请在文档中查看","傳送未完成，請在文件中查看","Transfer failed. Check Documents."))
            else if (phase === "saved")
                dataPage.toast(dataPage.d.t("已写回 Mac","已寫回 Mac","Saved to Mac"))
        }
    }
    Connections {
        target: dataPage.d.session.sharing
        function onFinderCopyFailed() {
            dataPage.toast(dataPage.d.finderCopyFailure(dataPage.d.session.sharing.clip))
        }
    }
    Connections {
        target: dataPage.d.session.drops
        function onShowClipboard() { dataPage.tab = 2 }
    }
    signal devices()
    signal floatProgress()
    signal toast(string text)
    function windowsPath(path: string): string {
        return d.windowsPath(path)
    }
    function bytes(n: real): string {
        return d.fileSize(n)
    }
    function reason(n: int): string {
        switch (n) {
        case -2: return d.t("没有权限或授权已撤销","無權限或授權已撤銷","Access denied or revoked")
        case -3: return d.t("路径不可用，请检查链接和名称","路徑不可用，請檢查連結和名稱","Check names and links in the path")
        case -4: return d.t("文件已移走","檔案已移走","File not found")
        case -5: return d.t("文件正忙、名称已被占用或队列已满","檔案忙碌、名稱已被佔用或佇列已滿","File in use, name taken or queue full")
        case -7: return d.t("校验失败，保留原件","驗證失敗，已保留原件","Checksum failed. Original preserved.")
        case -9: return d.t("源文件已更改","來源檔案已變更","Source changed")
        case -11: return d.t("超出传输大小或数量限制","超出大小或數量上限","Too many entries or too large")
        case -12: return d.t("已取消","已取消","Canceled")
        case -13: return d.t("空间不足","空間不足","Disk full")
        default: return n ? d.t("无法完成传输","無法完成傳輸","Transfer failed") + " (" + n + ")" : ""
        }
    }
    readonly property bool canSubmit: info.open && !queueBusy && !info.loading && !info.paused && !info.syncing
    function destination(row): string {
        const path = row.target || row.destination || (row.recycled || row.recovered ? row.name : "")
        return !path ? "" : row.down ? "Mac   " + (row.directory || "Exchange") + "/" + path : "Windows   " + windowsPath(path)
    }
    function interruption(row): string {
        if (row.committing)
            return d.t("未收到完成确认，请先检查目标位置。再次复制可能产生副本。","未收到完成確認，請先檢查目標位置。再次複製可能產生副本。","Check the destination first. The file may already be there.")
        if (!row.sha)
            return d.t("尚未核对内容，开始时将复制当前版本。","尚未核對內容，開始時將複製目前版本。","Contents not yet verified. Starting will copy the current version.")
        return d.t("已暂停，继续前将核对原文件。","已暫停，繼續前將核對原檔案。","Paused. The original will be verified before resuming.")
    }
    ZSheet {
        id: restore
        d: dataPage.d; glyph: "time"
        property var record: ({})
        property bool asCopy: false
        readonly property bool supported: !!dataPage.info.restoreCopy || !!record.down
        readonly property bool occupied: !!record.recycled &&
            dataPage.f.remote.some(item => item.path === record.target)
        function review(row: var): void {
            record = row
            asCopy = supported && occupied
            open()
        }
        onClosed: record = ({})
        title: record.recycled ? d.t("恢复已移除的文件","回復已移除的檔案","Restore removed file")
                               : d.t("恢复写回前的备份","回復寫回前的備份","Restore previous version")
        ZDetail { d: restore.d; label: d.t("原位置","原始位置","Original location"); value: dataPage.destination(restore.record) }
        ZDetail { d: restore.d; label: d.t("备份","備份","Backup"); value: restore.record.backup || "" }
        ZText {
            d: restore.d; Layout.fillWidth: true; wrap: true
            color: restore.occupied ? d.warning : d.quiet
            text: restore.asCopy ? (restore.occupied
                ? d.t("原位置已有同名文件。将恢复为单独副本，保留现有内容。","原位置已有同名檔案。將回復成獨立副本，保留現有內容。","This name is in use. Keep the current file and restore a separate copy.")
                : d.t("保留当前版本，在原目录另存一份。","保留目前版本，在原資料夾另存一份。","Keep the current version and save a copy in the same folder."))
                : restore.record.recycled
                ? d.t("恢复到 Windows 原目录。遇到重名时停止，不会覆盖。","回復到 Windows 原資料夾。遇到重名時停止，不會覆寫。","Restore to the original folder in Windows. Stop if the name is in use.")
                : d.t("先备份当前版本。若文件已被修改，自动恢复为新副本。","先備份目前版本。若檔案已被修改，自動回復為新副本。","Back up the current version first. If it has changed, keep both versions.")
        }
        ZToggle {
            d: restore.d; objectName: "restoreAsCopy"; Layout.fillWidth: true
            visible: restore.supported; on: restore.asCopy
            text: d.t("恢复为单独副本","回復為獨立副本","Restore as a separate copy")
            onUpdateValue: value => restore.asCopy = value
        }
        actions: [
            Item { Layout.fillWidth: true },
            ZButton { d: restore.d; text: d.t("取消","取消","Cancel"); onClicked: restore.close() },
            ZButton {
                d: restore.d; primary: true; objectName: "commitRestore"
                text: restore.asCopy ? d.t("恢复为副本","回復為副本","Restore copy") : d.t("恢复文件","回復檔案","Restore file")
                enabled: dataPage.canSubmit && !!restore.record.restore &&
                         (restore.record.recycled ? dataPage.info.recycle : dataPage.info.writeback)
                onClicked: {
                    if (!dataPage.f.restore(restore.record.restore, restore.asCopy)) dataPage.toast(dataPage.reason(-5))
                    restore.close()
                }
            }
        ]
    }
    ZSheet {
        id: inspection
        objectName: "transferInspection"
        d: dataPage.d; glyph: "transfer"; title: d.t("传输详情","傳輸詳細資料","Transfer details")
        property var record: ({})
        onClosed: record = ({})
        ZText {
            d: inspection.d; Layout.fillWidth: true; wrap: true; strong: true
            color: inspection.record.interrupted ? d.warning : inspection.record.status ? d.danger : d.success
            text: inspection.record.interrupted ? dataPage.interruption(inspection.record)
                : dataPage.reason(inspection.record.status || 0) ||
                 (inspection.record.asCopy || inspection.record.conflict ? d.t("已保留副本","已保留副本","Separate copy saved") : d.t("已完成","已完成","Completed"))
        }
        ZDetail { d: inspection.d; label: d.t("来源","來源","Source"); value: inspection.record.name || "" }
        ZDetail { d: inspection.d; label: d.t("位置","位置","Location"); value: dataPage.destination(inspection.record) }
        ZDetail { d: inspection.d; label: d.t("备份","備份","Backup"); value: inspection.record.backup || "" }
        ZDetail { d: inspection.d; label: d.t("已传输","已傳輸","Transferred"); value: inspection.record.bytes ? dataPage.bytes(inspection.record.bytes) : "" }
        ZDetail { d: inspection.d; label: d.t("已续传","已續傳","Resumed from"); value: inspection.record.resumed ? dataPage.bytes(inspection.record.resumed) : "" }
        ZDetail { d: inspection.d; label: "SHA-256"; value: inspection.record.sha || ""; monospaced: true }
        actions: [
            ZButton {
                d: inspection.d; glyph: "folder"; objectName: "locateTransfer"
                text: d.t("在文件中定位","在檔案中定位","Show in Files")
                visible: !!inspection.record.target && !inspection.record.status && !inspection.record.interrupted &&
                         !inspection.record.directory && !inspection.record.localEdit && !inspection.record.recycled &&
                         (inspection.record.down || !!dataPage.info.download)
                enabled: dataPage.info.open && !dataPage.info.loading && !dataPage.queueBusy && !dataPage.info.paused &&
                         !dataPage.info.syncing && !dataPage.f.syncState.phase
                onClicked: {
                    const found = dataPage.f.locate(inspection.record)
                    inspection.close()
                    if (found) dataPage.tab = 0
                    else dataPage.toast(d.t("无法定位，请刷新目录。","無法定位，請重新整理目錄。","Could not locate the item. Refresh the folder."))
                }
            },
            Item { Layout.fillWidth: true },
            ZButton { d: inspection.d; primary: true; text: d.t("完成","完成","Done"); onClicked: inspection.close() }
        ]
    }
    ZSheet {
        id: erase
        d: dataPage.d; glyph: "trash"; title: d.t("清空传输记录？","清除傳輸記錄？","Clear transfer history?")
        ZText {
            d: erase.d; Layout.fillWidth: true; wrap: true
            text: d.t("清空后无法从这里恢复备份或重试任务。已传输的文件和磁盘上的备份会保留。","清除後無法從這裡回復備份或重試工作。已傳輸的檔案與磁碟上的備份會保留。","You will lose the restore and retry actions. Transferred files and backups will remain on disk.")
        }
        actions: [
            Item { Layout.fillWidth: true },
            ZButton { d: erase.d; text: d.t("取消","取消","Cancel"); onClicked: erase.close() },
            ZButton { d: erase.d; danger: true; text: d.t("清空记录","清除記錄","Clear history")
                onClicked: { erase.close(); dataPage.clearRecords() } }
        ]
    }
    Connections {
        target: dataPage.f
        function onListsChanged() {
            if (restore.visible && !dataPage.f.history.some(item => item.restore === restore.record.restore)) restore.close()
            if (!dataPage.f.history.length) { inspection.close(); erase.close() }
        }
    }
    ColumnLayout {
        anchors.fill: parent; anchors.margins: dataPage.d.gutter(dataPage.width)
        anchors.topMargin: 2; anchors.bottomMargin: 16; spacing: 13
        RowLayout {
            Layout.fillWidth: true; spacing: 9
            Rectangle { implicitHeight: 7; implicitWidth: 7; radius: 4; color: dataPage.d.session.connected ? dataPage.d.success : dataPage.d.quiet }
            ZText {
                d: dataPage.d; Layout.fillWidth: true; px: 12
                text: !d.session.connected ? d.t("未连接设备","未連線裝置","No device connected")
                    : d.session.deviceName + (dataPage.filesOnly ? d.t("  ·  仅文件与端口","  ·  僅檔案與連接埠","  ·  Files & ports only") : "")
                color: d.session.connected ? d.success : d.quiet
            }
            ZButton { d: dataPage.d; objectName: "filesDevice"; quiet: true; small: true; glyph: "devices"
                visible: !d.session.connected
                text: d.t("选择设备","選取裝置","Devices"); onClicked: dataPage.devices() }
            ZButton { d: dataPage.d; glyph: "folder"; visible: dataPage.info.open && dataPage.tab === 0
                small: true; quiet: true; text: "Finder"; hint: d.t("在 Finder 中打开","在 Finder 中開啟","Show in Finder")
                onClicked: if (!dataPage.f.reveal()) dataPage.toast(dataPage.reason(-3)) }
            ZButton { d: dataPage.d; objectName: "clearTransfers"; visible: dataPage.tab === 1
                enabled: dataPage.f.history.length > 0 || dataPage.receipts.length > 0
                small: true; glyph: "trash"; text: d.t("清空记录","清除記錄","Clear list")
                onClicked: dataPage.f.history.some(item => item.restore || item.retry) ? erase.open() : dataPage.clearRecords() }
            ZButton {
                d: dataPage.d; visible: d.session.canHideForTransfers; small: true; glyph: "transfer"
                text: d.t("仅保留文件与端口","僅保留檔案與連接埠","Keep files & ports")
                hint: d.t("收起画面，关闭隐私屏、剪贴板同步和声音。传输与端口转发继续。","收起畫面，關閉隱私螢幕、剪貼簿同步和聲音。傳輸與連接埠轉送繼續。","Hide video and turn off privacy screen, clipboard and audio. Transfers and ports stay active.")
                onClicked: if (!d.session.hideForTransfers()) dataPage.toast(d.t("画面未能收起，请稍后重试","無法收起畫面，請稍後重試","Could not hide video. Try again."))
            }
            ZButton { d: dataPage.d; visible: dataPage.filesOnly; small: true; glyph: "play"
                text: d.t("恢复画面","恢復畫面","Show desktop"); onClicked: d.session.setBackground(false) }
            ZButton { d: dataPage.d; visible: dataPage.filesOnly; small: true; danger: true
                text: d.stopTitle; onClicked: d.session.endSession() }
        }
        FileTabs {
            d: dataPage.d; current: dataPage.tab
            filesOnly: dataPage.filesOnly
            compareEnabled: !!dataPage.info.open && !!dataPage.info.compare
            onPicked: value => dataPage.tab = value
        }
        PendingEditRow {
            d: dataPage.d
            active: dataPage.tab < 2
            onReview: dataPage.tab = 6
        }
        RowLayout {
            visible: dataPage.waitingCopies > 0 && dataPage.tab < 2
            Layout.fillWidth: true
            ZText {
                d: dataPage.d; Layout.fillWidth: true; wrap: true; color: d.warning
                text: d.t("上次连接中断，%1 个文件等你确认。","上次連線中斷，%1 個檔案等你確認。","Review interrupted copies (%1).").arg(dataPage.waitingCopies)
            }
            ZButton {
                d: dataPage.d; small: true; visible: dataPage.tab !== 1 || !dataPage.info.open
                text: d.t("查看任务","檢視工作","Review transfers")
                onClicked: { dataPage.tab = 1; if (!dataPage.info.open) dataPage.f.start() }
            }
        }
        ZText { d: dataPage.d; visible: !!dataPage.info.error && dataPage.tab < 2; color: d.danger
            text: dataPage.reason(dataPage.info.error); Layout.fillWidth: true }
        Rectangle {
            visible: dataPage.tab === 0 && !dataPage.info.open
            Layout.fillHeight: true; Layout.fillWidth: true
            radius: 16; color: dataPage.d.panel; border.color: dataPage.d.line
            ColumnLayout {
                width: Math.min(450,parent.width-52); anchors.centerIn: parent; spacing: 14
                Rectangle { Layout.alignment: Qt.AlignHCenter; implicitWidth: 60; implicitHeight: 60; radius: 18; color: dataPage.d.active
                    Glyph { anchors.centerIn: parent; name: "transfer"; size: 30; ink: dataPage.d.accent } }
                ZText { d: dataPage.d; px: 19; strong: true; Layout.alignment: Qt.AlignHCenter
                    text: dataPage.info.selectedFolder ? d.t("Windows 已选定本次共享目录","Windows 已選取本次共享目錄","Windows selected a shared folder")
                        : !dataPage.d.session.connected ? d.t("连接后浏览文件","連線後瀏覽檔案","Connect to browse files")
                        : d.t("在两台电脑间传输文件","在兩部電腦間傳送檔案","Transfer files between devices") }
                ZText { d: dataPage.d; wrap: true; muted: true; horizontalAlignment: Text.AlignHCenter; Layout.fillWidth: true
                    text: dataPage.info.allowed ? d.t("仅传输所选文件与目录。重名文件保留两份，重新选择中断的任务可校验续传。","只傳送選取的檔案與目錄。同名檔案保留兩份，重新選取可續傳。","Only the items you select are copied. Both copies are kept on a name conflict. Select the same file again to resume.")
                        : dataPage.renewData ? d.renewDataHint
                        : dataPage.d.session.connected ? d.t("当前连接未授权文件访问。","目前連線未授權檔案存取。","File access is off for this session.")
                        : d.t("打开一台自己的 Windows 设备，即可浏览、发送和取回文件。","開啟自己的 Windows 裝置即可瀏覽、傳送及取回檔案。","Connect to your Windows PC to browse, send and receive files.") }
                ZButton { d: dataPage.d; objectName: "startFiles"; primary: true; Layout.topMargin: 7; Layout.alignment: Qt.AlignHCenter
                    enabled: dataPage.renewData || dataPage.info.allowed || !dataPage.d.session.connected
                    text: dataPage.renewData ? d.renewDataTitle : dataPage.d.session.connected ? d.t("浏览文件","瀏覽檔案","Browse files") : d.t("选择设备","選取裝置","Choose device")
                    onClicked: {
                        if (dataPage.renewData) {
                            if (!d.session.renewSessionData()) dataPage.toast(d.t("请从设备页重新连接","請從裝置頁重新連線","Reconnect from Devices"))
                        } else if (d.session.connected) dataPage.f.start()
                        else dataPage.devices()
                    } }
            }
        }
        RowLayout {
            enabled: !dataPage.info.syncing
            visible: dataPage.tab === 0 && dataPage.info.open
            Layout.fillHeight: true; Layout.fillWidth: true; spacing: 14
            FilePane { id: macPane; d: dataPage.d; host: false; center: dataPage; objectName: "macFiles" }
            FilePane { id: windowsPane; d: dataPage.d; host: true; center: dataPage; objectName: "windowsFiles" }
        }
        ListView {
            id: log
            visible: dataPage.tab === 1
            Layout.fillHeight: true; Layout.fillWidth: true; clip: true; spacing: 7
            model: dataPage.f.history
            header: Item {
                width: log.width
                height: summary.visible ? summary.implicitHeight + 9 : 0
                DropReceipts {
                    id: summary
                    objectName: "queueDrops"
                    width: parent.width
                    d: dataPage.d; receipts: dataPage.receipts
                }
            }
            onVisibleChanged: if (visible) Qt.callLater(positionViewAtBeginning)
            ScrollBar.vertical: ScrollBar {}
            ColumnLayout {
                objectName: "queueEmpty"
                anchors.centerIn: parent; visible: !log.count && !dataPage.queueBusy && !dataPage.receipts.length; spacing: 12
                Glyph { name: "transfer"; size: 32; ink: dataPage.d.quiet; Layout.alignment: Qt.AlignHCenter }
                ZText { d: dataPage.d; muted: true; text: d.t("本次会话还没有传输","本次連線還沒有傳輸","No transfers in this session") }
                ZButton { d: dataPage.d; Layout.alignment: Qt.AlignHCenter; glyph: "folder"
                    text: d.t("浏览文件","瀏覽檔案","Browse files")
                    onClicked: dataPage.tab = 0 }
            }
            delegate: Rectangle {
                id: record
                required property var modelData
                width: log.width - 10; height: details.implicitHeight + 26; color: dataPage.d.panel; radius: 11; border.color: dataPage.d.line
                ColumnLayout {
                    id: details
                    x: 14; y: 13; width: parent.width - 28; spacing: 5
                    RowLayout {
                        ZText { d: dataPage.d; Layout.fillWidth: true; strong: true
                            Accessible.name: text + " · " + recordStatus.text
                            text: (record.modelData.recycled ? d.t("Windows 移除   ","Windows 移除   ","Windows remove   ")
                              : record.modelData.folderCreated ? (record.modelData.down ? "Mac   " : "Windows   ") + d.t("新建目录   ","新增資料夾   ","New folder   ")
                              : record.modelData.localEdit ? d.t("Mac 写回   ","Mac 寫回   ","Mac update   ") : record.modelData.restored ? (record.modelData.down ? "Mac   " : "Windows   ") + d.t("恢复  ","回復  ","Restore  ")
                              : (record.modelData.down ? "Windows → Mac   " : "Mac → Windows   ")) + record.modelData.name }
                        ZText { d: dataPage.d; muted: true; visible: !record.modelData.recycled && !record.modelData.recovered && !record.modelData.folderCreated; text: dataPage.bytes(record.modelData.bytes) }
                        ZButton { d: dataPage.d; small: true; quiet: true; text: d.t("查看","檢視","Details")
                            objectName: "transferDetails"
                            onClicked: { inspection.record = record.modelData; inspection.open() } }
                        ZButton { d: dataPage.d; small: true; glyph: "refresh"; visible: !!record.modelData.retry
                            objectName: "retryTransfer"
                            text: !record.modelData.interrupted ? d.t("重试","重試","Retry")
                                : record.modelData.committing ? d.t("再次复制","再次複製","Copy again")
                                : !record.modelData.sha ? d.t("开始复制","開始複製","Start copy")
                                : d.t("继续复制","繼續複製","Resume copy")
                            enabled: dataPage.canSubmit; hint: dataPage.destination(record.modelData)
                            onClicked: if (!dataPage.f.retry(record.modelData.retry)) dataPage.toast(dataPage.reason(-5)) }
                        ZButton { d: dataPage.d; small: true; quiet: true; glyph: "close"
                            objectName: "dismissInterruptedCopy"; visible: !!record.modelData.interrupted
                            hint: d.t("从队列移除，保留文件","從佇列移除，保留檔案","Dismiss and keep files")
                            onClicked: dataPage.f.dismissInterrupted(record.modelData.retry) }
                        ZButton { d: dataPage.d; visible: !!record.modelData.restore; small: true
                            text: d.t("恢复…","回復…","Restore…")
                            objectName: "restoreBackup"
                            enabled: dataPage.canSubmit
                            onClicked: restore.review(record.modelData) }
                    }
                    ZText { id: recordStatus; d: dataPage.d; Layout.fillWidth: true; wrap: true; Accessible.ignored: true
                        color: record.modelData.interrupted ? d.warning : record.modelData.status ? d.danger : record.modelData.conflict ? d.warning : d.success
                        text: record.modelData.interrupted ? dataPage.interruption(record.modelData) + "  "
                            + (record.modelData.total ? dataPage.bytes(record.modelData.bytes) + " / " + dataPage.bytes(record.modelData.total) + "   ·   " : "")
                            + dataPage.destination(record.modelData)
                          : record.modelData.status ? dataPage.reason(record.modelData.status)
                          : (record.modelData.asCopy ? d.t("已另存为 ","已另存為 ","Saved a copy  ") : record.modelData.conflict ? d.t("冲突，另存为 ","衝突，另存為 ","Conflict copy  ") : d.t("已完成  ","已完成  ","Completed  ")) + dataPage.destination(record.modelData)
                            + (record.modelData.backup ? d.t("   备份  ","   備份  ","   Backup  ") + record.modelData.backup : "") }
                }
            }
        }
        DocumentsPane { d: dataPage.d; center: dataPage; visible: dataPage.tab === 6
            Layout.fillWidth: true; Layout.fillHeight: true }
        SyncPane { d: dataPage.d; center: dataPage; visible: dataPage.tab === 5
            Layout.fillWidth: true; Layout.fillHeight: true }
        SoundPane { d: dataPage.d; visible: dataPage.tab === 4
            Layout.fillWidth: true; Layout.fillHeight: true
            onToast: message => dataPage.toast(message) }
        TunnelPane { d: dataPage.d; visible: dataPage.tab === 3
            Layout.fillWidth: true; Layout.fillHeight: true
            onToast: message => dataPage.toast(message) }
        ClipboardPane { d: dataPage.d; visible: dataPage.tab === 2
            Layout.fillWidth: true; Layout.fillHeight: true
            onRequestFiles: dataPage.tab = 0; onToast: message => dataPage.toast(message) }
        RowLayout {
            visible: dataPage.tab === 0 && dataPage.info.open && !queue.visible
            Layout.fillWidth: true; spacing: 8
            ZButton {
                id: copyResult
                objectName: "paneCopyResult"
                d: dataPage.d; small: true; quiet: true; start: true
                Layout.fillWidth: true; Layout.minimumWidth: 0
                visible: copyNotice.running && !!dataPage.delivery.paneCopy
                readonly property var result: dataPage.delivery
                danger: !!result.status && result.status !== -12
                glyph: result.status ? "transfer" : result.savedCopy ? "copy" : "tick"
                trailingGlyph: "chevron"
                text: {
                    if (!visible) return ""
                    const state = result.status ? dataPage.reason(result.status)
                        : result.savedCopy ? d.t("已另存副本","已另存副本","Saved a copy")
                        : d.t("已完成","已完成","Completed")
                    return (result.down ? "Mac" : "Windows") + " · " + state + " · " + result.name
                }
                hint: d.t("查看传输队列","檢視傳輸佇列","View transfers")
                onClicked: dataPage.tab = 1
            }
            ZText {
                visible: !copyResult.visible
                d: dataPage.d; muted: true; px: 12; wrap: true; Layout.fillWidth: true
                text: d.t("在两栏间拖放或勾选后发送。重名保留两份。","在兩欄間拖放或勾選後傳送。同名保留兩份。","Drag between panes or tick items to copy. Keep both versions on a name conflict.")
            }
            ZButton {
                d: dataPage.d; small: true; glyph: "doc"; visible: dataPage.canSend
                text: d.t("发送并打开…","傳送並打開…","Send and open…")
                onClicked: dataPage.sendDocuments()
            }
            ZButton {
                d: dataPage.d; small: true; glyph: "transfer"; visible: !!dataPage.info.compare
                text: d.t("比较文件夹","比較資料夾","Compare folders")
                onClicked: dataPage.tab = 5
            }
        }
        Box {
            id: queue
            visible: dataPage.info.open && (dataPage.tab === 1 ||
                (dataPage.tab === 0 && (dataPage.queueBusy || !!dataPage.info.paused)))
            d: dataPage.d; inset: 13; gap: 9
            RowLayout {
                Layout.fillWidth: true
                ZText { d: dataPage.d; Layout.fillWidth: true; strong: true
                    elide: Text.ElideMiddle
                    text: {
                        const dest = dataPage.awaitingSave && dataPage.delivery.delivering
                            ? dataPage.delivery : dataPage.info
                        const direction = dest.payload || dest.delivering
                            ? (dest.down ? "Windows → Mac   " : "Mac → Windows   ") : ""
                        const title = dest.items > 1 ? d.t("共 %1 项","共 %1 項","%1 items").arg(dest.items)
                            : dest.leaf || dest.name
                        return direction + (title || (dataPage.info.paused ? d.t("队列已暂停","佇列已暫停","Queue paused") : d.t("传输队列","傳輸佇列","Queue")))
                    } }
                ZText { d: dataPage.d; muted: true; px: 12
                    text: {
                        const job = dataPage.info
                        if (dataPage.awaitingSave && !job.pending)
                            return dataPage.delivery.delivering ? dataPage.bytes(dataPage.delivery.bytes) : ""
                        const position = job.batchSize > 1
                            ? d.t("第 %1 / %2 项","第 %1 / %2 項","Item %1 of %2").arg(job.batchIndex).arg(job.batchSize)
                            : d.t("待传 ","待傳 ","Queued ") + job.pending
                        return (job.payload && job.total ? dataPage.bytes(job.bytes) + " / " + dataPage.bytes(job.total) + "    " : "") + position
                    } }
                ZButton {
                    objectName: "floatTransfer"; d: dataPage.d; small: true; glyph: "miniWindow"
                    visible: !!dataPage.info.payload && !!dataPage.info.id
                    hint: d.t("收起主窗口，用浮窗显示进度","收起主視窗，在浮動視窗顯示進度","Minimize to a progress window")
                    onClicked: dataPage.floatProgress()
                }
                ZButton { d: dataPage.d; small: true; glyph: dataPage.info.paused ? "play" : "pause"
                    enabled: !dataPage.info.mutating && (!dataPage.awaitingSave || !!dataPage.info.pending || !!dataPage.info.paused)
                    hint: dataPage.info.paused ? d.t("继续","繼續","Resume") : d.t("暂停","暫停","Pause")
                    onClicked: dataPage.f.pause(!dataPage.info.paused) }
                ZButton { d: dataPage.d; small: true; danger: true; glyph: "close"; enabled: dataPage.info.active && !dataPage.info.mutating
                    hint: d.t("取消当前任务","取消目前工作","Cancel current job"); onClicked: dataPage.f.cancel() }
            }
            Rectangle {
                implicitHeight: 4; Layout.fillWidth: true; color: dataPage.d.faint; radius: 2
                Rectangle {
                    width: parent.width * (dataPage.awaitingSave ? 0.99
                        : dataPage.info.total ? Math.min(0.99, dataPage.info.bytes / dataPage.info.total) : 0)
                    height: 4; radius: 2; color: dataPage.d.accent
                }
            }
            RowLayout {
                ZText { d: dataPage.d; px: 12; muted: true; Layout.fillWidth: true
                    objectName: "queueProgressStatus"
                    text: {
                        const job = dataPage.info
                        if (job.paused) return d.t("队列已暂停","佇列已暫停","Queue paused")
                        if (dataPage.awaitingSave) {
                            if (!dataPage.delivery.delivering) return d.t("等待保存结果…","等待儲存結果…","Waiting for confirmation…")
                            return dataPage.delivery.down
                                ? d.t("访达正在保存…","Finder 正在儲存…","Saving in Finder…")
                                : d.t("正在投递到 Windows 窗口…","正在投遞到 Windows 視窗…","Delivering to the Windows window…")
                        }
                        if (!job.payload) return d.t("重名保留两份 · SHA-256 校验","同名保留兩份 · SHA-256 驗證","Keep both copies · SHA-256")
                        if (!job.total) return d.t("准备文件中…","準備檔案中…","Preparing files…")
                        if (job.bytes >= job.total) return d.t("正在完成…","正在完成…","Finishing…")
                        const parts = [Math.floor(100 * job.bytes / job.total) + "%"]
                        if (job.waiting) parts.push(d.t("等待传输…","等待傳輸…","Waiting…"))
                        if (job.bytesPerSecond > 0) {
                            parts.push(dataPage.bytes(job.bytesPerSecond) + "/s")
                            const eta = d.transferEta(job)
                            if (eta) parts.push(eta)
                        }
                        if (job.resumed) parts.push(d.t("已续传 ","已續傳 ","Resumed from ") + dataPage.bytes(job.resumed))
                        return parts.join("  ·  ")
                    } }
                ZChoice { d: dataPage.d; current: dataPage.info.limit
                    options: [[0,d.t("不限速","不限速","No limit")],[512,"512 KiB/s"],[2048,"2 MiB/s"],[8192,"8 MiB/s"]]
                    onPicked: value => dataPage.f.limit(value) }
            }
        }
    }
}
