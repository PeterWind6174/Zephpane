pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

RowLayout {
    id: notice
    required property Design d
    property bool active: true
    signal review()
    readonly property bool available: active && d.session.connected && !d.session.secureDesktop
    readonly property int count: available
        ? (d.session.documents?.items ?? []).filter(item => item.phase === "reconnected").length : 0
    readonly property int missing: available ? d.session.transfers?.reviewCount ?? 0 : 0
    visible: count > 0 || missing > 0
    Layout.fillWidth: true
    spacing: 12
    ZText {
        d: notice.d; Layout.fillWidth: true; wrap: true
        text: notice.missing > 0
            ? d.t("重连后有 %1 项文件操作未恢复。请先核对两端文件，再决定是否重试。",
                  "重新連線後有 %1 項檔案操作未恢復。請先核對兩端檔案，再決定是否重試。",
                  notice.missing === 1 ? "%1 file operation could not resume. Check both devices before retrying."
                                       : "%1 file operations could not resume. Check both devices before retrying.").arg(notice.missing)
            : d.t("上次编辑的 %1 份文档可以重新取回。","上次編輯的 %1 份文件可以重新取回。",
                  notice.count === 1 ? "%1 document is available to retrieve." : "%1 documents are available to retrieve.").arg(notice.count)
    }
    ZButton {
        d: notice.d; small: true; glyph: notice.missing ? "" : "folder"
        text: notice.missing ? d.t("知道了","知道了","Got it") : d.t("查看文档","檢視文件","View documents")
        onClicked: {
            if (notice.missing) notice.d.session.transfers.dismissFileNotice()
            else notice.review()
        }
    }
}
