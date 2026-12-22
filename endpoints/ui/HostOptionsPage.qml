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
            text: options.local.managed
                ? d.t("解锁和 UAC 确认仅供本人操作。需要暂停接入时，可在「设备」关闭「允许本机被控」。",
                      "解鎖和 UAC 確認僅供本人操作。需要暫停連線時，可在「裝置」關閉「允許控制本機」。",
                      "Only the owner can unlock Windows or answer UAC prompts. Turn off Allow remote access in Devices to pause connections.")
                : d.t("便携版需要先登录 Windows。解锁、UAC 确认和管理员窗口操作请在这台电脑上完成。",
                      "可攜版需要先登入 Windows。解鎖、UAC 確認及系統管理員視窗操作請在這部電腦上完成。",
                      "Sign in to Windows before using the portable app. Use this PC to unlock Windows, respond to UAC or control administrator windows.")
        }
        RowLayout {
            visible: !!options.local.managed
            Layout.fillWidth: true
            ZButton {
                objectName: options.page === 3 ? "cleanOldVersions" : ""
                d: options.ui; small: true
                enabled: options.s.cleanupStatus !== "running"
                text: enabled ? d.t("清理旧版本缓存","清理舊版本快取","Clean old versions")
                              : d.t("清理中…","清理中…","Cleaning…")
                onClicked: options.s.cleanOldVersions()
            }
            ZText {
                d: options.ui; Layout.fillWidth: true; wrap: true; px: 12; muted: true
                text: options.s.cleanupStatus === "failed"
                    ? d.t("清理未完成。请用安装账号检查文件占用后重试。","清理未完成。請用安裝帳號檢查檔案佔用後重試。","Use the installing account and close old versions before retrying.")
                    : options.s.cleanupStatus === "cancelled"
                    ? d.t("已取消清理。","已取消清理。","Cleanup cancelled.")
                    : options.s.cleanupStatus === "done"
                    ? d.t("清理完成，已保留当前版与上一个回退版。","清理完成，已保留目前與上一個回退版本。","Cleanup complete. Current and previous versions kept.")
                    : d.t("需管理员确认。保留当前版本和上一个回退版本。","需要管理員確認。保留目前和上一個回退版本。","Requires administrator approval. Keeps current and previous versions.")
            }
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
        d: options.ui; Layout.fillWidth: true; wrap: true; visible: options.locked; muted: true; px: 12
        text: options.s.server.active
            ? d.t("退出账号后可修改灰色选项。","登出帳號後可修改灰色選項。","Sign out to edit unavailable settings.")
            : options.s.idleStandby
            ? d.t("暂停接入后可修改灰色选项。","暫停連線後可修改灰色選項。","Pause access to edit unavailable settings.")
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
        d: options.ui; visible: options.page === 3
        ZToggle {
            d: options.ui; Layout.fillWidth: true
            objectName: options.page === 3 ? "muteRemote" : ""
            text: d.t("远程连接时静音 Windows 本机扬声器","遠端連線時靜音 Windows 本機揚聲器","Mute Windows speakers during remote audio")
            on: options.s.muteRemote
            caption: options.s.busy && !options.s.idleAccess
                ? d.t("本次连接生效。停止收听后恢复原静音状态。","本次連線生效。停止收聽後還原原有靜音狀態。","For this session. Original mute is restored when listening stops.")
                : d.t("我的设备在 Mac 播放系统声音时生效。断开后恢复原状。","我的裝置在 Mac 播放系統音訊時生效。中斷後還原。","While my Mac plays system audio. The prior setting is restored on disconnect.")
            onUpdateValue: value => options.s.setPreference("muteRemote", value)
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
