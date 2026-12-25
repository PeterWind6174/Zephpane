pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

RowLayout {
    id: row
    required property Design d
    property bool library: false
    property bool available: true
    readonly property string advice: library ? d.focusAdvice(true) : ""
    readonly property bool pending: !!d.session.hasPendingDialog
    signal toast(string message)

    visible: available && (pending || !!advice)
    Layout.fillWidth: true
    spacing: 12
    ZText {
        objectName: row.library ? "appNotice" : "sessionDialogNotice"
        d: row.d; Layout.fillWidth: true; wrap: true
        color: row.advice ? d.warning : d.ink
        px: row.library ? 12 : d.labelSize
        text: row.advice || (row.pending
            ? d.t("Windows 有待处理的弹窗", "Windows 有待處理的彈窗", "A Windows dialog needs attention")
            : "")
    }
    ZButton {
        objectName: row.library ? "appRevealDialog" : "sessionRevealDialog"
        d: row.d; visible: row.pending; small: true; glyph: "panel"
        text: d.t("显示弹窗", "顯示彈窗", "Show dialog")
        onClicked: if (!row.d.session.showPendingDialog())
            row.toast(d.t("弹窗已关闭或画面尚未就绪", "彈窗已關閉或畫面尚未就緒", "The dialog has closed or is not ready yet"))
    }
}
