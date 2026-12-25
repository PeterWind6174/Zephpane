pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

ColumnLayout {
    id: sample
    required property Design d
    required property var item
    readonly property bool image: !!item.thumbnail
    Layout.fillWidth: true
    spacing: 7
    Rectangle {
        Layout.fillWidth: true
        implicitHeight: sample.image ? 148 : content.implicitHeight + 22
        radius: 9
        color: sample.d.faint
        Image {
            visible: sample.image
            anchors.centerIn: parent
            width: Math.min(300, parent.width - 20)
            height: 124
            cache: false
            source: sample.item.thumbnail ?? ""
            fillMode: Image.PreserveAspectFit
        }
        ZText {
            id: content
            d: sample.d
            visible: !sample.image
            anchors.centerIn: parent
            width: parent.width - 24
            maximumLineCount: 4
            wrap: true
            elide: Text.ElideRight
            text: (sample.item.sample ?? "") + (sample.item.more ? "…" : "")
        }
    }
    ZText {
        d: sample.d
        Layout.fillWidth: true
        muted: true
        px: 12
        text: sample.image ? (sample.item.width + " × " + sample.item.height + " px")
              : d.t("纯文字","純文字","Plain text") + "   ·   " + (sample.item.bytes ?? 0) + " B"
    }
}
