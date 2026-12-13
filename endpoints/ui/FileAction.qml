pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Popup {
    id: action
    required property Design d
    required property bool host
    required property var center
    readonly property var api: d.session.transfers
    readonly property var info: api.state
    readonly property var review: info.removal
    property bool removing: false
    property string path: ""
    property string message: ""
    readonly property string root: host ? "Windows   " + d.windowsFolder : "Mac   Exchange"
    function folder(where: string) {
        removing = false
        path = where
        message = ""
        field.clear()
        open()
    }
    function removeFile(file: string) {
        if (!api.previewRecycle(file)) {
            center.toast(center.reason(-5))
            return
        }
        removing = true
        path = file
        message = ""
        open()
    }
    onOpened: {
        if (removing) cancel.forceActiveFocus()
        else field.forceActiveFocus()
    }
    onClosed: {
        if (removing) api.dismissRecycle()
        path = ""
        field.clear()
    }
    Connections {
        target: action.api
        function onClosed() { action.close() }
    }
    anchors.centerIn: Overlay.overlay; parent: Overlay.overlay
    modal: true; focus: true; width: 474; padding: 22
    background: Rectangle { color: action.d.panel; radius: 15; border.color: action.d.line }
    contentItem: ColumnLayout {
        spacing: 14
        ZText { d: action.d; px: 17; strong: true
            text: action.removing ? d.t("移除 Windows 上的文件？","移除 Windows 上的檔案？","Remove this file on Windows?")
                : d.t("新建文件夹","新增資料夾","New folder") }
        Flickable {
            Layout.fillWidth: true; implicitHeight: Math.min(88,location.implicitHeight)
            contentHeight: location.implicitHeight; clip: true; boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar {}
            ZText { id: location; d: action.d; wrap: true; width: parent.width - 10
                text: action.root + (action.path ? " / " + action.path : "") }
        }
        ZInput {
            id: field; d: action.d; Layout.fillWidth: true; visible: !action.removing
            objectName: action.host ? "remoteNewName" : "localNewName"
            readonly property bool valid: !action.removing && !!text && action.api.validFolderName(action.host, action.path, text)
            maximumLength: 255
            placeholderText: d.t("输入文件夹名称","輸入資料夾名稱","Folder name")
            onTextEdited: action.message = ""
            onAccepted: if (apply.enabled) apply.click()
        }
        ZText {
            d: action.d; muted: true; px: 12; wrap: true; Layout.fillWidth: true; visible: action.removing
            text: action.review.waiting ? d.t("正在核对文件…","正在核對檔案…","Verifying file…")
                : action.review.sha ? action.center.bytes(action.review.bytes) + "    SHA-256   " + action.review.sha : ""
        }
        ZText {
            d: action.d; wrap: true; Layout.fillWidth: true; visible: action.removing
            text: d.t("原文件会在同一目录改名，文件名前加上 .zephpane-bin- 和编号。本次连接可从「本次记录」恢复。断开后可在 Windows 手动改回原名。",
                      "原檔會在同一資料夾改名，檔名前加上 .zephpane-bin- 和編號。本次連線可從「本次記錄」回復。中斷後可在 Windows 手動改回原名。",
                      "Windows keeps the file in place with a .zephpane-bin- prefix and an ID. Restore it from History during this session or rename it on Windows after disconnecting.")
        }
        ZText { d: action.d; Layout.fillWidth: true; wrap: true; color: d.danger; visible: !!text
            text: action.removing && action.review.error ? action.center.reason(action.review.error)
                : !action.removing && !!field.text && !field.valid
                  ? d.t("请使用未占用的有效文件夹名称，不能包含路径。","請使用未佔用的有效資料夾名稱，不能包含路徑。","Choose a valid, unused folder name without a path.")
                  : action.message }
        RowLayout {
            Layout.alignment: Qt.AlignRight
            ZButton { id: cancel; d: action.d; text: d.t("取消","取消","Cancel"); onClicked: action.close() }
            ZButton {
                id: apply
                d: action.d; danger: action.removing; primary: !action.removing
                objectName: (action.host ? "remote" : "local") + (action.removing ? "ConfirmRemove" : "CreateFolder")
                text: action.removing ? d.t("确认移除","確認移除","Remove file") : d.t("创建","建立","Create")
                enabled: action.info.open && (action.removing ? action.info.recycle &&
                    !!action.review.token && action.review.path === action.path : field.valid)
                onClicked: {
                    if (action.removing) {
                        if (!action.api.confirmRecycle(action.review.token)) {
                            action.message = d.t("请重新选择并核对文件。","請重新選取並核對檔案。","Select and verify the file again.")
                            return
                        }
                    } else if (!action.api.createFolder(action.host,action.path,field.text)) {
                        action.message = d.t("请使用未占用的有效名称，或刷新目录后重试。","請使用未佔用的有效名稱，或重新整理後再試。","Use a valid, unused name or refresh the folder and try again.")
                        return
                    }
                    action.close()
                }
            }
        }
    }
}
