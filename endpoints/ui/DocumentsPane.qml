pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ColumnLayout {
    id: panel
    required property Design d
    required property var center
    readonly property var api: d.session.documents
    spacing: 10
    function status(item: var): string {
        if (item.status) return center.reason(item.status)
        switch(item.phase) {
        case "sending": return d.t("正在发送","傳送中","Sending")
        case "receiving": return d.t("取回副本中","正在取回副本","Retrieving a copy")
        case "publishing": return d.t("正在备份并更新","正在備份並更新","Backing up and updating")
        case "same": return d.t("内容与原件相同","內容與原檔相同","Same content as the original")
        case "review": return d.t("已取回，请核对后再写回","已取回，核對後再寫回","Copy retrieved. Review before updating.")
        case "restored": return d.t("Mac 原件已恢复，Windows 副本不变","Mac 原檔已回復，Windows 副本不變","Mac original restored. Windows copy unchanged.")
        case "saved": return d.t("已备份并写回","已備份並寫回","Original backed up and updated")
        case "conflict": return d.t("原件已改变，另存到 ","原檔已變更，另存至 ","Original changed. Saved as ") + item.result
        }
        switch (item.opening) {
        case "waiting": return d.t("等待 Windows 打开","正在等候 Windows 開啟","Waiting for Windows")
        case "unavailable": return d.t("已传输，应用无法打开。可在 Windows 目标目录手动打开。","已傳送，應用程式無法開啟。可在 Windows 目標目錄手動開啟。","Transferred. Open manually in the destination folder on Windows.")
        case "unknown": return d.t("已传输，未确认是否打开","已傳送，未確認是否開啟","Transferred. Open status unknown.")
        case "launched": return d.t("已交给 Windows 应用","已交給 Windows 應用程式","Sent to the Windows application")
        }
        return item.mode === "temporary" ? d.t("临时副本已保留","暫存副本已保留","Temporary copy retained") : d.t("已发送副本","已傳送副本","Copy sent")
    }
    RowLayout {
        PanelTitle { d: panel.d; glyph: "doc"; text: d.t("本次文档","本次文件","Session documents") }
        ZButton {
            d: panel.d; small: true; primary: true; glyph: "plus"; visible: panel.center.canSend
            text: d.t("发送文档…","傳送文件…","Send documents…"); onClicked: panel.center.sendDocuments()
        }
        ZButton { d: panel.d; small: true; text: d.t("返回文件","返回檔案","Back to files"); onClicked: panel.center.tab = 0 }
    }
    ZText { d: panel.d; wrap: true; px: 12; muted: true; Layout.fillWidth: true
        text: d.t("将文件或目录拖到这里。退出前取回要保留的修改。移除记录不会删除文件。","將檔案或資料夾拖至此處。離開前取回要保留的修改。移除記錄不會刪除檔案。","Drop files or folders here. Retrieve any edits before disconnecting. Removing a record keeps the files.") }
    ListView {
        id: items
        Layout.fillHeight: true; Layout.fillWidth: true; spacing: 8; currentIndex: -1
        model: panel.api.items; clip: true
        ScrollBar.vertical: ScrollBar {}
        delegate: Rectangle {
            id: record
            required property var modelData
            readonly property var row: modelData
            width: items.width-12; height: content.implicitHeight + 24
            color: panel.d.panel; radius: 12; border.color: panel.d.line
            ColumnLayout {
                id: content
                x: 15; y: 12; width: parent.width-30; spacing: 6
                RowLayout {
                    ZText { d: panel.d; Layout.fillWidth: true; strong: true; elide: Text.ElideMiddle; text: record.row.path }
                    ZButton { d: panel.d; small: true; quiet: true; enabled: !record.row.busy
                        text: d.t("移除记录","移除記錄","Remove record")
                        onClicked: panel.api.remove(record.row.id) }
                }
                ZText { d: panel.d; muted: true; px: 12; Layout.fillWidth: true; elide: Text.ElideMiddle
                    text: "Windows  /  " + panel.center.windowsPath(record.row.target) }
                ZText { d: panel.d; wrap: true; Layout.fillWidth: true
                    color: record.row.status ? d.danger : record.row.phase === "conflict" || record.row.opening === "unavailable" ? d.warning : d.accent
                    text: panel.status(record.row) }
                RowLayout {
                    visible: record.row.mode === "edit"
                    enabled: !record.row.busy && !panel.center.info.syncing
                    ZButton { d: panel.d; small: true; visible: record.row.phase !== "conflict"; objectName: "retrieveDoc"
                        text: record.row.direct ? d.t("取回并写回","取回並寫回","Save to Mac")
                            : d.t("取回副本","取回副本","Retrieve copy")
                        onClicked: if (!panel.api.retrieve(record.row.id)) panel.center.toast(panel.center.reason(-5)) }
                    ZButton { d: panel.d; small: true; visible: !!record.row.incoming
                        text: d.t("在 Finder 中查看","在 Finder 中檢視","Show in Finder")
                        onClicked: if (!panel.api.reveal(record.row.id)) panel.center.toast(panel.center.reason(-3)) }
                    ZButton { d: panel.d; small: true; primary: true; objectName: "reviewReturn"
                        visible: record.row.phase === "review"; text: d.t("写回 Mac…","寫回 Mac…","Update Mac…")
                        onClicked: { update.row = record.row; update.open() } }
                }
            }
        }
        ZText { d: panel.d; visible: !items.count; anchors.centerIn: parent; muted: true
            text: d.t("尚未发送文档","尚未傳送文件","No documents sent") }
        ZPopup {
            id: update
            property var row: ({})
            parent: Overlay.overlay; anchors.centerIn: Overlay.overlay; width: 510; modal: true; padding: 21
            popupDesign: panel.d
            onClosed: row = ({})
            Connections {
                target: panel.api
                function onChanged() {
                    if (update.visible && !panel.api.items.some(r => r.id === update.row.id && r.phase === "review" && r.digest === update.row.digest))
                        update.close()
                }
            }
            contentItem: ColumnLayout {
                spacing: 13
                ZText { d: panel.d; px: 16; strong: true; text: d.t("更新 Mac 原件？","更新 Mac 原檔？","Update the original on Mac?") }
                ZText { d: panel.d; wrap: true; maximumLineCount: 5; Layout.fillWidth: true; text: update.row.path ?? "" }
                ZText { d: panel.d; muted: true; wrap: true; Layout.fillWidth: true; text: "SHA-256  " + (update.row.digest ?? "") }
                ZText { d: panel.d; muted: true; wrap: true; Layout.fillWidth: true
                    text: d.t("先在原位置备份。如果 Mac 原件已更改，将保留两个版本。请确认已检查返回的文件。","先在原處備份。若 Mac 原檔已變更，將保留兩個版本。請確認已檢查回傳的檔案。","Check the returned file before proceeding. Back up the original in place. Keep both versions if it changed.") }
                RowLayout {
                    Layout.alignment: Qt.AlignRight
                    ZButton { d: panel.d; text: d.t("取消","取消","Cancel"); onClicked: update.close() }
                    ZButton { d: panel.d; primary: true; objectName: "commitReturn"
                        text: d.t("备份并写回","備份並寫回","Back up and update")
                        onClicked: {
                            if (!panel.api.publish(update.row.id,update.row.digest)) panel.center.toast(panel.center.reason(-5))
                            update.close()
                        } }
                }
            }
        }
    }
}
