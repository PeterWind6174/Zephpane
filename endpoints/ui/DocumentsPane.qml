pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ColumnLayout {
    id: panel
    required property Design d
    required property var center
    readonly property var api: d.session.documents
    DocumentRule {
        id: rule
        d: panel.d; api: panel.api
        onSaved: ext => defaults.refresh(d.t("已保存 .%1 的打开方式","已儲存 .%1 的打開方式","Saved the preference for .%1").arg(ext))
    }
    ZSheet {
        id: defaults
        objectName: "documentPreferences"
        d: panel.d
        glyph: "doc"; preferredWidth: 752
        title: d.t("文件打开偏好","檔案打開偏好","File preferences")
        property var rows: []
        property string message: ""
        property string pending: ""
        property bool failed: false
        readonly property bool narrow: width < 655
        readonly property int extWidth: narrow ? 72 : 82
        readonly property int finderWidth: d.lang === "en" ? 162 : 148
        readonly property int editWidth: d.lang === "en" ? 128 : 106
        function refresh(text: string, error = false) {
            rows = panel.api.associations()
            message = text
            failed = error
        }
        function edit(ext: string) {
            if (rule.edit(ext)) message = ""
            else refresh(d.t("请用控制模式连接自己的电脑，并在融合模式允许接收文件和打开应用。",
                             "請用控制模式連線自己的電腦，並在融合模式允許接收檔案和打開應用程式。",
                             "Connect in Fusion with permission to receive files and open apps."), true)
        }
        function action(row: var, forget: bool) {
            if (d.session.creatingShortcut) return
            const result = forget ? panel.api.forgetAssociation(row.device, row.extension)
                                  : panel.api.associationShortcut(row.device, row.extension, row.handler)
            if (!result) { finish(false); return }
            pending = forget ? (row.shortcut
                ? d.t("已忘记 .%1 的偏好，并移除访达入口","已忘記 .%1 的偏好，並移除 Finder 捷徑","Forgot the .%1 preference and Finder entry")
                : d.t("已忘记 .%1 的偏好","已忘記 .%1 的偏好","Forgot the .%1 preference")).arg(row.extension)
                : row.shortcut ? d.t("已移除访达入口，偏好已保留","已移除 Finder 捷徑，已保留偏好","Finder entry removed. Preference kept.")
                               : d.t("已添加到访达的「打开方式」","已加入 Finder 的「打開方式」","Added to Finder’s Open With menu")
            if (!d.session.creatingShortcut) finish(true)
        }
        function finish(ok: bool) {
            refresh(ok ? pending : d.t("未能更新，请检查连接、应用权限或同名快捷应用。",
                        "未能更新，請檢查連線、應用程式權限或同名捷徑。",
                        "Could not update. Check connection, permissions and shortcut names."), !ok)
            pending = ""
        }
        onOpened: refresh("")
        onClosed: pending = ""
        Connections {
            target: panel.d.session
            function onCatalogChanged() { if (defaults.visible) defaults.rows = panel.api.associations() }
            function onChanged() { if (!panel.d.session.connected) defaults.close() }
            function onShortcutsChanged() { if (defaults.visible) defaults.rows = panel.api.associations() }
            function onShortcutFinished(saved: bool) { if (defaults.pending) defaults.finish(saved) }
        }
        RowLayout {
            Layout.fillWidth: true; spacing: 12
            ColumnLayout {
                spacing: 5; Layout.fillWidth: true
                RowLayout {
                    Glyph { name: "pc"; size: 16; ink: panel.d.accent }
                    ZText { d: panel.d; strong: true; Layout.fillWidth: true; text: d.session.deviceName }
                }
                ZText {
                    d: panel.d; muted: true; wrap: true; Layout.fillWidth: true; px: 12
                    text: d.t("在访达右键文件，选择「打开方式」。Mac 默认应用不变。",
                              "在 Finder 右鍵按一下檔案，選擇「打開方式」。Mac 預設應用程式不變。",
                              "Right-click a file in Finder and choose Open With. Your Mac defaults stay the same.")
                }
            }
            ZButton {
                d: panel.d; glyph: "plus"; primary: true; small: true
                objectName: "newDocumentRule"; enabled: !d.session.creatingShortcut
                text: d.t("添加偏好","新增偏好","Add preference")
                onClicked: defaults.edit("")
            }
        }
        Rectangle {
            Layout.fillWidth: true; implicitHeight: table.implicitHeight + 2; radius: 12
            color: panel.d.panel; border.color: panel.d.line
            ColumnLayout {
                id: table
                x: 1; y: 1; width: parent.width - 2; spacing: 0
                Rectangle {
                    visible: defaults.rows.length && !defaults.narrow
                    Layout.fillWidth: true; implicitHeight: 37; color: panel.d.faint
                    topLeftRadius: 11; topRightRadius: 11
                    RowLayout {
                        anchors.fill: parent; anchors.leftMargin: 14; anchors.rightMargin: 14; spacing: 8
                        ZText { d: panel.d; muted: true; px: 12; Layout.preferredWidth: defaults.extWidth; text: d.t("文件类型","檔案類型","File type") }
                        ZText { d: panel.d; muted: true; px: 12; Layout.fillWidth: true; text: d.t("Windows 应用","Windows 應用程式","Windows app") }
                        ZText { d: panel.d; muted: true; px: 12; Layout.preferredWidth: defaults.finderWidth; text: d.t("访达「打开方式」","Finder「打開方式」","Finder Open With") }
                        ZText { d: panel.d; muted: true; px: 12; Layout.preferredWidth: defaults.editWidth; horizontalAlignment: Text.AlignHCenter; text: d.t("偏好","偏好","Preference") }
                    }
                }
                ColumnLayout {
                    Layout.margins: 24; Layout.fillWidth: true; spacing: 7
                    visible: !defaults.rows.length
                    Glyph { Layout.alignment: Qt.AlignHCenter; name: "doc"; size: 27; ink: panel.d.accent }
                    ZText { d: panel.d; strong: true; Layout.alignment: Qt.AlignHCenter; text: d.t("还没有打开偏好","尚無打開偏好","No file preferences yet") }
                    ZText {
                        d: panel.d; muted: true; Layout.fillWidth: true; horizontalAlignment: Text.AlignHCenter; wrap: true
                        text: d.t("点「添加偏好」，选择文件类型和 Windows 应用。","點「新增偏好」，選擇檔案類型和 Windows 應用程式。","Add a preference to choose a file type and a Windows app.")
                    }
                }
                Repeater {
                    model: defaults.rows
                    ColumnLayout {
                        id: entry
                        required property var modelData
                        required property int index
                        Layout.fillWidth: true; spacing: 0
                        Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: panel.d.hairline; visible: !defaults.narrow || entry.index > 0 }
                        GridLayout {
                            Layout.fillWidth: true; Layout.margins: 14
                            columns: defaults.narrow ? 1 : 2
                            rowSpacing: 9; columnSpacing: 8
                            RowLayout {
                                Layout.fillWidth: true; spacing: 8
                                ZText {
                                    d: panel.d; strong: true; Layout.preferredWidth: defaults.extWidth; color: d.accent
                                    font.family: "Menlo"; text: "." + entry.modelData.extension; wrap: true
                                }
                                EntryIcon { size: 31; d: panel.d; sourceUrl: entry.modelData.app ? d.session.appIcon(entry.modelData.app) : ""; glyph: "doc" }
                                ColumnLayout {
                                    Layout.fillWidth: true; spacing: 4
                                    ZText {
                                        d: panel.d; Layout.fillWidth: true; strong: true; wrap: true
                                        text: entry.modelData.application ? entry.modelData.application + " · " + d.session.deviceName
                                            : entry.modelData.hasApplication ? d.t("应用当前不可用","應用程式目前無法使用","App unavailable")
                                            : d.t("仅发送，不打开","僅傳送，不開啟","Send only")
                                    }
                                    ZText {
                                        d: panel.d; muted: true; px: 12; Layout.fillWidth: true
                                        text: entry.modelData.mode === "edit" ? d.t("编辑后取回 Mac","編輯後取回 Mac","Return edits to Mac")
                                            : entry.modelData.mode === "temporary" ? d.t("放到临时文件夹","放到暫存資料夾","Use the temporary folder")
                                            : d.t("在 Windows 留一份","在 Windows 留一份","Keep a copy on Windows")
                                    }
                                }
                            }
                            RowLayout {
                                spacing: 8; enabled: !panel.d.session.creatingShortcut
                                Layout.preferredWidth: defaults.finderWidth + defaults.editWidth + spacing
                                Layout.maximumWidth: Layout.preferredWidth
                                Layout.alignment: defaults.narrow ? Qt.AlignRight : Qt.AlignVCenter
                                RowLayout {
                                    Layout.preferredWidth: defaults.finderWidth; spacing: 6
                                    Rectangle { visible: entry.modelData.shortcut; implicitWidth: 7; implicitHeight: 7; radius: 4; color: panel.d.success }
                                    ZText { d: panel.d; visible: entry.modelData.shortcut; color: d.success; px: 12; text: d.t("已添加","已加入","Added") }
                                    ZButton {
                                        d: panel.d; small: true; selected: !entry.modelData.shortcut
                                        glyph: selected ? "plus" : ""; objectName: "toggleFinder_" + entry.modelData.extension
                                        enabled: !!entry.modelData.app || entry.modelData.shortcut
                                        text: selected ? d.t("添加到打开方式","加入打開方式","Add to Open With") : d.t("移除","移除","Remove")
                                        onClicked: defaults.action(entry.modelData, false)
                                    }
                                    Item { Layout.fillWidth: true }
                                }
                                RowLayout {
                                    Layout.preferredWidth: defaults.editWidth; spacing: 2
                                    ZButton {
                                        d: panel.d; small: true; quiet: true; text: d.t("更改","更改","Change")
                                        objectName: "editRule_" + entry.modelData.extension
                                        onClicked: defaults.edit(entry.modelData.extension)
                                    }
                                    ZButton {
                                        d: panel.d; small: true; quiet: true; text: d.t("忘记","忘記","Forget")
                                        objectName: "forgetRule_" + entry.modelData.extension
                                        onClicked: defaults.action(entry.modelData, true)
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
        RowLayout {
            visible: !!defaults.rows.length
            Layout.fillWidth: true; spacing: 7
            Glyph { name: "info"; size: 15; ink: panel.d.quiet }
            ZText {
                d: panel.d; muted: true; wrap: true; Layout.fillWidth: true; px: 12
                text: d.t("「移除」只取消访达入口。「忘记」同时删除这条偏好和对应的访达入口。",
                          "「移除」只取消 Finder 捷徑。「忘記」同時刪除這條偏好和對應的 Finder 捷徑。",
                          "Remove hides the Finder entry. Forget removes both this preference and its Finder entry.")
            }
        }
        actions: [
            ZText { d: panel.d; wrap: true; px: 12; Layout.fillWidth: true; color: defaults.failed ? d.danger : d.success
                    text: defaults.message; Accessible.role: Accessible.AlertMessage },
            ZButton { d: panel.d; primary: true; text: d.t("完成","完成","Done"); onClicked: defaults.close() }
        ]
    }
    spacing: 10
    function status(item: var): string {
        if (item.status) return center.reason(item.status)
        switch(item.phase) {
        case "reconnected": return d.t("连接已恢复。请重新取回副本，核对后再写回。","連線已恢復。請重新取回副本，核對後再寫回。","Reconnected. Retrieve and review a fresh copy before updating the original.")
        case "sending": return d.t("正在发送","傳送中","Sending")
        case "receiving": return d.t("取回副本中","正在取回副本","Retrieving a copy")
        case "publishing": return d.t("正在备份并更新","正在備份並更新","Backing up and updating")
        case "same": return d.t("内容与原件相同。若刚刚修改过，请先在 Windows 中保存，再取回。","內容與原檔相同。若剛剛修改過，請先在 Windows 中儲存，再取回。","No changes yet. Save your edits in Windows before retrieving the file.")
        case "review": return d.t("已取回，请核对后再写回","已取回，核對後再寫回","Copy retrieved. Review before updating.")
        case "restored": return d.t("Mac 原件已恢复，Windows 副本不变","Mac 原檔已回復，Windows 副本不變","Mac original restored. Windows copy unchanged.")
        case "saved": return d.t("已备份并写回","已備份並寫回","Original backed up and updated")
        case "conflict": return d.t("原件已改变，另存到 ","原檔已變更，另存至 ","Original changed. Saved as ") + item.result
        }
        switch (item.opening) {
        case "waiting": return d.t("等待 Windows 打开","正在等候 Windows 開啟","Waiting for Windows")
        case "unavailable": return d.t("已传输，应用无法打开。可在 Windows 目标目录手动打开。","已傳送，應用程式無法開啟。可在 Windows 目標目錄手動開啟。","Transferred. Open manually in the destination folder on Windows.")
        case "unknown": return d.t("文件已送达，Windows 尚未确认打开。请先查看目标应用，避免重复发送。","檔案已送達，Windows 尚未確認開啟。請先查看目標應用程式，以免重複傳送。","File delivered. Windows hasn't confirmed opening it. Check the app before sending again.")
        case "launched":
            if (item.watching) return d.t("等待在 Windows 保存并关闭文档，随后自动更新 Mac 原件。","等候在 Windows 儲存並關閉文件，隨後自動更新 Mac 原檔。","Save and close the document on Windows to update the Mac original automatically.")
            if (item.mode === "edit") return d.t("在 Windows 保存后，请手动取回副本。","在 Windows 儲存後，請手動取回副本。","Save in Windows, then retrieve the copy manually.")
            return d.t("已交给 Windows 应用","已交給 Windows 應用程式","Sent to the Windows application")
        }
        return item.mode === "temporary" ? d.t("临时副本已保留","暫存副本已保留","Temporary copy retained") : d.t("已发送副本","已傳送副本","Copy sent")
    }
    RowLayout {
        PanelTitle { d: panel.d; glyph: "doc"; text: d.t("本次文档","本次文件","Session documents") }
        ZButton {
            d: panel.d; small: true; quiet: true; glyph: "prefs"
            text: panel.width > 620 ? d.t("打开偏好","開啟偏好","Open with") : ""
            objectName: "openDocumentPreferences"
            hint: d.t("文件打开偏好","檔案開啟偏好","File preferences")
            onClicked: defaults.open()
        }
        ZButton {
            d: panel.d; small: true; primary: true; glyph: "plus"; visible: panel.center.canSend
            text: d.t("发送文档…","傳送文件…","Send documents…"); onClicked: panel.center.sendDocuments()
        }
        ZButton { d: panel.d; small: true; text: d.t("返回文件","返回檔案","Back to files"); onClicked: panel.center.tab = 0 }
    }
    ZText { d: panel.d; wrap: true; px: 12; muted: true; Layout.fillWidth: true
        text: d.t("将文件或文件夹拖到这里。断开前请确认修改已同步。移除记录会停止自动取回，文件会保留。","將檔案或資料夾拖至此處。中斷前請確認修改已同步。移除記錄會停止自動取回，檔案會保留。","Drop files or folders here. Check your changes before disconnecting. Removing a record stops automatic updates but keeps your files.") }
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
                RowLayout {
                    ZText { d: panel.d; wrap: true; Layout.fillWidth: true
                        color: record.row.status ? d.danger : record.row.phase === "conflict" || ["unknown","unavailable"].includes(record.row.opening) ? d.warning : d.accent
                        text: panel.status(record.row) }
                    ZButton { d: panel.d; small: true; quiet: true; objectName: "showDocumentApp"
                        visible: record.row.opening === "launched" && ["sent","same"].includes(record.row.phase)
                        text: d.t("切到应用","切換至應用程式","Show app")
                        hint: record.row.application ?? ""
                        onClicked: if (!panel.api.showApplication(record.row.id))
                            panel.center.toast(d.t("请在「应用 → 窗口」中选择已打开的文档。","請在「應用程式 → 視窗」中選擇已開啟的文件。","Choose the open document in Apps → Windows.")) }
                }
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
