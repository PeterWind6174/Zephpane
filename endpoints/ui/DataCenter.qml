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
    property int tab: 0
    readonly property bool browsePersonal: visible && tab === 0 && !!info.allowed &&
                                           !!info.locations?.length && !info.open
    onBrowsePersonalChanged: if (browsePersonal) Qt.callLater(startPersonal)
    function startPersonal(): void {
        if (browsePersonal && !info.error) f.start()
    }
    onVisibleChanged: if (!visible) tools.close()
    component ToolEntry: ZButton {
        required property int page
        d: dataPage.d; quiet: true; start: true; Layout.fillWidth: true
        selected: dataPage.tab === page
        onClicked: {
            tools.close()
            dataPage.tab = page
        }
    }
    Connections {
        target: dataPage.d.session.documents
        function onShowDocuments() { dataPage.tab = 6 }
        function onDirectResult(phase: string) {
            if (phase === "conflict")
                dataPage.toast(dataPage.d.t("已保留原件和冲突副本，可在传输队列查看位置。","已保留原檔和衝突副本，可在傳輸佇列查看位置。","Both versions were kept. See Transfers for the conflict copy."))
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
    signal toast(string text)
    function windowsPath(path: string): string {
        const parts = path.split("/")
        if (!info.locations?.includes(parts[0])) return d.windowsFolder + "/" + path
        parts[0] = parts[0] === "@home" ? d.t("用户目录","使用者目錄","Home") : parts[0].slice(-1) + ":"
        return parts.join("/")
    }
    function bytes(n: real): string {
        let i = 0
        while (n >= 1024 && i < 4) { n /= 1024; ++i }
        return n.toFixed(i ? 1 : 0) + " " + ["B","KiB","MiB","GiB","TiB"][i]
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
    Popup {
        id: restore
        property var record: ({})
        function review(row: var): void { record = row; open() }
        onClosed: record = ({})
        parent: Overlay.overlay; anchors.centerIn: Overlay.overlay; modal: true; width: 462; padding: 21
        background: Rectangle { color: dataPage.d.panel; border.color: dataPage.d.line; radius: 14 }
        contentItem: ColumnLayout {
            spacing: 13
            ZText { d: dataPage.d; px: 16; strong: true
                text: restore.record.recycled ? d.t("恢复移除的文件？","回復移除的檔案？","Restore the removed file?")
                    : d.t("恢复备份？","回復備份？","Restore backup?") }
            ZText { d: dataPage.d; Layout.fillWidth: true; wrap: true; maximumLineCount: 3
                text: restore.record.down ? "Mac   " + (restore.record.directory || "Exchange") + "/" + (restore.record.target ?? "")
                    : "Windows   " + dataPage.windowsPath(restore.record.target ?? "")
                HoverHandler { id: hoverRestore }
                ToolTip.visible: hoverRestore.hovered && truncated; ToolTip.text: text }
            ZText { d: dataPage.d; Layout.fillWidth: true; muted: true; wrap: true; maximumLineCount: 3; visible: !!text; text: restore.record.recycled ? "SHA-256   " + restore.record.sha : restore.record.backup ?? "" }
            ZText { d: dataPage.d; Layout.fillWidth: true; wrap: true
                text: restore.record.recycled ? d.t("恢复到 Windows 原目录。若同名文件已存在，保留两个文件并停止恢复。","回復至 Windows 原資料夾。若同名檔案已存在，保留兩個檔案並停止回復。","Restore to the original Windows folder. An existing name stops the restore and keeps both files.")
                    : d.t("先备份当前版本，再恢复。若目标已改动，恢复到新副本。","先備份目前版本再回復。若目標已變更，回復至新副本。","Back up the current version first. If the destination changed, restore to a separate copy.") }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                ZButton { d: dataPage.d; text: d.t("取消","取消","Cancel"); onClicked: restore.close() }
                ZButton { d: dataPage.d; primary: true; text: restore.record.recycled ? d.t("恢复文件","回復檔案","Restore file") : d.t("恢复备份","回復備份","Restore backup")
                    objectName: "commitRestore"
                    enabled: dataPage.info.open && !!restore.record.restore && (restore.record.recycled ? dataPage.info.recycle : dataPage.info.writeback)
                    onClicked: {
                        if (!dataPage.f.restore(restore.record.restore)) dataPage.toast(dataPage.reason(-5))
                        restore.close()
                    }
                }
            }
        }
    }
    Connections {
        target: dataPage.f
        function onListsChanged() {
            if (restore.visible && !dataPage.f.history.some(item => item.restore === restore.record.restore)) restore.close()
        }
    }
    ColumnLayout {
        anchors.fill: parent; anchors.margins: 22; anchors.topMargin: 2; spacing: 13
        RowLayout {
            Layout.fillWidth: true
            ZChoice {
                d: dataPage.d; current: dataPage.tab
                options: [[0,d.t("浏览","瀏覽","Browse")],[1,d.t("传输队列","傳輸佇列","Transfers")]]
                onPicked: value => dataPage.tab = value
            }
            Item { Layout.fillWidth: true }
            ZButton {
                d: dataPage.d; glyph: "folder"; visible: dataPage.info.open && dataPage.tab === 0
                small: true
                text: "Finder"; hint: d.t("在 Finder 中打开","在 Finder 中開啟","Show in Finder")
                onClicked: if (!dataPage.f.reveal()) dataPage.toast(dataPage.reason(-3))
            }
            ZButton {
                id: more; d: dataPage.d; objectName: "fileTools"; glyph: "down"; small: true
                text: [d.t("工具","工具","Tools"), d.t("工具","工具","Tools"),
                       d.t("剪贴板","剪貼簿","Clipboard"), "TCP", d.t("声音","音訊","Sound"),
                       d.t("同步","同步","Sync"), d.t("文档","文件","Documents")][dataPage.tab]
                selected: dataPage.tab > 1 || tools.opened
                onClicked: tools.visible ? tools.close() : tools.open()
                Popup {
                    id: tools; objectName: "fileToolsMenu"
                    x: more.width - width; y: more.height + 6; width: 212
                    padding: 7; focus: true
                    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent
                    background: Rectangle { color: dataPage.d.panel; border.color: dataPage.d.line; radius: 12 }
                    contentItem: ColumnLayout {
                        spacing: 3
                        ToolEntry { page: 2; glyph: "copy"; text: d.t("剪贴板","剪貼簿","Clipboard") }
                        ToolEntry { page: 4; glyph: "speaker"; objectName: "soundTool"; text: d.t("声音","音訊","Sound") }
                        ToolEntry { page: 3; glyph: "link"; text: d.t("端口转发","連接埠轉送","Port forwarding") }
                        ToolEntry { page: 5; glyph: "refresh"; objectName: "foldersButton"
                            text: d.t("同步文件夹","同步資料夾","Sync folders")
                            enabled: !!dataPage.info.open && !!dataPage.info.compare }
                        ToolEntry { page: 6; glyph: "doc"; text: d.t("文档","文件","Documents") }
                    }
                }
            }
            ZButton { d: dataPage.d; visible: dataPage.tab === 1; enabled: dataPage.f.history.length > 0
                text: d.t("清空记录","清除記錄","Clear list"); onClicked: dataPage.f.clearHistory() }
        }
        RowLayout {
            visible: dataPage.d.session.transfersOnly
            Layout.fillWidth: true
            ZText { d: dataPage.d; Layout.fillWidth: true; wrap: true
                text: d.t("已收起桌面。仅保留文件传输和端口转发。","已收起桌面。僅保留檔案傳輸和連接埠轉送。","Desktop hidden. Only files and port forwarding are available.") }
            ZButton { d: dataPage.d; small: true; glyph: "play"
                text: d.t("重新显示桌面","重新顯示桌面","Show desktop")
                onClicked: dataPage.d.session.setBackground(false) }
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
                        : dataPage.d.session.connected ? d.t("当前连接未授权文件访问。","目前連線未授權檔案存取。","File access is off for this session.")
                        : d.t("打开一台自己的 Windows 设备，即可浏览、发送和取回文件。","開啟自己的 Windows 裝置即可瀏覽、傳送及取回檔案。","Connect to your Windows PC to browse, send and receive files.") }
                ZButton { d: dataPage.d; objectName: "startFiles"; primary: true; Layout.topMargin: 7; Layout.alignment: Qt.AlignHCenter
                    enabled: dataPage.info.allowed || !dataPage.d.session.connected
                    text: dataPage.d.session.connected ? d.t("浏览文件","瀏覽檔案","Browse files") : d.t("选择设备","選取裝置","Choose device")
                    onClicked: dataPage.d.session.connected ? dataPage.f.start() : dataPage.devices() }
            }
        }
        RowLayout {
            enabled: !dataPage.info.syncing
            visible: dataPage.tab === 0 && dataPage.info.open
            Layout.fillHeight: true; Layout.fillWidth: true; spacing: 14
            FilePane { d: dataPage.d; host: false; center: dataPage; objectName: "macFiles" }
            FilePane { d: dataPage.d; host: true; center: dataPage; objectName: "windowsFiles" }
        }
        ListView {
            id: log
            visible: dataPage.tab === 1
            Layout.fillHeight: true; Layout.fillWidth: true; clip: true; spacing: 7
            model: dataPage.f.history
            ScrollBar.vertical: ScrollBar {}
            ZText { d: dataPage.d; muted: true; anchors.centerIn: parent; visible: !log.count; text: d.t("本次会话还没有传输","本次連線還沒有傳輸","No transfers in this session") }
            delegate: Rectangle {
                id: record
                required property var modelData
                width: log.width - 10; height: details.implicitHeight + 26; color: dataPage.d.panel; radius: 11; border.color: dataPage.d.line
                ColumnLayout {
                    id: details
                    x: 14; y: 13; width: parent.width - 28; spacing: 5
                    RowLayout {
                        ZText { d: dataPage.d; Layout.fillWidth: true; strong: true; text: (record.modelData.recycled ? d.t("Windows 移除   ","Windows 移除   ","Windows remove   ")
                              : record.modelData.folderCreated ? (record.modelData.down ? "Mac   " : "Windows   ") + d.t("新建目录   ","新增資料夾   ","New folder   ")
                              : record.modelData.localEdit ? d.t("Mac 写回   ","Mac 寫回   ","Mac update   ") : record.modelData.restored ? (record.modelData.down ? "Mac   " : "Windows   ") + d.t("恢复  ","回復  ","Restore  ")
                              : (record.modelData.down ? "Windows → Mac   " : "Mac → Windows   ")) + record.modelData.name }
                        ZText { d: dataPage.d; muted: true; visible: !record.modelData.recycled && !record.modelData.recovered && !record.modelData.folderCreated; text: dataPage.bytes(record.modelData.bytes) }
                        ZButton { d: dataPage.d; visible: !!record.modelData.restore; small: true
                            text: d.t("恢复…","回復…","Restore…")
                            objectName: "restoreBackup"
                            enabled: !dataPage.info.active && !dataPage.info.loading && !dataPage.info.syncing && !dataPage.info.pending && !dataPage.info.paused
                            onClicked: restore.review(record.modelData) }
                    }
                    ZText { d: dataPage.d; Layout.fillWidth: true; wrap: true
                        color: record.modelData.status ? d.danger : record.modelData.conflict ? d.warning : d.success
                        text: record.modelData.status ? dataPage.reason(record.modelData.status)
                          : (record.modelData.conflict ? d.t("冲突，另存为 ","衝突，另存為 ","Conflict copy  ") : d.t("已完成  ","已完成  ","Completed  ")) + (record.modelData.directory ? record.modelData.directory + "/" : "") + record.modelData.target
                            + (record.modelData.backup ? d.t("   备份  ","   備份  ","   Backup  ") + record.modelData.backup : "") }
                    ZText { d: dataPage.d; Layout.fillWidth: true; visible: !record.modelData.status && !!record.modelData.sha; text: "SHA-256  " + record.modelData.sha; px: 11; font.family: "Menlo"; muted: true }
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
        Box {
            visible: dataPage.info.open && dataPage.tab < 2; d: dataPage.d; inset: 13; gap: 9
            RowLayout {
                Layout.fillWidth: true
                ZText { d: dataPage.d; Layout.fillWidth: true; strong: true
                    text: dataPage.info.name || (dataPage.info.paused ? d.t("队列已暂停","佇列已暫停","Queue paused") : d.t("传输队列","傳輸佇列","Queue")) }
                ZText { d: dataPage.d; muted: true; px: 12
                    text: (dataPage.info.active ? dataPage.bytes(dataPage.info.bytes) + " / " + dataPage.bytes(dataPage.info.total) + "     " : "")
                        + d.t("待传 ","待傳 ","Queued ") + dataPage.info.pending }
                ZButton { d: dataPage.d; small: true; glyph: dataPage.info.paused ? "play" : "pause"; enabled: !dataPage.info.mutating
                    hint: dataPage.info.paused ? d.t("继续","繼續","Resume") : d.t("暂停","暫停","Pause")
                    onClicked: dataPage.f.pause(!dataPage.info.paused) }
                ZButton { d: dataPage.d; small: true; danger: true; glyph: "close"; enabled: dataPage.info.active && !dataPage.info.mutating
                    hint: d.t("取消当前任务","取消目前工作","Cancel current job"); onClicked: dataPage.f.cancel() }
            }
            Rectangle {
                implicitHeight: 4; Layout.fillWidth: true; color: dataPage.d.faint; radius: 2
                Rectangle { width: dataPage.info.total ? parent.width * Math.min(1,dataPage.info.bytes/dataPage.info.total) : 0; height: 4; radius: 2; color: dataPage.d.accent }
            }
            RowLayout {
                ZText { d: dataPage.d; px: 12; muted: true; Layout.fillWidth: true
                    text: dataPage.info.resumed ? d.t("已续传 ","已續傳 ","Resumed from ") + dataPage.bytes(dataPage.info.resumed)
                        : d.t("重名保留两份 · SHA-256 校验","同名保留兩份 · SHA-256 驗證","Keep both copies · SHA-256") }
                ZChoice { d: dataPage.d; current: dataPage.info.limit
                    options: [[0,d.t("不限速","不限速","No limit")],[512,"512 KiB/s"],[2048,"2 MiB/s"],[8192,"8 MiB/s"]]
                    onPicked: value => dataPage.f.limit(value) }
            }
        }
    }
}
