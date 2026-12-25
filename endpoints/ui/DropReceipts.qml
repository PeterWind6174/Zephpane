pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

// Window deliveries are not exchange-folder entries. Only redacted results
// belong here, with no file actions, retry tokens or destination paths.
Box {
    id: card
    required property var receipts
    inset: 16; gap: 10
    visible: receipts.length > 0
    PanelTitle {
        d: card.d; glyph: "folder"; text: d.t("窗口文件拖放","視窗檔案拖放","Window file drops")
        hint: card.width < 420 ? "" : d.t("仅显示最近 6 条","僅顯示最近 6 筆","Last 6 results")
    }
    Repeater {
        model: card.receipts
        delegate: RowLayout {
            id: receipt
            required property var modelData
            required property int index
            Layout.fillWidth: true; spacing: 10
            ZText { d: card.d; px: 12; muted: true; text: receipt.modelData.time }
            ZText { d: card.d; px: 12; strong: true; text: receipt.modelData.toMac ? "Windows → Mac" : "Mac → Windows" }
            ZText {
                objectName: "dropMessage" + receipt.index
                d: card.d; Layout.fillWidth: true; wrap: true; px: 12
                color: receipt.modelData.ok ? d.ink : d.warning
                text: receipt.modelData.message
            }
        }
    }
}

