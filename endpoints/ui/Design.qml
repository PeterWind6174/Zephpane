pragma ComponentBehavior: Bound
import QtQuick

QtObject {
    id: d
    required property var session
    required property var shell
    readonly property var pref: session.preferences
    readonly property string lang: pref.language
    readonly property bool dark: pref.theme === "dark" || (pref.theme === "system" && Application.styleHints.colorScheme === Qt.Dark)
    readonly property bool contrast: shell.contrast || pref.contrast
    readonly property bool reduce: shell.reduceMotion || pref.reduceMotion
    readonly property bool opaque: shell.reduceTransparency || pref.opaque || contrast
    readonly property SystemPalette palette: SystemPalette {}
    readonly property color canvas: dark ? "#13161b" : "#f8f9fc"
    readonly property color panel: dark ? "#20242c" : "#ffffff"
    readonly property color sidebar: dark ? (opaque ? "#191e25" : "#ee191e25") : (opaque ? "#edf1f7" : "#eaedf1f7")
    readonly property color ink: dark ? "#f1f5fa" : "#192538"
    readonly property color quiet: contrast ? ink : dark ? "#adb9cb" : "#5d6d82"
    readonly property color dim: contrast ? quiet : dark ? "#95a3b8" : "#728198"
    readonly property color line: contrast ? quiet : dark ? "#3c424f" : "#dde4ee"
    readonly property color faint: dark ? "#2a303b" : "#f1f4f9"
    readonly property color focus: pref.useSystemAccent ? palette.highlight : pref.accent
    readonly property color accent: dark ? Qt.lighter(focus, 1.5) : focus
    readonly property color active: dark ? "#213757" : "#dbeaff"
    readonly property color success: dark ? "#55dfbf" : "#007968"
    readonly property color danger: dark ? "#ff9d9d" : "#b52537"
    readonly property color warning: dark ? "#ffcd7b" : "#975800"
    readonly property color lead: dark ? "#254565" : "#e3f0ff"
    readonly property color end: dark ? "#1e343c" : "#e3f8f7"
    function t(c: string, tw: string, en: string): string { return lang === "en" ? en : lang === "zh-Hant" ? tw : c }
    function allowed(bits: int): bool { return session.connected && (session.grants & bits) === bits }
    readonly property string modeTitle: session.fusion ? t("返回整屏", "返回整個桌面", "Return to desktop")
                                                       : t("进入融合", "進入融合", "Enter Fusion")
    readonly property string stopTitle: t("断开", "中斷連線", "Disconnect")
    readonly property string previewTitle: session.preview ? t("收起临时桌面", "收起臨時桌面", "Hide preview")
                                                           : t("临时桌面", "臨時桌面", "Desktop preview")
    readonly property string codes: session.status.split("\n").slice(1).join("\n")
    readonly property string notice: describe(session.status.split("\n")[0])
    function describe(s: string): string {
        switch (s) {
        case "传统桌面": case "融合视图": case "等待连接": case "已断开": return ""
        case "等待 Windows 主机连接": return t(s,"等候 Windows 主機連線","Waiting for the Windows host")
        case "正在连接 Windows": return t(s,"正在連線至 Windows","Connecting to Windows")
        case "请在 Windows 核对两组代码并允许连接": return t(s,"請在 Windows 核對兩組代碼並允許連線","Check both codes on Windows before you approve.")
        case "两组代码均与 Windows 一致后，在两端确认": return t(s,"兩組代碼皆與 Windows 一致後，在兩端確認","Verify both codes on Windows, then confirm on both devices.")
        case "设备密钥已更改，已停止连接。请当面重新配对。": return t(s,"裝置金鑰已變更，連線已停止。請當面重新配對。","Device key changed. Connection stopped. Pair again in person.")
        case "正在打开本机钥匙串": return t(s,"正在開啟本機鑰匙圈","Opening Keychain")
        case "无法读取配对密钥。请检查钥匙串或关闭持久身份。": return t(s,"無法讀取金鑰。請檢查鑰匙圈或關閉永久身分。","Check Keychain access or switch off persistent identity.")
        case "无法发现附近设备，请手动输入地址": return t(s,"無法探索附近裝置，請手動輸入位址","Discovery unavailable. Enter the address manually.")
        case "未发现设备，请手动输入地址": return t(s,"找不到裝置，請手動輸入位址","No device found. Enter the address manually.")
        case "配对已超时": case "device proof timed out": return t("配对已超时","配對逾時","Pairing timed out.")
        case "设备验证失败": case "无法初始化本机身份": case "device proof failed": case "device greeting failed": case "certificate changed": case "premature data":
            return t("设备验证失败。请核对版本和目标。","裝置驗證失敗。請核對版本與目標。","Device verification failed. Check the app version and target.")
        case "Windows 已暂停远程操作": return t(s,"Windows 已暫停遠端操作","Windows has paused remote control.")
        case "Windows 本机正在操作": return t(s,"Windows 本機正在操作","Someone is using Windows locally.")
        case "已交还操作，请重新点击目标": return t(s,"已交回操作權，請重新按一下目標","You have control again. Click your target to continue.")
        case "操作发送失败": return t(s,"操作傳送失敗","Could not send this action.")
        case "窗口激活未确认，请重新选择": return t(s,"視窗啟用未確認，請重新選取","Window activation failed. Select it again.")
        case "临时代理目录不可用": return t(s,"暫存代理目錄無法使用","Cannot access the temporary app directory.")
        case "无法创建本地窗口代理": return t(s,"無法建立本機視窗代理","Could not create the local window.")
        case "代理签名失败": return t(s,"代理簽署失敗","Could not sign the local app.")
        case "本地窗口代理已退出，可从列表重新打开": return t(s,"本機代理已結束，可從清單重新開啟","The local window closed. Open it again from Apps.")
        case "收起的应用需要处理弹窗，请唤回该应用": return t(s,"隱藏的應用程式有待處理的對話框，請重新開啟","A hidden app needs your attention. Reopen it from Apps.")
        case "请先处理 Windows 应用的弹窗，再收起这个应用": return t(s,"請先處理 Windows 對話框再隱藏應用程式","Dismiss the Windows dialog first.")
        case "Windows 尚未返回可用窗口": return t(s,"Windows 尚未傳回可用視窗","Waiting for a window from Windows.")
        case "窗口未移动或恢复未完成，请检查虚拟屏、应用兼容性和 Windows 本机提示":
            return t(s,"視窗移動或還原未完成，請檢查虛擬螢幕與 Windows 提示","Window move or restore incomplete. Check the virtual display and the Windows notice.")
        case "操作已暂停，请重新选择窗口或等待新画面": return t(s,"操作暫停，請重新選取視窗或等候新畫面","Paused. Select the window or wait for the next frame.")
        case "peer closed": return t("对方已断开连接","對方已中斷連線","The other device disconnected.")
        case "Enter a local IPv4 address and port": return t("请输入局域网 IPv4 地址和端口","請輸入區域網路 IPv4 位址與連接埠",s)
        case "missing DTLS fingerprint": case "invalid remote SDP": case "SDP delivery failed": case "invalid message size":
            return t("连接校验失败，请检查两端版本并重试","連線驗證失敗，請檢查兩端版本並重試","Connection check failed. Check both versions and try again.")
        default: return s
        }
    }
    function openAction(item): string {
        return item.open ? t("唤回","喚回","Show") : item.running ? t("新建","新增","New") : t("启动","啟動","Launch")
    }
    function state(): string {
        if (!session.connected)
            return session.busy ? t("等待确认", "等候確認", "Pending") : t("未连接","未連線","Disconnected")
        if (session.inBackground) return t("后台 Agent","背景 Agent","Background")
        if (session.paused) return t("本机优先","本機優先","Local priority")
        return session.fusion ? t("融合模式","融合模式","Fusion") : t("传统桌面","傳統桌面","Desktop")
    }
    function screen(m, i): string {
        if (!m) return ""
        if (m.primary) return t("主显示器","主要顯示器","Main display")
        if (m.virtualScreen) return t("虚拟显示器","虛擬顯示器","Virtual display")
        return t("显示器 ","顯示器 ","Display ") + (i + 1)
    }
    function match(needle: string, source: string): bool {
        const q = needle.toLowerCase().trim().replace(/\s/g, "")
        if (!q.length) return true
        const text = source.toLowerCase()
        if (text.indexOf(q) >= 0) return true
        let p = -1
        for (let i = 0; i < q.length; ++i) {
            let n = text.indexOf(q[i], p + 1)
            if (n < 0 || (p >= 0 && n - p > 5)) return false
            p = n
        }
        return true
    }
}
