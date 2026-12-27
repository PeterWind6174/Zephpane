pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

// Non-modal floating progress card for active and recently finished file
// transfers (both Mac -> Windows and Windows -> Mac, including Fusion drops
// when the main window is hidden).
Window {
    id: sheet
    required property Design d
    property bool suppress: false
    signal openQueue()
    signal locateLatest(real seq)
    readonly property var s: d.session
    required property var info
    required property Window workspace
    property real restoreFocusUntil: 0
    readonly property var done: info.lastFinished || ({})
    readonly property bool running: !!info.payload && !!info.id
    readonly property bool paused: !!info.paused
    readonly property real currentId: running ? (info.batchId || info.id) : 0
    readonly property real receiptId: done.batchId || done.id || 0
    readonly property bool batch: running && info.batchSize > 1
    readonly property real doneSeq: done.seq || 0
    readonly property bool showingDone: !running && completedVisible && doneSeq > 0
    readonly property bool canceled: showingDone && done.status === -12
    readonly property bool failed: showingDone && !!done.status && !canceled
    readonly property bool delivering: showingDone && !!done.delivering
    readonly property bool confirmed: showingDone && !delivering && !failed && !canceled
    readonly property bool down: running ? !!info.down : !!done.down
    readonly property real transferred: running ? (info.bytes || 0) : (done.bytes || 0)
    readonly property real totalBytes: running ? (info.total || 0) : (done.bytes || 0)
    readonly property real fraction: running
        ? (totalBytes > 0 ? Math.min(1, transferred / totalBytes) : 0)
        : (failed || canceled ? 0 : 1)
    readonly property int pct: totalBytes > 0 ? Math.min(confirmed ? 100 : 99, Math.floor(fraction * 100)) : 0
    readonly property bool indeterminate: delivering || (running && totalBytes <= 0)
    readonly property int pendingCount: (running ? (info.pending || 0) : 0) +
        Math.max(0, (info.saving || 0) - (delivering ? 1 : 0))
    readonly property string fileName: running ? (info.leaf || info.name || "")
        : done.items > 1 ? d.t("共 %1 项","共 %1 項","%1 items").arg(done.items)
        : done.savedCopy && (done.promise || done.drop) && done.name
            ? d.t("原文件 · %1","原始檔案 · %1","Original · %1").arg(done.name)
            : (done.name || "")
    readonly property string peerName: (s && s.deviceName) ? s.deviceName : "Windows"

    property real dismissedId: 0
    property real seenDoneSeq: 0
    property bool completedVisible: false
    property real presentedId: 0
    readonly property real speedBps: running && !paused ? info.bytesPerSecond || 0 : 0
    readonly property string eta: running ? d.transferEta(info) : ""
    readonly property string destination: !confirmed ? ""
        : done.placed === "child" ? d.t("已放入子文件夹","已放入子資料夾","Saved in subfolder")
        : done.placed === "current" ? d.t("已放入当前文件夹","已放入目前資料夾","Saved in current folder")
        : done.promise ? d.t("已保存到 Mac","已儲存到 Mac","Saved on Mac") : ""
    property real trackedId: 0

    function formatBytes(n: real): string {
        if (!(n > 0)) return "0 B"
        if (n < 1024) return Math.round(n) + " B"
        if (n < 1048576) return (n / 1024).toFixed(1) + " KiB"
        if (n < 1073741824) return (n / 1048576).toFixed(1) + " MiB"
        return (n / 1073741824).toFixed(2) + " GiB"
    }

    function positionCorner() {
        const area = d.shell.transferArea()
        if (area.width <= 0 || area.height <= 0) return
        x = area.x + Math.max(0, area.width - width - 24)
        y = area.y + Math.max(0, area.height - height - 24)
    }

    objectName: "transferProgressWindow"
    transientParent: null
    flags: Qt.Window | Qt.WindowStaysOnTopHint | Qt.WindowDoesNotAcceptFocus | Qt.CustomizeWindowHint | Qt.WindowTitleHint | Qt.WindowCloseButtonHint
    title: d.t("文件传输","檔案傳輸","File transfer") + " · Zephpane"
    color: d.panel
    minimumWidth: 396; maximumWidth: 396; width: 396
    minimumHeight: 194; maximumHeight: 194; height: 194
    visible: !suppress && (presentedId > 0 || showingDone)

    onVisibleChanged: {
        if (visible) positionCorner()
        else restoreFocusUntil = 0
    }
    // Some window managers still activate a window with DoesNotAcceptFocus.
    // Give focus back only if this card took it from the foreground workspace.
    // Never raise a hidden or inactive workspace on completion or dismissal.
    onActiveChanged: {
        if (active && visible && Date.now() < restoreFocusUntil &&
                workspace.visible && workspace.visibility !== Window.Minimized) {
            restoreFocusUntil = 0
            workspace.requestActivate()
        }
    }
    // A hidden progress window still receives close during application quit.
    // Dismiss this receipt without vetoing the close or cancelling the transfer.
    onClosing: dismiss()
    // Explicitly asking for the card overrides dismissal of this batch only.
    function reopen() {
        if (!running || !info.open) return
        dismissedId = 0
        settle()
    }
    function dismiss() {
        if (running) dismissedId = currentId
        else if (delivering) dismissedId = receiptId
        presentedId = 0
        completedVisible = false
        autoHide.stop()
    }
    // A directory listing has its own request ID. Only an actual new transfer
    // should reset a dismissal, and never re-open an old completion receipt.
    onInfoChanged: Qt.callLater(settle)
    onSuppressChanged: Qt.callLater(settle)
    Component.onCompleted: {
        seenDoneSeq = doneSeq
        Qt.callLater(settle)
    }
    function settle() {
        if (!info.open) {
            dismiss()
            seenDoneSeq = trackedId = dismissedId = 0
            return
        }
        const fresh = doneSeq > seenDoneSeq
        seenDoneSeq = doneSeq
        // Activation may be posted after the next event loop iteration.
        // A later deliberate click on the card must not raise the workspace.
        if (!visible) restoreFocusUntil = workspace.active ? Date.now() + 350 : 0
        if (running) {
            if (currentId !== trackedId) {
                trackedId = currentId
                dismissedId = 0
            }
            completedVisible = false
            autoHide.stop()
            presentedId = suppress || currentId === dismissedId ? 0 : currentId
            return
        }
        if (suppress) {
            completedVisible = false
            autoHide.stop()
        }
        // A final save can arrive while a different file is still being
        // transferred. Reveal it when that file leaves the active slot.
        if (!fresh && (!done.delivering || completedVisible || !presentedId)) {
            presentedId = 0
            return
        }
        const visibleJob = presentedId > 0 && presentedId === receiptId
        completedVisible = !suppress && receiptId !== dismissedId &&
                (visibleJob || !!done.status || !!done.drop || !!done.promise)
        presentedId = 0
        if (completedVisible && !delivering && !failed && !inspection.hovered) autoHide.restart()
        else autoHide.stop()
    }
    Timer {
        id: autoHide
        interval: 2200
        repeat: false
        onTriggered: sheet.completedVisible = false
    }

    ColumnLayout {
        anchors { fill: parent; margins: 18 }
        spacing: 12

        HoverHandler {
            id: inspection
            margin: 18
            onHoveredChanged: {
                if (hovered) autoHide.stop()
                else if (sheet.showingDone && !sheet.delivering && !sheet.failed) autoHide.restart()
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 12
            Rectangle {
                implicitWidth: 40; implicitHeight: 40; radius: 11
                color: sheet.failed ? Qt.tint(sheet.d.panel, Qt.rgba(sheet.d.danger.r, sheet.d.danger.g, sheet.d.danger.b, sheet.d.dark ? 0.25 : 0.14))
                     : sheet.canceled ? sheet.d.faint
                     : sheet.confirmed ? sheet.d.end
                     : sheet.paused ? Qt.tint(sheet.d.panel, Qt.rgba(sheet.d.warning.r, sheet.d.warning.g, sheet.d.warning.b, sheet.d.dark ? 0.25 : 0.14))
                     : sheet.d.active
                Glyph {
                    anchors.centerIn: parent; size: 20
                    ink: sheet.failed ? sheet.d.danger
                       : sheet.canceled ? sheet.d.quiet
                       : sheet.confirmed ? sheet.d.success
                       : sheet.paused ? sheet.d.warning
                       : sheet.d.accent
                    name: sheet.failed ? "info"
                        : sheet.canceled ? "close"
                        : sheet.confirmed ? "tick"
                        : sheet.paused ? "pause"
                        : "transfer"
                }
            }
            ColumnLayout {
                Layout.fillWidth: true; spacing: 2
                RowLayout {
                    Layout.fillWidth: true; spacing: 8
                    ZText {
                        d: sheet.d; strong: true; px: 14; Layout.fillWidth: true
                        text: sheet.down
                            ? d.t("从 %1 接收","從 %1 接收","Receiving from %1").arg(sheet.peerName)
                            : d.t("发送到 %1","傳送到 %1","Sending to %1").arg(sheet.peerName)
                    }
                    ZText {
                        d: sheet.d; px: 12; strong: true
                        color: sheet.failed ? d.danger
                             : sheet.canceled ? d.quiet
                             : sheet.confirmed ? d.success
                             : sheet.paused ? d.warning
                             : d.accent
                        text: sheet.canceled ? d.t("已取消","已取消","Canceled")
                            : sheet.failed && sheet.done.unconfirmed ? d.t("未确认送达","未確認送達","Not confirmed")
                            : sheet.failed ? d.t("传输失败","傳輸失敗","Failed")
                            : sheet.delivering ? (sheet.down ? d.t("正在保存…","正在儲存…","Saving…")
                                : d.t("正在投递…","正在投遞…","Delivering…"))
                            : sheet.confirmed && sheet.done.savedCopy ? d.t("已另存副本","已另存副本","Saved a copy")
                            : sheet.confirmed ? d.t("已完成","已完成","Completed")
                            : sheet.paused ? d.t("已暂停","已暫停","Paused")
                            : sheet.totalBytes > 0 && sheet.transferred >= sheet.totalBytes ? d.t("正在完成…","正在完成…","Finishing…")
                            : sheet.info.waiting && sheet.totalBytes > 0 ? d.t("等待传输…","等待傳輸…","Waiting…")
                            : sheet.totalBytes > 0 ? sheet.pct + "%" : d.t("准备中…","準備中…","Preparing…")
                    }
                }
                ZText {
                    objectName: "transferProgressFile"
                    d: sheet.d; muted: true; px: 12; Layout.fillWidth: true
                    elide: Text.ElideMiddle
                    text: sheet.fileName || d.t("正在准备文件…","正在準備檔案…","Preparing file…")
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 54
            radius: sheet.d.controlRadius
            color: sheet.d.faint
            ColumnLayout {
                anchors { fill: parent; leftMargin: 12; rightMargin: 12; topMargin: 10; bottomMargin: 10 }
                spacing: 8
                RowLayout {
                    Layout.fillWidth: true; spacing: 8
                    ZText {
                        d: sheet.d; px: 12; muted: true; Layout.fillWidth: true
                        text: sheet.failed && sheet.done.unconfirmed
                            ? d.t("请先检查目标位置，避免重复复制","請先檢查目標位置，避免重複複製","Check the destination before copying again.")
                            : sheet.failed
                            ? d.t("请检查共享权限或磁盘空间后重试","請檢查共享權限或磁碟空間後重試","Check permissions or free space and retry")
                            : sheet.showingDone
                            ? sheet.formatBytes(sheet.transferred) + (sheet.destination ? "  ·  " + sheet.destination : "")
                            : sheet.formatBytes(sheet.transferred) +
                              (sheet.totalBytes > 0 ? " / " + sheet.formatBytes(sheet.totalBytes) : "") +
                              (sheet.speedBps > 0 ? "  ·  " + sheet.formatBytes(sheet.speedBps) + "/s" : "")
                    }
                    ZText {
                        d: sheet.d; px: 11; muted: true
                        objectName: "transferProgressPosition"
                        visible: sheet.batch || sheet.pendingCount > 0
                        text: sheet.batch
                            ? d.t("第 %1 / %2 项","第 %1 / %2 項","Item %1 of %2")
                               .arg(sheet.info.batchIndex).arg(sheet.info.batchSize)
                            : d.t("还有 %1 项","還有 %1 項","+%1 queued").arg(sheet.pendingCount)
                    }
                }
                Rectangle {
                    Layout.fillWidth: true; implicitHeight: 5; radius: 3
                    color: sheet.d.line
                    clip: true
                    Rectangle {
                        height: parent.height; radius: 3
                        color: sheet.failed ? sheet.d.danger
                             : sheet.canceled ? sheet.d.quiet
                             : sheet.confirmed ? sheet.d.success
                             : sheet.paused ? sheet.d.warning
                             : sheet.d.accent
                        width: sheet.indeterminate
                            ? parent.width * 0.34
                            : parent.width * sheet.fraction
                        x: sheet.indeterminate ? (parent.width - width) * (sheet.d.reduce ? 0.5 : pulseOffset) : 0
                        property real pulseOffset: 0
                        SequentialAnimation on pulseOffset {
                            running: sheet.visible && sheet.indeterminate && !sheet.paused && !sheet.d.reduce
                            loops: Animation.Infinite
                            NumberAnimation { from: 0; to: 1; duration: 950; easing.type: Easing.InOutQuad }
                            NumberAnimation { from: 1; to: 0; duration: 950; easing.type: Easing.InOutQuad }
                        }
                    }
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true; spacing: 8
            ZButton {
                objectName: "transferPopupQueue"
                d: sheet.d; small: true; quiet: true
                text: d.t("查看队列","檢視佇列","View queue")
                onClicked: sheet.openQueue()
            }
            ZButton {
                objectName: "transferPopupLocate"
                property real requestedSeq: 0
                d: sheet.d; small: true; quiet: true; glyph: "folder"
                visible: sheet.confirmed && !!sheet.done.locatable
                enabled: !sheet.info.loading
                text: d.t("定位文件","定位檔案","Locate")
                onPressed: requestedSeq = sheet.doneSeq
                onClicked: if (requestedSeq && requestedSeq === sheet.doneSeq)
                    sheet.locateLatest(requestedSeq)
            }
            ZText {
                d: sheet.d; px: 12; muted: true; Layout.fillWidth: true
                text: sheet.eta
                horizontalAlignment: Text.AlignRight
            }
            ZButton {
                objectName: "transferPopupPause"
                d: sheet.d; small: true
                visible: sheet.running
                text: sheet.paused ? d.t("继续","繼續","Resume") : d.t("暂停","暫停","Pause")
                onClicked: sheet.s.transfers.pause(!sheet.paused)
            }
            ZButton {
                objectName: "transferPopupCancel"
                d: sheet.d; small: true; danger: sheet.running
                text: sheet.running ? d.t("取消","取消","Cancel") : d.t("关闭","關閉","Close")
                onClicked: {
                    if (sheet.running) sheet.s.transfers.cancel()
                    else sheet.dismiss()
                }
            }
        }
    }
}
