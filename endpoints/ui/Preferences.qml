pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

ColumnLayout {
    id: prefs
    objectName: "preferencesPage"
    required property Design d
    readonly property Design ui: d
    property string tab: "general"
    spacing: 0
    onTabChanged: if (scroll) { scroll.cancelFlick(); scroll.contentY = 0 }
    readonly property var values: ui.pref
    function update(key: string, value) { ui.session.setPreference(key, value) }
    component SwitchLine: ZToggle {
        required property string setting
        d: prefs.ui; Layout.fillWidth: true
        on: !!prefs.values[setting]
        onUpdateValue: value => prefs.update(setting, value)
    }
    component ChoiceLine: RowLayout {
        id: line
        required property string setting
        required property string label
        required property var items
        Layout.fillWidth: true
        spacing: 15
        ZText { d: prefs.ui; text: line.label; Layout.fillWidth: true; wrap: true }
        ZChoice {
            d: prefs.ui; current: prefs.values[line.setting]; options: line.items
            onPicked: value => prefs.update(line.setting, value)
        }
    }
    signal page(int index)
    signal diagnostics(int page)
    signal soundPanel()
    signal toast(string message)
    SettingsTabs {
        d: prefs.ui; current: prefs.tab
        onPicked: value => prefs.tab = value
    }
    PageFlow {
        id: scroll; d: prefs.ui
        Layout.fillWidth: true; Layout.fillHeight: true
        AccountSettings {
            d: prefs.ui; visible: prefs.tab === "account"
            onDevices: prefs.page(0)
            onAssist: prefs.page(6)
        }
        Box {
            d: prefs.ui; visible: prefs.tab === "access"
            PanelTitle { d: prefs.ui; glyph: "pc"; text: d.t("本机接入","本機接入","Access to this Mac") }
            ZToggle {
                d: prefs.ui; Layout.fillWidth: true; on: false
                text: d.t("允许本机被控","允許控制本機","Allow remote access")
                caption: d.t("目前可在 Mac 上连接 Windows。","目前可在 Mac 上連接 Windows。","Connect to Windows from this Mac.")
                onUpdateValue: d.unavailable(d.t("远程控制 Mac","遠端控制 Mac","Control this Mac"))
            }
            ZButton { d: prefs.ui; glyph: "assist"; text: d.pages[6].label; onClicked: prefs.page(6) }
        }
        Box {
            d: prefs.ui; visible: prefs.tab === "permissions"
            PanelTitle { d: prefs.ui; glyph: "shield"; text: d.t("设备权限","裝置權限","Device permissions") }
            ZText {
                d: prefs.ui; Layout.fillWidth: true; wrap: true; muted: true
                text: d.t("可在设备卡片的「连接设置 → 权限与详情」查看每台电脑的授权。在 Windows 的「权限管理」中可限制或撤销授权。",
                          "在裝置的連線設定檢視各項授權。在 Windows 的權限管理可限制或撤銷授權。",
                          "Open Connection settings on a device to see its grants. Limit or revoke access in Windows permissions.")
            }
            RowLayout {
                ZButton { d: prefs.ui; glyph: "devices"; text: d.t("我的设备","我的裝置","My devices"); onClicked: prefs.page(0) }
                ZButton { d: prefs.ui; glyph: "agent"; text: d.pages[2].label; onClicked: prefs.page(2) }
            }
        }
        VideoPanel {
            d: prefs.ui; visible: prefs.tab === "general"
            onDetails: prefs.diagnostics(0)
        }
        Box {
            d: prefs.ui; visible: prefs.tab === "general"
            PanelTitle {
                d: prefs.ui; glyph: "speaker"; text: d.t("声音","聲音","Audio")
                ZButton { d: prefs.ui; small: true; text: d.t("单应用四路混音","單一應用程式四路混音","Four-channel mixer"); onClicked: d.unavailable(text) }
            }
            ZText {
                d: prefs.ui; muted: true; Layout.fillWidth: true; wrap: true
                visible: !prefs.ui.session.sound.personal
                text: d.t("跟随 macOS 当前输出设备。连接后可在这里切换 Windows 扬声器静音。",
                    "跟隨 macOS 目前輸出裝置。連線後可在此切換 Windows 喇叭靜音。",
                    "Uses the current macOS output. Connect to mute or unmute Windows speakers here.")
            }
            SwitchLine {
                objectName: "autoPlayOnConnect"
                setting: "playOnConnect"; text: d.t("连接时自动播放远程声音","連線時自動播放遠端音訊","Play remote audio on connect")
                caption: d.t("下次连接「我的设备」并获得声音权限时生效。","下次連線「我的裝置」並獲得音訊權限後生效。","Applies next time you connect to a personal device with audio access.")
            }
            PlaybackControls { d: prefs.ui; onToast: message => prefs.toast(message) }
            RowLayout {
                Layout.fillWidth: true
                ZText {
                    d: prefs.ui; Layout.fillWidth: true; wrap: true
                    text: d.t("选择声音来源与音质","選擇音訊來源與音質","Sources and audio quality")
                }
                ZButton {
                    d: prefs.ui; small: true; glyph: "speaker"; objectName: "openSoundSettings"
                    enabled: !d.session.transfersOnly
                    text: d.t("声音面板","音訊面板","Sound panel")
                    onClicked: prefs.soundPanel()
                }
            }
        }
        Box {
            d: prefs.ui; visible: prefs.tab === "general"
            PanelTitle { d: prefs.ui; glyph: "devices"; text: d.t("工作区","工作區","Workspace") }
            SwitchLine {
                setting: "startFusion"; text: d.t("新设备优先使用标准融合","新裝置優先使用標準融合","Start new devices in standard Fusion")
                caption: d.t("已配对设备沿用上次视图，也可在设备页单独选择。","已配對裝置沿用上次檢視，也能在裝置頁個別選擇。","Paired devices use their last view. You can change it in Devices.")
            }
            SwitchLine {
                setting: "hideOnShare"; text: d.t("远程画面出现后自动收起主窗口","遠端畫面出現後自動收合主視窗","Hide the workspace when video appears")
                caption: d.t("只在设备页自动收起。断开时恢复窗口。","僅在裝置頁自動收合。中斷時還原視窗。","Only on the Devices page. Restore the window when you disconnect.")
            }
            SwitchLine {
                setting: "keepMenu"; text: d.t("关闭主窗口后留在菜单栏","關閉主視窗後保留在選單列","Keep running in the menu bar when the window closes")
                caption: d.t("从菜单栏退出会结束连接。","從選單列結束會中斷連線。","Quitting from the menu bar ends the session.")
            }
            SwitchLine {
                setting: "recoverWake"; enabled: !!prefs.values.rememberDevices
                text: d.t("开盖后恢复上次连接","開蓋後恢復上次連線","Reconnect after waking")
                caption: d.t("只恢复睡眠前连接的个人设备。主动断开和临时协助不会重连。",
                             "只恢復睡眠前連線的個人裝置。主動中斷和臨時協助不會重連。",
                             "Only for your own devices. Manually disconnected sessions and temporary assistance stay disconnected.")
            }
        }
        Box {
            visible: prefs.tab === "general"
            d: prefs.ui
            PanelTitle { d: prefs.ui; glyph: "doc"; text: d.t("访达打开方式","Finder 打開方式","Finder Open With") }
            ChoiceLine {
                objectName: "temporaryRetention"
                setting: "temporaryDays"
                label: prefs.ui.t("临时文件保留时间","暫存檔案保留時間","Keep temporary files")
                items: [[0,prefs.ui.t("从不清理","永不清理","Never clean up")],
                        [1,prefs.ui.t("1 天","1 天","1 day")], [7,prefs.ui.t("7 天","7 天","7 days")],
                        [14,prefs.ui.t("14 天","14 天","14 days")], [30,prefs.ui.t("30 天","30 天","30 days")]]
            }
            ZText {
                d: prefs.ui; muted: true; wrap: true; px: 12; Layout.fillWidth: true
                text: d.t("连接个人设备时，只清理这台 Mac 放进 Windows 临时文件夹且超过保留时间未修改的副本。Mac 原件和其他模式的文件不受影响。",
                          "連線個人裝置時，只清理由這台 Mac 放入 Windows 暫存資料夾且超過保留時間未修改的副本。Mac 原檔和其他模式的檔案不受影響。",
                          "When connected to your own PC, remove only temporary copies from this Mac that have not been modified within the selected period. Originals and other copies are kept.")
            }
        }
        Box {
            visible: prefs.tab === "display"
            d: prefs.ui
            PanelTitle { d: prefs.ui; glyph: "expand"; text: d.t("显示与高清融合","顯示與高畫質融合","Display & HD Fusion") }
            Repeater {
                model: prefs.tab === "display" && prefs.ui.session.connected
                       ? prefs.ui.session.monitors.filter(m => m.virtualOutput || m.virtualScreen) : []
                ColumnLayout {
                    id: output
                    required property var modelData
                    required property int index
                    Layout.fillWidth: true; spacing: 4
                    ZText {
                        d: prefs.ui; strong: true; wrap: true; Layout.fillWidth: true
                        text: d.screen(output.modelData, output.index)
                    }
                    ZText {
                        d: prefs.ui; muted: true; wrap: true; px: 12; Layout.fillWidth: true
                        text: d.screenStats(output.modelData, true)
                    }
                }
            }
            ChoiceLine {
                setting: "scaleMode"; label: prefs.ui.t("初始窗口尺寸","初始視窗尺寸","Initial window size")
                items: [["auto",prefs.ui.t("自适应","自動調整","Auto fit")],["pixel",prefs.ui.t("原始像素","原始像素","Actual pixels")]]
            }
            ChoiceLine {
                setting: "zoom"; label: prefs.ui.t("默认等比缩放","預設等比例縮放","Default scale")
                items: [[0.75,"75%"],[1,"100%"],[1.25,"125%"],[1.5,"150%"]]
            }
            ZButton {
                visible: prefs.ui.session.connected && d.allowed(2)
                d: prefs.ui; glyph: "fusion"; text: d.t("选择这台设备的融合方式","選擇此裝置的融合方式","Fusion mode for this device")
                detail: !d.session.fusionTarget ? "" : d.session.fusionTarget === "standard" ? d.t("标准","標準","Standard") : "HD"
                onClicked: d.session.planFusion(false)
            }
            SwitchLine {
                setting: "rememberMacFrames"; enabled: !!prefs.values.rememberDevices
                text: d.t("记住融合窗口的位置和大小","記住融合視窗的位置與大小","Remember Fusion window positions and sizes")
                caption: d.t("只在这台 Mac 上记住我的设备布局。","只在這部 Mac 上記住我的裝置佈局。","Remember layouts for your own devices on this Mac only.")
            }
            SwitchLine { setting: "toolbar"; text: d.t("整屏时展开控制条","整個桌面時展開控制列","Expand desktop controls")
                caption: d.t("关闭后仍可在画面顶部点击小按钮随时展开。","關閉後仍可在畫面上方點按小按鈕隨時展開。","When off, click the small top button to expand controls anytime.") }
            SwitchLine { setting: "desktopStatus"; text: d.t("显示整屏连接状态条","顯示整個桌面連線狀態列","Show desktop connection status")
                caption: d.t("整屏顶部显示连接方式、编码、延迟和实际码率。融合窗口保持简洁。","整個桌面上方顯示連線方式、編碼、延遲和實際位元率。融合視窗保持簡潔。","Show connection, codec, latency and measured bitrate above the remote desktop only.") }
            ZText {
                d: prefs.ui
                text: d.t("整屏分辨率","整個桌面解析度","Desktop resolution")
            }
            ZChoice {
                objectName: "desktopMatchChoice"
                d: prefs.ui; Layout.fillWidth: true; spread: true
                enabled: d.session.desktopMatchAvailable
                current: d.session.desktopRestorePending ? -1 : (d.session.desktopMatched ? 1 : 0)
                options: [[0, d.t("保持原分辨率","保留原解析度","Keep original")],
                          [1, d.t("匹配 Mac 比例","符合 Mac 比例","Match Mac aspect")]]
                onPicked: value => d.session.setDesktopMatch(value === 1)
            }
            ZText {
                d: prefs.ui; muted: true; wrap: true; px: 12; Layout.fillWidth: true
                text: d.session.desktopRestorePending
                    ? d.t("还原尚未完成。请接回同一显示器后选择「保持原分辨率」。","還原尚未完成。請接回同一顯示器後選擇「保留原解析度」。","Reconnect the same display and choose Keep original to restore it.")
                    : d.session.desktopMatchAvailable
                    ? d.t("仅临时调整当前 Windows 显示器，切回融合或断开时还原。","僅暫時調整目前的 Windows 顯示器，切回融合或中斷時還原。","Changes only this display until you return to Fusion or disconnect.")
                    : d.t("控制「我的设备」时，选择单个整屏并允许高清布局即可调整。","控制「我的裝置」時，選取單一桌面並允許高畫質佈局即可調整。","Select one desktop on a personal device with HD layout access.")
            }
            SwitchLine {
                setting: "keepLayout"; text: d.t("切换到整屏时保留高清布局","切換至整個桌面時保留高畫質佈局","Preserve HD layout when switching to desktop")
                caption: d.t("正常断开时仍会还原。虚拟屏由 Windows 管理。","正常中斷時仍會還原。虛擬螢幕由 Windows 管理。","The original layout returns on disconnect. Windows manages the virtual display.")
            }
            ChoiceLine {
                setting: "restoreDelay"; label: prefs.ui.t("意外断开后还原","意外中斷後還原","Restore after connection loss")
                items: [[0,prefs.ui.t("立即","立即","Now")],[10,"10 s"],[30,"30 s"],[60,"60 s"],[120,"120 s"]]
            }
        }
        Box {
            d: prefs.ui; visible: prefs.tab === "display"
            PanelTitle { d: prefs.ui; glyph: "grid"; text: d.t("融合应用","融合應用程式","Fusion apps") }
            SwitchLine {
                setting: "singleApp"; text: d.t("只显示从启动器选中的应用","只顯示從啟動器選取的應用程式","Focus on one app from the launcher")
                caption: d.t("唤回一个窗口后，收起其他应用。保留需要处理的对话框。","喚回視窗後，隱藏其他應用程式。保留待處理的對話框。","After you show a window, other apps hide unless they have a pending dialog.")
            }
            SwitchLine { setting: "badge"; text: d.t("显示远程 Dock 角标","顯示遠端 Dock 角標","Show a remote badge in the Dock") }
            ChoiceLine {
                visible: prefs.values.badge; setting: "badgeStyle"; label: prefs.ui.t("角标","角標","Badge")
                items: [["arrow","↗"],["platform","Win"],["zephpane","Z"]]
            }
            SwitchLine {
                setting: "quitRemote"; text: d.t("⌘Q 同时请求退出 Windows 应用","⌘Q 同時要求結束 Windows 應用程式","Ask the Windows app to quit on ⌘Q")
                caption: d.t("默认只退出本地代理。远端退出保留保存提示。","預設只結束本機代理。遠端結束時保留儲存提示。","By default only the Mac proxy quits. Windows keeps its save prompts.")
            }
        }
        Box {
            d: prefs.ui; visible: prefs.tab === "keyboard"
            PanelTitle { d: prefs.ui; glyph: "keyboard"; text: d.t("全局快捷键","全域快速鍵","Global shortcut") }
            ChoiceLine {
                setting: "hotkeyTarget"; label: prefs.ui.t("全局快捷键打开","全域快速鍵開啟","Global shortcut opens")
                items: [["palette",prefs.ui.t("命令面板","命令面板","Command palette")],
                        ["start",prefs.ui.t("Windows 开始菜单","Windows 開始功能表","Windows Start menu")]]
            }
            ChoiceLine {
                setting: "hotkey"; label: prefs.ui.t("快捷键","快速鍵","Shortcut")
                items: [["off",prefs.ui.t("关闭","關閉","Off")],["optSpace","⌥ Space"],["ctrlOptSpace","⌃⌥ Space"],["ctrlOptK","⌃⌥ K"],["cmdShiftK","⇧⌘ K"]]
            }
            ZText {
                d: prefs.ui; Layout.fillWidth: true; wrap: true; color: d.quiet
                visible: prefs.values.hotkeyTarget === "start"
                text: d.t("从任意 Mac 应用打开开始菜单，再按一次收起。仅在融合模式下且允许启动应用时生效。",
                          "從任何 Mac 應用程式開啟開始功能表，再按一次收起。僅在融合模式允許啟動應用程式時生效。",
                          "Open Windows Start from any Mac app. Press again to dismiss. Requires Fusion and permission to launch apps.")
            }
            ZText {
                d: prefs.ui; Layout.fillWidth: true; wrap: true; color: d.warning
                visible: prefs.values.hotkey !== "off" && !prefs.ui.shell.hotkeyReady
                text: prefs.ui.shell.anotherViewer
                      ? d.t("请先退出另一个 Zephpane，再切回这里重试。","請先結束另一個 Zephpane，再切回此處重試。","Quit the other copy of Zephpane, then switch back to retry.")
                      : d.t("该组合已被占用或无法注册，请更换。","此組合已被使用或無法註冊，請更換。","Shortcut unavailable. Choose another combination.")
            }
        }
        Box {
            visible: prefs.tab === "keyboard"
            d: prefs.ui
            PanelTitle { d: prefs.ui; glyph: "keyboard"; text: d.t("键鼠与输入法","鍵盤、滑鼠與輸入法","Keyboard, mouse & input") }
            ChoiceLine {
                setting: "desktopIme"; label: prefs.ui.t("整屏输入法","桌面輸入法","Desktop input method")
                items: [["windows","Windows"],["mac","macOS"]]
            }
            ZText {
                d: prefs.ui; Layout.fillWidth: true; muted: true; px: 12; wrap: true
                text: d.t("融合使用 macOS 输入法。捏合控制 Windows 应用，按住 ⌥ 捏合只在 Mac 上围绕指针缩放。",
                          "融合使用 macOS 輸入法。捏合控制 Windows 應用程式，按住 ⌥ 捏合只在 Mac 上以游標為中心縮放。",
                          "Fusion uses the Mac input method. Pinch to zoom in Windows, or hold ⌥ and pinch to zoom around the pointer on your Mac only.")
            }
            ZText {
                d: prefs.ui; Layout.fillWidth: true; muted: true; px: 12; wrap: true
                text: d.t("整屏的「键盘」菜单可临时切换输入法、直通按键或发送 Alt + Tab。按 ⌃⌥Esc 释放按键，再点击远端继续输入。","桌面的「鍵盤」選單可暫時切換輸入法、直通按鍵或傳送 Alt + Tab。按 ⌃⌥Esc 釋放按鍵，再點選遠端繼續輸入。","The desktop Keyboard menu can switch input methods, pass through keys, or send Alt + Tab. Press ⌃⌥Esc to release keys, then click the desktop to type again.")
            }
            SwitchLine { setting: "rawKeys"; text: d.t("原样发送普通按键","原樣傳送一般按鍵","Send raw keystrokes") }
            SwitchLine { setting: "momentum"; text: d.t("惯性滚动","慣性捲動","Inertial scrolling") }
            SwitchLine { setting: "smooth"; text: d.t("平滑滚动","平滑捲動","Smooth scrolling") }
            SwitchLine { setting: "invertWheel"; text: d.t("反转滚动方向","反轉捲動方向","Reverse scrolling direction") }
        }
        Box {
            d: prefs.ui; visible: prefs.tab === "keyboard"
            KeyBindings {
                objectName: "globalKeys"; d: prefs.ui; values: prefs.values
                onEdit: (key, value) => prefs.update(key,value)
            }
        }
        AppearancePane {
            d: prefs.ui; visible: prefs.tab === "appearance"
        }
        Box {
            d: prefs.ui; visible: prefs.tab === "permissions"
            PanelTitle { d: prefs.ui; glyph: "shield"; text: d.t("保存配对与重连","儲存配對與重連","Pairing & reconnection") }
            SwitchLine {
                setting: "rememberDevices"; text: d.t("保存最近连接的设备","儲存最近連線的裝置","Remember recent devices")
                caption: d.t("开启后，自己的电脑下次可以直接连接。临时协助不会保存。",
                             "開啟後，自己的電腦下次可以直接連線。臨時協助不會儲存。",
                             "Reconnect to your own PCs. Temporary assistance is never saved.")
            }
            SwitchLine {
                setting: "lanKey"; objectName: "rememberPairings"
                enabled: !!prefs.values.rememberDevices && !prefs.ui.session.busy
                text: d.t("在这台 Mac 上记住配对","在這部 Mac 上記住配對","Remember pairings on this Mac")
                caption: !prefs.values.rememberDevices
                    ? d.t("先打开「保存最近连接的设备」。","請先開啟「儲存最近連線的裝置」。","Turn on “Remember recent devices” first.")
                    : d.t("使用钥匙串中的身份连接局域网设备。关闭后不再使用该身份。要撤销已授予的权限，请在 Windows 的「权限管理」中操作。",
                          "使用鑰匙圈中的身分連線到區域網路裝置。關閉後不再使用該身分。若要撤銷已授予的權限，請在 Windows 的裝置頁操作。",
                          "Use your Keychain identity for nearby PCs. Turning this off stops using that identity. Revoke saved access in Devices on Windows.")
            }
        }
        Box {
            d: prefs.ui; visible: prefs.tab === "access"
            PanelTitle { d: prefs.ui; glyph: "link"; text: d.t("连接恢复","連線恢復","Recovery") }
            SwitchLine {
                setting: "recoverPersonal"
                enabled: !!prefs.values.rememberDevices
                text: d.t("断网后自动重连我的设备","斷網後自動重連我的裝置","Reconnect my devices after an outage")
                caption: d.t("短时重试并恢复原来的视图。主动断开后不会重连。","短暫重試並恢復原來的檢視。手動中斷後不會重連。","Retry briefly and restore the last view. Never reconnect after a manual disconnect.")
            }
            SwitchLine {
                setting: "recoverLink"
                enabled: !!prefs.values.rememberDevices
                text: d.t("其他已配对设备重试一次","其他已配對裝置重試一次","Retry once for other paired devices")
                caption: d.t("不包括临时协助。重连后点一下要操作的窗口。","不包含臨時協助。重連後點一下要操作的視窗。","Excludes temporary assistance. Click the window again after reconnecting.")
            }
        }
        Box {
            d: prefs.ui; visible: prefs.tab === "advanced"
            PanelTitle { d: prefs.ui; text: d.t("维护与诊断","維護與診斷","Maintenance"); glyph: "pulse" }
            RowLayout {
                ZButton {
                    d: prefs.ui; glyph: "pulse"; text: d.t("连接体检","連線檢查","Connection check")
                    onClicked: prefs.page(7)
                }
                ZButton {
                    d: prefs.ui; glyph: "time"; text: d.t("最近连接记录","最近連線紀錄","Recent sessions")
                    onClicked: prefs.diagnostics(2)
                }
            }
        }
        Box {
            d: prefs.ui; visible: prefs.tab === "advanced"
            RowLayout {
                Layout.fillWidth: true
                Image {
                    source: "marks/Ribbon.svg"
                    sourceSize.width: 84; sourceSize.height: 84
                    Layout.preferredWidth: 42; Layout.preferredHeight: 42
                }
                ColumnLayout {
                    Layout.fillWidth: true; spacing: 3
                    ZText { d: prefs.ui; text: "Zephpane"; strong: true; px: 15 }
                    ZText { d: prefs.ui; text: d.shell.build; muted: true; px: 12 }
                }
                ZButton {
                    d: prefs.ui; small: true; glyph: "refresh"; objectName: "checkUpdates"
                    text: d.updatesLabel(prefs.ui.session.updates.state)
                    onClicked: prefs.ui.session.updates.show()
                }
                ZButton {
                    d: prefs.ui; glyph: "copy"; small: true
                    text: d.t("复制版本号","複製版本號","Copy version")
                    onClicked: { d.shell.copyText(d.shell.build); copied.restart() }
                }
                Timer { id: copied; interval: 1500 }
                ZText {
                    d: prefs.ui; visible: copied.running; color: d.success
                    text: d.t("已复制","已複製","Copied")
                }
            }
        }
    }
}
