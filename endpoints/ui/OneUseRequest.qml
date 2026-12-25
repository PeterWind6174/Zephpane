pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

ZSheet {
    id: request
    required property string target
    required property string deviceName
    required property bool available
    property bool extras: true
    property bool hd: false
    property bool control: false
    property int selected: 0
    property string reviewed: ""
    readonly property bool current: available && !!target && target === reviewed
    readonly property int scope: 15 | (hd ? 65536 : 0) | (extras ? selected : 0)
    signal send(int limit)
    preferredWidth: 510
    glyph: "shield"
    title: control ? d.t("申请本次控制","申請本次控制","Request control once")
                   : d.t("申请本次扩展权限","申請本次擴充權限","Request extra permissions")
    function present(askControl: bool) {
        if (!available || !target) return
        reviewed = target
        control = askControl
        selected = control ? 0 : 32768 | 512
        open()
    }
    onCurrentChanged: if (visible && !current) close()
    onClosed: { reviewed = ""; selected = 0 }
    RowLayout {
        Layout.fillWidth: true; spacing: 12
        DeviceArt { laptop: false; Layout.preferredWidth: 57; Layout.preferredHeight: 42 }
        ColumnLayout {
            Layout.fillWidth: true; spacing: 4
            ZText { d: request.d; strong: true; Layout.fillWidth: true; text: request.deviceName; elide: Text.ElideMiddle }
            ZText {
                d: request.d; muted: true; wrap: true; Layout.fillWidth: true
                text: d.t("画面、键鼠控制与启动应用","畫面、鍵鼠控制與啟動應用程式","Screen, input and app launch") +
                    (request.hd ? "  ·  " + d.viewAction("hd") : "")
            }
        }
    }
    ZText {
        d: request.d; wrap: true; Layout.fillWidth: true; muted: true
        text: d.t("Windows 端确认后生效。仅在本次连接中使用，断开后保留原有权限。",
                  "Windows 確認後生效。僅限這次連線，中斷後保留原有權限。",
                  "Windows must approve. This session ends with your saved permissions unchanged.")
    }
    Repeater {
        model: request.visible && request.extras ? [
            [32768, request.d.t("播放远程声音","播放遠端聲音","Play remote sound")],
            [512, request.d.t("剪贴板文字","剪貼簿文字","Clipboard text")],
            [1024, request.d.t("剪贴板图片","剪貼簿圖片","Clipboard images")],
            [4096, request.d.t("读取交换目录","讀取交換目錄","Read Exchange files")],
            [8192, request.d.t("发送文件到 Windows","傳送檔案到 Windows","Send files to Windows")],
            [2048, request.d.t("剪贴板文件","剪貼簿檔案","Clipboard files")],
            [16384, request.d.t("端口转发","連接埠轉送","Port forwarding")]
        ] : []
        ZToggle {
            required property var modelData
            d: request.d; Layout.fillWidth: true
            readonly property int bit: modelData[0]
            objectName: "oncePermission" + bit
            text: modelData[1]
            caption: bit === 2048 ? d.t("需要同时允许读取和发送文件。","需同時允許讀取和傳送檔案。","Requires both read and send.") : ""
            on: !!(request.selected & bit)
            onUpdateValue: value => {
                let next = value ? request.selected | bit : request.selected & ~bit
                if (bit === 2048 && value) next |= 12288
                if ((next & 12288) !== 12288) next &= ~2048
                request.selected = next
            }
        }
    }
    actions: [
        Item { Layout.fillWidth: true },
        ZButton { d: request.d; text: d.t("取消","取消","Cancel"); onClicked: request.close() },
        ZButton {
            objectName: "sendOnceRequest"
            d: request.d; text: d.t("发送申请","傳送申請","Send request"); primary: true
            enabled: request.current
            onClicked: {
                if (!request.current) return
                const limit = request.scope
                request.close()
                request.send(limit)
            }
        }
    ]
}
