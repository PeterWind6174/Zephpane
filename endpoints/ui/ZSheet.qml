pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

// Keep the title and the action row stationary, even on a short display.
ZPopup {
    id: sheet
    required property Design d
    required property string title
    property string glyph: "info"
    property int preferredWidth: 490
    property int minimumBody: 0
    default property alias sections: body.data
    property alias actions: footer.data
    parent: Overlay.overlay
    anchors.centerIn: Overlay.overlay
    focus: true
    modal: true
    padding: 22
    width: Math.min(preferredWidth, (Overlay.overlay?.width || 580) - 40)
    height: Math.min(Math.max(body.implicitHeight, minimumBody) + head.implicitHeight
                     + (footer.visible ? footer.implicitHeight + 18 : 0) + 18 + 2 * padding,
                     (Overlay.overlay?.height || 650) - 40)
    closePolicy: Popup.CloseOnEscape
    onOpened: scroll.contentItem.contentY = 0
    popupDesign: sheet.d
    contentItem: ColumnLayout {
        spacing: 18
        RowLayout {
            id: head
            Layout.fillWidth: true
            spacing: 10
            Rectangle {
                implicitWidth: 34; implicitHeight: 34; radius: 10; color: sheet.d.tint
                Glyph { anchors.centerIn: parent; size: 20; name: sheet.glyph; ink: sheet.d.accent }
            }
            ZText { d: sheet.d; Layout.fillWidth: true; text: sheet.title; px: 17; strong: true; wrap: true }
            ZButton {
                d: sheet.d; glyph: "close"; quiet: true; small: true
                hint: d.t("关闭","關閉","Close")
                onClicked: sheet.close()
            }
        }
        ScrollView {
            id: scroll
            Layout.fillWidth: true; Layout.fillHeight: true
            Layout.minimumHeight: 0
            clip: true
            contentWidth: availableWidth; contentHeight: body.implicitHeight
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
            ColumnLayout {
                id: body
                // Do not make line wrapping depend on whether a scrollbar has just appeared.
                width: Math.max(1, sheet.availableWidth - 9)
                spacing: 13
            }
        }
        RowLayout {
            id: footer
            Layout.fillWidth: true; spacing: 9
            visible: children.length > 0
        }
    }
}
