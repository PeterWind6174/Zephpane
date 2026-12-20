pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

PageFlow {
    id: options
    required property int page
    signal manageApps()
    signal accountSettings()
    signal accessSettings()
    readonly property Design ui: d
    readonly property var s: ui.session
    readonly property var local: s.local
    readonly property bool agent: page === 2
    readonly property bool locked: s.busy || s.server.active
    component ChoiceLine: RowLayout {
        id: line
        required property string setting
        required property string label
        required property var items
        Layout.fillWidth: true
        spacing: 15
        ZText { d: options.ui; text: line.label; Layout.fillWidth: true; wrap: true }
        ZChoice {
            d: options.ui; current: options.ui.pref[line.setting]; options: line.items
            onPicked: value => options.s.setPreference(line.setting, value)
        }
    }
    Box {
        d: options.ui; visible: options.page === 3; gap: 7
        PanelTitle {
            objectName: options.page === 3 ? "workspaceEdition" : ""
            d: options.ui; glyph: "pc"; hint: options.s.build
            text: options.local.managed
                ? d.t("Zephpane 安装版","Zephpane 安裝版","Zephpane · Installed")
                : d.t("Zephpane 便携版模式","Zephpane 可攜版模式","Zephpane · Portable mode")
        }
        ZText {
            objectName: options.page === 3 ? "serviceState" : ""
            d: options.ui; Layout.fillWidth: true; wrap: true
            text: options.local.managed
                ? d.t("当前工作台由 Windows 系统服务启动并管理。",
                      "目前的工作台由 Windows 系統服務啟動並管理。",
                      "The Windows service starts and manages this workspace.")
                : d.t("当前工作台独立运行，未由 Windows 系统服务托管。",
                      "目前的工作台獨立執行，未由 Windows 系統服務管理。",
                      "This workspace runs independently of the Windows service.")
        }
        ZText {
            objectName: options.page === 3 ? "serviceScope" : ""
            d: options.ui; Layout.fillWidth: true; wrap: true; muted: true; px: 12
            text: d.t("远程控制仅限登录后的普通桌面。即使程序常驻托盘，解锁 Windows、处理 UAC 提示和操作管理员窗口也需在本机完成。",
                      "遠端控制僅限登入後的一般桌面。即使程式常駐系統匣，解鎖 Windows、回應 UAC 提示和操作系統管理員視窗也須在本機完成。",
                      "Remote control is limited to the desktop after sign-in. Even with the app in the tray, use this PC to unlock Windows, respond to UAC prompts or control administrator windows.")
        }
    }
    Box {
        d: options.ui; visible: options.page === 3
        PanelTitle { d: options.ui; glyph: "shield"; text: d.t("账号与访问","帳號與存取","Account & access") }
        RowLayout {
            ZButton {
                objectName: options.page === 3 ? "accountSettings" : ""
                d: options.ui; glyph: "link"
                text: d.t("账号与临时协助","帳號與臨時協助","Account & help")
                enabled: !options.s.busy || options.s.idleStandby || options.s.phase === "retrying"
                onClicked: options.accountSettings()
            }
            ZButton {
                objectName: options.page === 3 ? "accessSettings" : ""
                d: options.ui; glyph: "prefs"
                text: d.t("接入与安全","接入與安全","Access & security")
                onClicked: options.accessSettings()
            }
        }
    }
    ZText {
        d: options.ui; Layout.fillWidth: true; wrap: true; visible: options.locked; color: d.warning
        text: options.s.server.active
            ? d.t("更改应用范围、目录或本机优先时长前，请先退出自建账号。","變更應用程式範圍、目錄或本機優先時間前，請先登出自建帳號。","Sign out of your server to edit app scope, folders or local input priority.")
            : options.s.idleStandby
            ? d.t("更改应用范围、文件目录或本机优先时长前，请先暂停接入。","變更應用程式範圍、檔案目錄或本機優先時間前，請先暫停接入。","Suspend access to edit app scope, folders or local input priority.")
            : d.t("共享期间设置已锁定。结束连接后可以修改。","共享期間設定已鎖定。結束連線後可以修改。","Settings are locked until the session ends.")
    }
    Box {
        d: options.ui; visible: options.page === 1 || options.agent
        PanelTitle {
            d: options.ui; glyph: options.agent ? "agent" : "grid"
            text: options.agent ? d.t("Agent 访问范围","Agent 存取範圍","Agent access") : d.t("共享的应用","共享的應用程式","Shared apps")
        }
        ZText {
            d: options.ui; wrap: true; muted: true; Layout.fillWidth: true
            text: options.agent
                ? d.t("默认不向 Agent 开放应用。选择允许查询或截图的应用后，仍需在连接请求中分别授权。","預設不向 Agent 開放應用程式。選擇允許查詢或截圖的應用程式後，仍須在連線要求中分別授權。","Agents have no access by default. Select apps here, then approve the requested permissions per session.")
                : d.t("控制哪些应用可以单独显示或远程启动。共享整个桌面时，屏幕上的内容仍然可见。","選擇可單獨顯示或遠端啟動的應用程式。共享整個桌面時，螢幕內容仍然可見。","Choose which apps can appear individually or launch remotely. Everything on screen remains visible when sharing the whole desktop.")
        }
        RowLayout {
            Layout.fillWidth: true
            ZText {
                d: options.ui; Layout.fillWidth: true; wrap: true
                text: options.agent ? d.t("允许查询 %1 项   ·   允许截图 %2 项","允許查詢 %1 項   ·   允許截圖 %2 項","Inspect %1   ·   Capture %2").arg(options.local.inspect).arg(options.local.screenshots)
                                    : d.t("已隐藏 %1 项   ·   禁止启动 %2 项","已隱藏 %1 項   ·   禁止啟動 %2 項","Hidden %1   ·   Launch blocked %2").arg(options.local.hidden).arg(options.local.noLaunch)
            }
            ZButton {
                objectName: options.agent ? "agentScopeButton" : (options.page === 1 ? "appScopeButton" : "")
                d: options.ui; primary: true; enabled: !options.locked; glyph: "prefs"
                text: d.t("管理应用范围","管理應用程式範圍","Manage apps")
                onClicked: options.manageApps()
            }
        }
    }
    Box {
        d: options.ui; visible: options.page === 3; enabled: !options.locked || options.s.idleAccess
        PanelTitle { d: options.ui; glyph: "prefs"; text: d.t("外观与语言","外觀與語言","Appearance & language") }
        ChoiceLine {
            objectName: options.page === 3 ? "workspaceLanguage" : ""
            setting: "language"; label: options.ui.t("语言","語言","Language")
            items: [["zh-Hans","简体中文"],["zh-Hant","繁體中文"],["en","English"]]
        }
        ChoiceLine {
            setting: "theme"; label: options.ui.t("主题","主題","Theme")
            items: [["system",options.ui.t("跟随系统","跟隨系統","System")],["light",options.ui.t("浅色","淺色","Light")],["dark",options.ui.t("深色","深色","Dark")]]
        }
        ZToggle {
            d: options.ui; Layout.fillWidth: true; on: d.pref.listMode
            text: d.t("紧凑设备列表","精簡裝置清單","Compact device list")
            onUpdateValue: value => options.s.setPreference("listMode", value)
        }
    }
    Box {
        d: options.ui; visible: options.page === 3; enabled: !options.locked
        PanelTitle { d: options.ui; glyph: "time"; text: d.t("本机操作优先","本機操作優先","Local control") }
        ZText {
            d: options.ui; wrap: true; muted: true; Layout.fillWidth: true
            text: d.t("使用本机键鼠后，暂停远程输入的时长","使用本機鍵鼠後，暫停遠端輸入的時間","How long to pause remote input after local activity")
        }
        RowLayout {
            spacing: 12
            ZButton {
                d: options.ui; text: "−"; enabled: options.local.delay > 1
                hint: d.t("减少一秒","減少一秒","One second less")
                onClicked: options.s.setPreference("delay", options.local.delay - 1)
            }
            ZText { d: options.ui; text: d.t("%1 秒","%1 秒","%1 s").arg(options.local.delay); strong: true }
            ZButton {
                d: options.ui; text: "+"; enabled: options.local.delay < 30
                hint: d.t("增加一秒","增加一秒","One second more")
                onClicked: options.s.setPreference("delay", options.local.delay + 1)
            }
        }
    }
    Box {
        d: options.ui; visible: options.page === 4
        PanelTitle { d: options.ui; glyph: "folder"; text: d.t("文件目录","檔案目錄","File folder") }
        ZText {
            d: options.ui; wrap: true; muted: true; Layout.fillWidth: true
            text: d.t("本人设备可以浏览个人文件夹和本机磁盘。临时协助默认使用 Exchange，也可单独选择一个文件夹。","本人裝置可以瀏覽個人資料夾和本機磁碟。臨時協助預設使用 Exchange，也可單獨選擇一個資料夾。","Your devices can browse your home folder and local disks. Temporary sessions use Exchange or one folder you choose.")
        }
        RowLayout {
            ZText { d: options.ui; text: d.windowsFolder; Layout.fillWidth: true; strong: true }
            ZButton {
                d: options.ui; visible: options.local.folderSelected; enabled: !options.locked
                text: d.t("恢复默认","恢復預設","Use default")
                onClicked: options.s.openLocal("clearFolder")
            }
            ZButton {
                d: options.ui; glyph: "folder"; enabled: !options.locked
                text: d.t("选择文件夹","選取資料夾","Choose folder")
                onClicked: options.s.openLocal("folder")
            }
        }
    }
}
