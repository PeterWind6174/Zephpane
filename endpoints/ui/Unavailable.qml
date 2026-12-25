pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ZPopup {
    id: notice
    required property Design d
    property string feature
    objectName: "unavailableDialog"
    anchors.centerIn: Overlay.overlay
    modal: true; focus: true; width: 368; padding: 24
    popupDesign: notice.d
    Connections {
        target: notice.d
        function onUnavailable(feature: string) {
            notice.feature = feature
            notice.open()
        }
    }
    onOpened: done.forceActiveFocus()
    contentItem: ColumnLayout {
        spacing: 16
        EntryIcon { d: notice.d; glyph: "time"; size: 46; Layout.alignment: Qt.AlignHCenter }
        ZText { d: notice.d; strong: true; px: d.headingSize; text: notice.feature; wrap: true; Layout.fillWidth: true; horizontalAlignment: Text.AlignHCenter }
        ZText { d: notice.d; muted: true; text: d.comingSoon; Layout.alignment: Qt.AlignHCenter }
        ZButton {
            id: done; d: notice.d; text: d.t("知道了","知道了","OK")
            primary: true; Layout.alignment: Qt.AlignHCenter; onClicked: notice.close()
        }
    }
}
