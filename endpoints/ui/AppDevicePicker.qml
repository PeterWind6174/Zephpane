pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

// This sheet only chooses a library. Connecting always takes a second,
// explicit gesture on an app or workspace belonging to the selected PC.
ZSheet {
    id: picker
    required property var choices
    required property string currentDevice
    property bool showAll: false
    signal picked(string deviceId)
    signal allDevices()
    glyph: "devices"
    title: d.t("切换设备","切換裝置","Switch device")
    Repeater {
        model: picker.visible ? picker.choices : []
        ZButton {
            required property var modelData
            required property int index
            objectName: "pickLibraryDevice" + index
            d: picker.d; Layout.fillWidth: true; start: true
            selected: picker.currentDevice === modelData.id
            glyph: selected ? "tick" : "pc"; text: modelData.name
            onClicked: {
                const id = modelData.id
                picker.close()
                picker.picked(id)
            }
        }
    }
    actions: [
        ZButton {
            d: picker.d; glyph: "devices"; quiet: true; visible: picker.showAll
            text: d.t("全部设备","所有裝置","All devices")
            onClicked: { picker.close(); picker.allDevices() }
        },
        Item { Layout.fillWidth: true },
        ZButton { d: picker.d; text: d.t("完成","完成","Done"); onClicked: picker.close() }
    ]
}
