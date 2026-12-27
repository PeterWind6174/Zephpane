pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ColumnLayout {
    id: modes
    required property Design d
    required property string mode
    required property bool canEdit
    required property bool automatic
    readonly property int days: Number(d.pref.temporaryDays ?? 0)
    readonly property bool managed: !!d.session.documents.managed
    signal picked(string value)
    Layout.fillWidth: true
    spacing: 8

    function caption(key: string): string {
        if (key === "edit")
            return automatic ? d.t("保存并关闭后，自动备份并更新 Mac 原件。两边都改过时保留两份。",
                                    "儲存並關閉後，自動備份並更新 Mac 原檔。兩邊都改過時保留兩份。",
                                    "Save and close in Windows to back up and update the Mac original. If both changed, keep both.")
                             : d.t("在 Windows 保存后，到「文件 → 文档」取回副本。确认写回时，先备份再更新 Mac 原件。",
                                   "在 Windows 儲存後，到「檔案 → 文件」取回副本。確認寫回時，先備份再更新 Mac 原檔。",
                                   "After saving, retrieve the copy in Files → Documents. Confirm to back up and update the Mac original.")
        if (key === "temporary") {
            if (managed && days)
                return d.t("存入 Temporary 文件夹。连接时清理超过 %1 天未修改的临时副本。",
                           "存入 Temporary 資料夾。連線時清理超過 %1 天未修改的暫存副本。",
                           "Keep in Temporary on Windows. When connected, remove copies older than %1 day(s) since the last edit.").arg(days)
            return d.t("单独放在 Windows 的 Temporary 文件夹，方便一起清理。断开后不会自动删除。",
                       "單獨放在 Windows 的 Temporary 資料夾，方便一起清理。中斷後不會自動刪除。",
                       "Keep in Temporary on Windows for easy cleanup. Disconnecting leaves the copy in place.")
        }
        return d.t("存到接收文件夹，重名时另存。在 Windows 上修改不会影响 Mac 原件。",
                   "存到接收資料夾，同名時另存。在 Windows 上修改不會影響 Mac 原檔。",
                   "Save a separate copy in the receiving folder, renaming on conflict. Windows edits stay on Windows.")
    }
    ZText { d: modes.d; strong: true; text: d.t("文件怎么处理？","檔案如何處理？","What happens to the file?") }
    Repeater {
        model: ["copy","temporary","edit"]
        AbstractButton {
            id: card
            required property string modelData
            objectName: "documentMode_" + modelData
            readonly property bool active: modes.mode === modelData
            visible: modelData !== "edit" || modes.canEdit
            Layout.fillWidth: true
            implicitHeight: copyLayout.implicitHeight + 22
            hoverEnabled: true
            Accessible.role: Accessible.RadioButton
            Accessible.name: title.text
            Accessible.description: detail.text
            Accessible.checked: active
            Accessible.checkable: true
            Accessible.onPressAction: if (enabled && visible && !down) click()
            Accessible.onToggleAction: if (enabled && visible && !down) click()
            onClicked: modes.picked(modelData)
            Keys.onReturnPressed: click()
            background: Rectangle {
                radius: 11; border.width: card.visualFocus ? 2 : 1
                border.color: card.visualFocus ? modes.d.accent : card.active ? Qt.tint(modes.d.line,
                    Qt.rgba(modes.d.focus.r, modes.d.focus.g, modes.d.focus.b, .65)) : modes.d.line
                color: card.active ? modes.d.tint : card.hovered ? modes.d.faint : modes.d.panel
            }
            contentItem: Item {
                Rectangle {
                    x: 14; y: 13; width: 15; height: 15; radius: 8
                    color: card.active ? modes.d.focus : modes.d.panel
                    border.color: card.active ? modes.d.focus : modes.d.dim
                    Rectangle { anchors.centerIn: parent; width: 7; height: 7; radius: 4; visible: card.active; color: "white" }
                }
                ColumnLayout {
                    id: copyLayout
                    x: 39; y: 11; width: Math.max(1, parent.width - 52); spacing: 4
                    ZText {
                        id: title
                        d: modes.d; strong: true; color: card.active ? d.accent : d.ink
                        Layout.fillWidth: true
                        text: card.modelData === "edit" ? d.t("编辑后取回 Mac","編輯後取回 Mac","Return edits to Mac")
                            : card.modelData === "temporary" ? d.t("放到临时文件夹","放到暫存資料夾","Use the temporary folder")
                            : d.t("在 Windows 留一份","在 Windows 留一份","Keep a copy on Windows")
                    }
                    ZText {
                        id: detail
                        d: modes.d; muted: true; wrap: true; Layout.fillWidth: true; px: 12
                        text: modes.caption(card.modelData)
                    }
                }
            }
        }
    }
}
