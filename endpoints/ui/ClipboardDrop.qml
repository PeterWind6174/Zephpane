pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Popup {
    id: dialog
    required property Design d
    readonly property var api: d.session.drops
    readonly property var item: api.offer
    readonly property bool image: !!item.thumbnail
    signal toast(string message)
    objectName: "clipboardDrop"
    parent: Overlay.overlay; anchors.centerIn: Overlay.overlay
    width: 465; padding: 20; modal: true; focus: true
    closePolicy: Popup.CloseOnEscape
    background: Rectangle { radius: 16; color: dialog.d.panel; border.color: dialog.d.line }
    Connections {
        target: dialog.api
        function onChanged() {
            if (dialog.item.token) dialog.open()
            else dialog.close()
        }
    }
    onClosed: api.dismiss()
    contentItem: ColumnLayout {
        spacing: 12
        PanelTitle { d: dialog.d; glyph: "copy"
            text: d.t("替换 Windows 剪贴板？","取代 Windows 剪貼簿？","Replace the Windows clipboard?") }
        ZText { d: dialog.d; Layout.fillWidth: true; strong: true
            text: (dialog.item.device ?? "") + (dialog.item.application ? "   ·   " + dialog.item.application : "") }
        Rectangle {
            Layout.fillWidth: true; implicitHeight: dialog.image ? 148 : sample.implicitHeight + 22
            radius: 9; color: dialog.d.faint
            Image { visible: dialog.image; anchors.centerIn: parent; width: 300; height: 124
                cache: false; source: dialog.item.thumbnail ?? ""; fillMode: Image.PreserveAspectFit }
            ZText { id: sample; d: dialog.d; visible: !dialog.image; anchors.centerIn: parent
                width: parent.width - 24; maximumLineCount: 4; wrap: true; elide: Text.ElideRight
                text: (dialog.item.sample ?? "") + (dialog.item.more ? "…" : "") }
        }
        ZText { d: dialog.d; Layout.fillWidth: true; muted: true; px: 12
            text: dialog.image ? (dialog.item.width + " × " + dialog.item.height + " px")
                  : d.t("纯文字","純文字","Plain text") + "   ·   " + (dialog.item.bytes ?? 0) + " B" }
        ZText { d: dialog.d; Layout.fillWidth: true; wrap: true
            text: d.t("确认后发送到 Windows 剪贴板。请回到目标应用，核对位置后粘贴。30 秒内有效。",
                      "確認後傳送到 Windows 剪貼簿。請回到目標應用程式，確認位置後貼上。30 秒內有效。",
                      "Send to the Windows clipboard, then check the destination and paste in the app. This preview expires in 30 seconds.") }
        RowLayout { Layout.alignment: Qt.AlignRight
            ZButton { d: dialog.d; text: d.t("取消","取消","Cancel"); onClicked: dialog.close() }
            ZButton { d: dialog.d; primary: true; text: d.t("发送到剪贴板","傳送到剪貼簿","Send to clipboard")
                objectName: "sendDropContent"
                onClicked: {
                    const ok = dialog.api.submit(dialog.item.token)
                    dialog.toast(ok ? d.t("已加入发送队列，请核对后粘贴。","已加入傳送佇列，請確認後貼上。","Queued. Check the target before pasting.")
                                    : d.t("剪贴板或权限已变化，请重新拖入。","剪貼簿或權限已變更，請重新拖入。","Clipboard or access changed. Drop the item again."))
                } }
        }
    }
}
