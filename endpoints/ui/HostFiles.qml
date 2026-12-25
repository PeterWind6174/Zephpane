pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

PageFlow {
    id: page
    readonly property Design ui: d
    readonly property var s: ui.session
    readonly property bool locked: s.busy || s.server.active
    readonly property var peers: s.devices.filter(item => item.personal && item.grants)
    property int tab: 0
    signal review(var device)
    signal accessSettings()
    onTabChanged: { cancelFlick(); contentY = 0 }
    readonly property var titles: [
        ui.t("文件目录","檔案目錄","File locations"),
        ui.t("传输队列","傳輸佇列","Transfer queue"),
        ui.t("剪贴板","剪貼簿","Clipboard"),
        ui.t("端口转发","連接埠轉送","Port forwarding"),
        ui.t("声音","音訊","Sound"),
        ui.t("目录同步","目錄同步","Folder sync"),
        ui.t("文档与备份","文件與備份","Documents and backups")
    ]
    readonly property var hints: [
        ui.t("我的设备按授权访问个人文件夹和磁盘。临时协助默认使用 Exchange，也可为本次协助选择目录。","我的裝置依授權存取個人資料夾與磁碟。臨時協助預設使用 Exchange，也可為本次協助選擇資料夾。","Your devices can use approved folders and disks. Assistance uses Exchange unless you choose a folder for this session."),
        ui.t("传输进度、冲突副本和恢复入口在发起传输的 Mac 上。本机可直接查看交换目录。","傳輸進度、衝突副本和恢復入口都在發起傳輸的 Mac 上。本機可直接查看交換資料夾。","Check progress, conflict copies and backups on the sending Mac. You can open Exchange here."),
        ui.t("文字、图片和文件分开授权。连接后在 Mac 上选择同步方向。","文字、圖片與檔案分開授權。連線後在 Mac 上選擇同步方向。","Text, images and files are separate permissions. Choose the clipboard direction on Mac."),
        ui.t("只允许已授权的设备转发端口。连接后在 Mac 上添加或停止规则。","僅允許已授權的裝置轉送連接埠。連線後在 Mac 上新增或停止規則。","Only authorized devices can forward ports. Start and stop forwarding on the connected Mac."),
        ui.t("远程收听停止后自动还原本机原来的静音状态。","遠端收聽停止後自動還原本機原來的靜音狀態。","The previous mute setting is restored when remote playback stops."),
        ui.t("在 Mac 上选择两端目录并比较差异。只读目录可供下载，仅新建目录不允许浏览。","在 Mac 選取兩端資料夾並比較差異。唯讀資料夾可供下載，僅新增資料夾不允許瀏覽。","Compare folders from Mac. Read-only locations allow downloads. Create-only locations cannot be browsed."),
        ui.t("从 Mac 发送并打开文档。写回前会备份原件，目标有变化时保留两份。","從 Mac 傳送並開啟文件。寫回前會備份原檔，目標有變更時保留兩份。","Send and open documents from Mac. Updates back up the original and preserve both versions on a conflict.")
    ]
    RowLayout {
        Layout.fillWidth: true
        ZText {
            d: page.ui; Layout.fillWidth: true; px: 12; muted: true
            text: (page.s.server.status.name || "Windows") + d.t("  ·  本机","  ·  本機","  ·  This device")
        }
        ZButton { d: page.ui; small: true; quiet: true; glyph: "shield"
            text: d.t("权限管理","權限管理","Permissions"); onClicked: page.accessSettings() }
    }
    FileTabs {
        d: page.ui; current: page.tab
        onPicked: value => page.tab = value
    }
    Box {
        d: page.ui
        PanelTitle { d: page.ui; glyph: ["folder","transfer","copy","link","speaker","refresh","doc"][page.tab]; text: page.titles[page.tab] }
        ZText { d: page.ui; wrap: true; muted: true; Layout.fillWidth: true; text: page.hints[page.tab] }
        RowLayout {
            visible: page.tab === 0; Layout.fillWidth: true
            ZText { d: page.ui; text: d.windowsFolder; Layout.fillWidth: true; strong: true }
            ZButton {
                d: page.ui; visible: page.s.local.folderSelected; enabled: !page.locked
                text: d.t("恢复默认","恢復預設","Use default"); onClicked: page.s.openLocal("clearFolder")
            }
            ZButton {
                d: page.ui; glyph: "folder"; enabled: !page.locked
                text: d.t("选择文件夹","選取資料夾","Choose folder"); onClicked: page.s.openLocal("folder")
            }
        }
        ZText {
            d: page.ui; visible: page.tab === 0 && page.locked; wrap: true; Layout.fillWidth: true; muted: true; px: 12
            text: page.s.server.active ? d.t("退出账号后可更改临时协助目录。","登出帳號後可更改臨時協助資料夾。","Sign out to change the assistance folder.")
                : d.t("暂停接入或结束共享后可选择临时目录。","暫停連線或結束分享後可選擇臨時資料夾。","Pause access or end sharing to choose a temporary folder.")
        }
        ZButton {
            d: page.ui; visible: [0,1,5,6].includes(page.tab); small: true; glyph: "folder"
            text: d.t("打开交换目录","開啟交換資料夾","Open Exchange"); onClicked: page.s.openLocal("exchange")
        }
        ZToggle {
            d: page.ui; visible: page.tab === 4; Layout.fillWidth: true
            text: d.t("远程收听时静音本机扬声器","遠端收聽時靜音本機揚聲器","Mute Windows during remote playback")
            on: page.s.muteRemote; onUpdateValue: value => page.s.setPreference("muteRemote", value)
        }
        ZButton {
            d: page.ui; visible: page.tab === 4; small: true; glyph: "speaker"
            text: d.t("单应用四路混音","單一應用程式四路混音","Four-channel mixer"); onClicked: d.unavailable(text)
        }
        ZButton {
            d: page.ui; visible: page.tab === 1; small: true; glyph: "transfer"
            text: d.t("从 Windows 发起传输","從 Windows 發起傳輸","Start a transfer from Windows")
            onClicked: d.unavailable(text)
        }
    }
    Box {
        d: page.ui
        PanelTitle { d: page.ui; glyph: "devices"; text: d.t("设备权限","裝置權限","Device permissions"); hint: String(page.peers.length) }
        ZText { d: page.ui; visible: !page.peers.length; muted: true; wrap: true; Layout.fillWidth: true
            text: d.t("配对自己的设备后可在此管理权限。","配對自己的裝置後可在此管理權限。","Pair a personal device to manage access here.") }
        Repeater {
            model: page.peers
            RowLayout {
                id: device
                required property var modelData
                Layout.fillWidth: true
                ColumnLayout {
                    Layout.fillWidth: true
                    ZText { d: page.ui; Layout.fillWidth: true; strong: true; text: device.modelData.name }
                    ZText {
                        d: page.ui; Layout.fillWidth: true; muted: true; px: 12; wrap: true
                        text: d.savedExtras(device.modelData.grants & [12288,12288,3584,16384,32768,12288,12288][page.tab])
                              || d.t("未授权","未授權","Not allowed")
                    }
                }
                ZButton {
                    d: page.ui; small: true; enabled: page.s.canReview
                    text: d.t("管理","管理","Manage"); onClicked: page.review(device.modelData)
                }
            }
        }
    }
}

