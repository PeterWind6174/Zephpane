pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ApplicationWindow {
    id: root
    required property var session
    width: 590
    height: 540
    visible: true
    title: "Zephpane"
    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 18
        spacing: 10
        RowLayout {
            ComboBox {
                id: pairing
                model: ["由 Windows 发起", "由 Mac 发起"]
                onActivated: address.text = currentIndex === 0 ? root.session.localAddress : ""
            }
            TextField {
                id: address
                Layout.fillWidth: true
                text: root.session.localAddress
                placeholderText: pairing.currentIndex === 0 ? "本机 IP:48730" : "Windows IP:48730"
                onAccepted: start.clicked()
            }
            Button {
                id: start
                enabled: !root.session.connected
                text: pairing.currentIndex === 0 ? "等待连接" : "连接"
                onClicked: root.session.connectHost((pairing.currentIndex === 0 ? "listen@" : "") + address.text.trim())
            }
            Button {
                text: "断开"
                onClicked: root.session.disconnectHost()
            }
        }
        Label {
            Layout.fillWidth: true
            text: root.session.status
            wrapMode: Text.WrapAnywhere
        }
        Label {
            Layout.fillWidth: true
            text: root.session.route
            wrapMode: Text.WrapAnywhere
            visible: text.length > 0
        }
        RowLayout {
            enabled: root.session.connected
            Button {
                text: root.session.fusion ? "返回整屏" : "进入融合"
                onClicked: root.session.switchMode()
            }
            ComboBox {
                model: root.session.screens
                onActivated: root.session.selectDisplay(currentText)
            }
        }
        TextField {
            id: search
            Layout.fillWidth: true
            placeholderText: "搜索 Windows 应用和已打开的窗口"
            visible: root.session.fusion
        }
        ListView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            model: root.session.entries.filter(row => row.title.toLowerCase().includes(search.text.toLowerCase()))
            delegate: ItemDelegate {
                required property var modelData
                width: ListView.view ? ListView.view.width : 0
                text: (modelData.open ? "唤回　" : "启动　") + modelData.title
                onClicked: root.session.selectEntry(modelData)
            }
            ScrollBar.vertical: ScrollBar {}
        }
    }
}
