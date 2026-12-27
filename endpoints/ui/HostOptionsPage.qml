pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

PageFlow {
    id: options
    property string tab: "general"
    onTabChanged: { cancelFlick(); contentY = 0 }
    signal accountSettings()
    signal accessSettings()
    readonly property Design ui: d
    readonly property var s: ui.session
    readonly property var local: s.local
    readonly property bool locked: s.busy || s.server.active
    Box {
        d: options.ui; visible: options.tab === "advanced"; gap: 7
        PanelTitle {
            objectName: "workspaceEdition"
            d: options.ui; glyph: "pc"; hint: options.s.build
            text: options.local.managed
                ? d.t("Zephpane 安装版","Zephpane 安裝版","Zephpane · Installed")
                : d.t("Zephpane 便携版模式","Zephpane 可攜版模式","Zephpane · Portable mode")
        }
        ZText {
            objectName: "serviceState"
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
            objectName: "serviceScope"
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
                objectName: "cleanOldVersions"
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
        d: options.ui; visible: options.tab === "general"
        PanelTitle { d: options.ui; glyph: "shield"; text: d.t("账号与访问","帳號與存取","Account & access") }
        RowLayout {
            ZButton {
                objectName: "accountSettings"
                d: options.ui; glyph: "link"
                text: d.t("账号与临时协助","帳號與臨時協助","Account & help")
                enabled: !options.s.busy || options.s.idleStandby || options.s.phase === "retrying"
                onClicked: options.accountSettings()
            }
            ZButton {
                objectName: "accessSettings"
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
        d: options.ui; visible: options.tab === "general"
        ZToggle {
            d: options.ui; Layout.fillWidth: true
            objectName: "muteRemote"
            text: d.t("远程连接时静音 Windows 本机扬声器","遠端連線時靜音 Windows 本機揚聲器","Mute Windows speakers during remote audio")
            on: options.s.muteRemote
            caption: options.s.busy && !options.s.idleAccess
                ? d.t("本次连接生效。停止收听后恢复原静音状态。","本次連線生效。停止收聽後還原原有靜音狀態。","For this session. Original mute is restored when listening stops.")
                : d.t("我的设备在 Mac 播放系统声音时生效。断开后恢复原状。","我的裝置在 Mac 播放系統音訊時生效。中斷後還原。","While my Mac plays system audio. The prior setting is restored on disconnect.")
            onUpdateValue: value => options.s.setPreference("muteRemote", value)
        }
        ZButton { d: options.ui; small: true; glyph: "speaker"; text: d.t("单应用四路混音","單一應用程式四路混音","Four-channel mixer"); onClicked: d.unavailable(text) }
    }
    AppearancePane {
        d: options.ui; visible: options.tab === "appearance"; enabled: !options.locked || options.s.idleAccess
    }
    Box {
        d: options.ui; visible: options.tab === "keyboard"; enabled: !options.locked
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
        d: options.ui; visible: options.tab === "display"
        PanelTitle { d: options.ui; glyph: "pc"; text: d.t("画面与显示器","畫面與顯示器","Picture and displays") }
        ZText {
            d: options.ui; Layout.fillWidth: true; muted: true; wrap: true
            text: d.t("由 Mac 发起连接时，在 Mac 的「显示」中选择显示器、比例和缩放。","從 Mac 發起連線時，請在 Mac 的「顯示」中選擇顯示器、比例和縮放。","For sessions started from Mac, choose displays and scaling on the Mac.")
        }
        ZButton {
            d: options.ui; text: d.t("Windows 显示设置","Windows 顯示設定","Windows display settings")
            onClicked: Qt.openUrlExternally("ms-settings:display")
        }
        ZButton {
            d: options.ui; text: d.t("远程画质与缩放","遠端畫質與縮放","Remote quality and scaling")
            onClicked: d.unavailable(text)
        }
    }
    Box {
        d: options.ui; visible: options.tab === "advanced"
        PanelTitle {
            d: options.ui; glyph: "info"; text: "Zephpane"; hint: d.shell.build
            ZButton {
                objectName: "checkUpdates"; d: options.ui; small: true; glyph: "refresh"
                text: d.updatesLabel(options.s.updates.state)
                onClicked: options.s.updates.show()
            }
        }
    }
}
