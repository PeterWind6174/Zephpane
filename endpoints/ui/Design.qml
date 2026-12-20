pragma ComponentBehavior: Bound
import QtQuick

QtObject {
    id: d
    required property var session
    required property var shell
    property bool hostSide: false
    readonly property AppCatalog appCatalog: AppCatalog {
        session: d.hostSide ? null : d.session
    }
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
    readonly property color hoverColor: dark ? "#343e4e" : "#dfe6f1"
    readonly property color success: dark ? "#55dfbf" : "#007968"
    readonly property color danger: dark ? "#ff9d9d" : "#b52537"
    readonly property color warning: dark ? "#ffcd7b" : "#975800"
    readonly property color lead: dark ? "#254565" : "#e3f0ff"
    readonly property color end: dark ? "#1e343c" : "#e3f8f7"
    function t(c: string, tw: string, en: string): string { return lang === "en" ? en : lang === "zh-Hant" ? tw : c }
    function viewAction(view: string): string {
        if (view === "desktop") return t("整屏","整個桌面","Desktop")
        if (view === "hd") return t("高清融合","高畫質融合","HD Fusion")
        return t("融合","融合","Fusion")
    }
    function trustLabel(until: real): string {
        if (until === -1) return t("长期信任","長期信任","Trusted until revoked")
        if (!(until > 0)) return t("信任已过期","信任已到期","Trust expired")
        return t("信任至 %1","信任至 %1","Trusted until %1")
            .arg(Qt.formatDateTime(new Date(until * 1000), "yyyy/MM/dd hh:mm"))
    }
    function savedExtras(rights: int): string {
        const list = []
        if (rights & 32768) list.push(t("声音","聲音","Audio"))
        if (rights & 512) list.push(t("剪贴板文字","剪貼簿文字","Clipboard text"))
        if (rights & 1024) list.push(t("剪贴板图片","剪貼簿圖片","Clipboard images"))
        if (rights & 2048) list.push(t("剪贴板文件","剪貼簿檔案","Clipboard files"))
        if (rights & 4096) list.push(t("读取交换目录","讀取交換目錄","Read Exchange"))
        if (rights & 8192) list.push(t("新建交换文件","新增交換檔案","Add to Exchange"))
        return list.join("  ·  ")
    }
    function allowed(bits: int): bool { return !hostSide && session.connected && (session.grants & bits) === bits }
    function routeSummary(kind: string): string {
        if (!kind || kind === "unknown") return t("连接路径待确认","連線路徑待確認","Checking connection path")
        const [candidates, transport] = kind.split("/")
        if (!transport) return t("连接路径待确认","連線路徑待確認","Checking connection path")
        const via = candidates.split("+").includes("relay") ? t("中继","中繼","Relay") : t("直连","直連","Direct")
        return via + "  ·  " + transport.toUpperCase()
    }
    function controlSummary(stats, compact: bool): string {
        if (stats.waitingForReply) return t("正在等待控制回复","正在等候控制回覆","Waiting for a control reply")
        const measured = stats.controlMs >= 0
        if (compact && !measured) return ""
        const rtt = measured ? stats.controlMs + " ms" : "—"
        const rate = stats.mbps >= 0 ? stats.mbps.toFixed(2) + " Mbps" : "—"
        return (compact ? "RTT " : t("控制往返 ","控制往返 ","Control RTT  ")) + rtt +
            (compact ? "   ·    " : "     ") + rate
    }
    readonly property string windowsFolder: (hostSide ? session.local.folderSelected : session.transfers.state.selectedFolder) ? t("本次共享目录","本次共享目錄","Shared folder") : "Exchange"
    readonly property string comingSoon: t("正在开发中","開發中","In development")
    // Stable IDs are also used by native menu actions and persisted links.
    readonly property var primaryPages: [0, 1, 4, 2, 3]
    readonly property var pages: [
        {id: 0, icon: "devices", label: t("设备","裝置","Devices"), keys: "shebei lianjie connect network 配对网络"},
        {id: 1, icon: "grid", label: t("应用","應用程式","Apps"), keys: "yingyong qidongqi windows launcher 窗口启动器"},
        {id: 2, icon: "agent", label: "AI Agent", keys: "mcp ax access shouquan agent pause 授权"},
        {id: 3, icon: "prefs", label: t("设置","設定","Settings"), keys: "shezhi pianhao yuyan 显示输入法键盘画质 about language appearance shortcuts"},
        {id: 4, icon: "folder", label: t("文件","檔案","Files"), keys: "chuanshu wenjian jian tie ban yinpin file clipboard sound audio port tcp 传输声音剪贴板"},
        {id: 5, icon: "shield", label: t("允许本机被控","允許控制本機","Allow access"), keys: "beikong host share 共享 被控"}
    ]
    readonly property string modeTitle: !hostSide && session.fusion ? t("返回整屏", "返回整個桌面", "Return to desktop")
                                                       : t("进入融合", "進入融合", "Enter Fusion")
    readonly property string previousHd: t("上次使用高清融合。直接连接会打开标准融合，重新选择高清融合需 Windows 本次同意。",
                                           "上次使用高畫質融合。直接連線會開啟標準融合，重新選擇高畫質融合需 Windows 本次同意。",
                                           "Last used HD fusion. Quick connections use standard fusion. Select HD again to request Windows approval.")
    readonly property string stopTitle: t("断开", "中斷連線", "Disconnect")
    readonly property string previewTitle: !hostSide && session.preview ? t("收起临时桌面", "收起臨時桌面", "Hide preview")
                                                           : t("临时桌面", "臨時桌面", "Desktop preview")
    readonly property string codes: hostSide || session.verifyingSaved ? "" : session.status.split("\n").slice(1).join("\n")
    readonly property string notice: hostSide ? "" : describe(session.status.split("\n")[0])
    // The OS can decline foreground changes after a local interaction.
    // Offer only an already-authorized desktop. Never retry the old input.
    readonly property bool focusHelp: allowed(7) && session.fusion && !session.inBackground && !session.paused
        && (session.status === "窗口激活未确认，请重新选择" || session.status === "Windows 未将所选窗口切到前台"
            || session.status === "Windows 未切换到目标窗口，点击未发送")
    function focusAdvice(library: bool): string {
        if (!focusHelp) return notice
        if (session.preview)
            return t("请在已打开的临时桌面点一下目标窗口。","請在已開啟的臨時桌面點一下目標視窗。","Click the window in the open desktop preview.")
        return library
            ? t("Windows 暂未切换窗口。点「临时桌面」，再点要操作的窗口。","Windows 暫未切換視窗。點「臨時桌面」，再點要操作的視窗。","Windows did not switch focus. Open Desktop preview and click the window.")
            : t("Windows 暂未切换窗口。点「返回整屏」，再点要操作的窗口。","Windows 暫未切換視窗。點「返回整個桌面」，再點要操作的視窗。","Windows did not switch focus. Return to desktop and click the window.")
    }
    function describe(s: string): string {
        switch (s) {
        case "传统桌面": case "融合视图": case "等待连接": case "已断开": return ""
        case "等待 Windows 主机连接": return t(s,"等候 Windows 主機連線","Waiting for the Windows host")
        case "检查服务地址、公钥、账号和节点": return t(s,"檢查服務位址、公鑰、帳號與節點","Check the server address, signing key, account and node.")
        case "正在验证自建服务": return t(s,"正在驗證自建服務","Verifying the self-hosted server")
        case "自建服务地址或签名校验失败": return t(s,"服務位址或簽章驗證失敗","Check the server URL and signing key.")
        case "登录或设备授权失败": return t(s,"登入或裝置授權失敗","Sign-in or device authorization failed.")
        case "无法连接自建服务": return t(s,"無法連接自建服務","Could not reach the self-hosted server.")
        case "账号会话已结束或授权失效": return t(s,"帳號工作階段已結束或授權失效","Session ended or access expired.")
        case "服务节点不可用或达到限额": return t(s,"服務節點無法使用或達到限額","Node unavailable or quota reached.")
        case "请校准两端和服务的时钟": return t(s,"請校準兩端和服務時鐘","Check the device and server clocks.")
        case "自建连接失败，请检查配置和权限": return t(s,"連線失敗，請檢查設定與權限","Check your server settings and permissions.")
        case "请求被拒绝。请核对设备状态和权限": return t(s,"要求被拒絕，請檢查裝置狀態與權限","Request denied. Check the device status and permissions.")
        case "授权服务离线": return t(s,"授權服務離線","Authorization server offline.")
        case "请在另一台受信任设备核对本机公钥": return t(s,"在另一部受信任的裝置核對本機公鑰","Verify this key on a trusted device.")
        case "已登录，请选择在线设备": return t(s,"已登入，請選擇線上裝置","Signed in. Select an online device.")
        case "本次请求未获接受，当前账号仍已登录": return t(s,"本次要求未獲接受，目前帳號仍已登入","This request was not accepted. You’re still signed in.")
        case "正在等待主机接受": return t(s,"正在等候主機接受","Waiting for the host to accept.")
        case "account-closed": return t("账号会话已结束或授权失效","帳號工作階段已結束或授權失效","Session ended or access expired.")
        case "TURN unavailable": case "relay route not selected": return t("中继不可用，已停止连接","中繼無法使用，連線已停止","Relay unavailable. Connection stopped.")
        case "connection timed out": return t("连接超时","連線逾時","Connection timed out.")
        case "正在验证已配对设备": return t(s,"正在驗證已配對裝置","Verifying your paired device")
        case "Windows 授权已撤销或过期，请重新配对": return t(s,"Windows 授權已撤銷或到期，請重新配對","Windows access was revoked or expired. Pair again to reconnect.")
        case "请在 Windows 选择添加 Mac，重新核对配对码": return t(s,"請在 Windows 選擇新增 Mac，重新核對配對碼","Select Add Mac on Windows and verify both codes again.")
        case "未找到此设备。请在 Windows 开启待命或选择添加 Mac": return t(s,"找不到此裝置。請在 Windows 開啟待命或選擇新增 Mac","Device not found. Enable standby or select Add Mac on Windows.")
        case "正在连接 Windows": return t(s,"正在連線至 Windows","Connecting to Windows")
        case "正在请求 Windows 配对": return t(s,"正在要求 Windows 配對","Requesting pairing from Windows")
        case "输入 Windows 上的六位码，或在 Windows 点允许": return t(s,"輸入 Windows 上的六位碼，或在 Windows 點允許","Enter the six-digit code or choose Allow on Windows")
        case "正在验证配对码": return t(s,"正在驗證配對碼","Checking code")
        case "配对成功，正在连接": return t(s,"配對成功，正在連線","Paired. Connecting…")
        case "配对验证失败，请重新连接": return t(s,"配對驗證失敗，請重新連線","Pairing failed. Connect again.")
        case "请在 Windows 核对两组代码并允许连接": return t(s,"請在 Windows 核對兩組代碼並允許連線","Check both codes on Windows before you approve.")
        case "两组代码均与 Windows 一致后，在两端确认": return t(s,"兩組代碼皆與 Windows 一致後，在兩端確認","Verify both codes on Windows, then confirm on both devices.")
        case "设备密钥已更改，已停止连接。请当面重新配对。": return t(s,"裝置金鑰已變更，連線已停止。請當面重新配對。","Device key changed. Connection stopped. Pair again in person.")
        case "正在打开本机钥匙串": return t(s,"正在開啟本機鑰匙圈","Opening Keychain")
        case "无法读取配对密钥。请检查钥匙串，或关闭「在这台 Mac 上记住配对」后仅连接一次。": return t(s,"無法讀取配對金鑰。請檢查鑰匙圈，或關閉「在這部 Mac 上記住配對」後僅連線一次。","Check Keychain access or turn off “Remember pairings on this Mac” for a one-time connection.")
        case "自建账号需要钥匙串中的设备密钥。请允许 Zephpane 读取后再登录。": return t(s,"自建帳號需要鑰匙圈中的裝置金鑰。請允許 Zephpane 讀取後再登入。","Signing in requires your device key. Allow Zephpane to read it from Keychain and try again.")
        case "无法发现附近设备，请手动输入地址": return t(s,"無法探索附近裝置，請手動輸入位址","Discovery unavailable. Enter the address manually.")
        case "未发现设备，请手动输入地址": return t(s,"找不到裝置，請手動輸入位址","No device found. Enter the address manually.")
        case "配对已超时": case "device proof timed out": return t("配对已超时","配對逾時","Pairing timed out.")
        case "设备验证失败": case "无法初始化本机身份": case "device proof failed": case "device greeting failed": case "certificate changed": case "premature data":
            return t("设备验证失败。请核对版本和目标。","裝置驗證失敗。請核對版本與目標。","Device verification failed. Check the app version and target.")
        case "Windows 已暂停远程操作": return t(s,"Windows 已暫停遠端操作","Windows has paused remote control.")
        case "Windows 本机正在操作": return t(s,"Windows 本機正在操作","Someone is using Windows locally.")
        case "Windows 已切换桌面，共享已暂停": return t(s,"Windows 已切換桌面，分享已暫停","Windows switched desktops. Sharing is paused.")
        case "Windows 正在等待本机确认或解锁。返回桌面后请重新连接": return t(s,"Windows 正在等候本機確認或解鎖。返回桌面後請重新連線。","Windows needs confirmation or unlocking. Reconnect after returning to the desktop.")
        case "Windows 普通桌面暂不可用。恢复后请重新连接": return t(s,"Windows 一般桌面暫時無法使用。恢復後請重新連線。","The regular Windows desktop is unavailable. Reconnect when it returns.")
        case "等待桌面恢复超时。请重新连接": return t(s,"等候桌面恢復逾時。請重新連線。","The desktop did not return in time. Reconnect to try again.")
        case "未能核对原设备和权限。请重新连接": return t(s,"無法核對原裝置及權限。請重新連線。","Could not verify the original device and permissions. Please reconnect.")
        case "Windows 已锁屏。请在 Windows 解锁后重新连接": return t(s,"Windows 已鎖定。請在 Windows 解鎖後重新連線。","Windows is locked. Unlock the PC before reconnecting.")
        case "正在重新核验原设备": return t(s,"正在重新核驗原裝置","Verifying the original device again.")
        case "桌面已恢复，正在重新核验设备": return t(s,"桌面已恢復，正在重新核驗裝置","The desktop is back. Verifying the device again.")
        case "网络连接中断，正在重新核验设备": return t(s,"網路中斷，正在重新核驗裝置","Connection lost. Verifying the device again.")
        case "未能恢复原授权，请在设备页重新连接": return t(s,"無法恢復原授權，請在裝置頁重新連線","Couldn’t verify the previous permissions. Reconnect from Devices.")
        case "等待期间连接中断。请重新连接": return t(s,"等候期間連線中斷。請重新連線。","The connection dropped while waiting. Please reconnect.")
        case "网络延迟，已暂停远程操作": return t(s,"網路延遲，已暫停遠端操作","Remote input is paused while the connection recovers.")
        case "已交还操作，请重新点击目标": return t(s,"已交回操作權，請重新按一下目標","You have control again. Click your target to continue.")
        case "操作发送失败": return t(s,"操作傳送失敗","Could not send this action.")
        case "Windows 未将所选窗口切到前台": return t(s,"Windows 未將所選視窗切到前景","Windows couldn’t bring the selected window to the foreground.")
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
        case "本次操作未执行，请重新选择窗口或等待新画面": return t(s,"這次操作未執行，請重新選取視窗或等候新畫面","Action not applied. Select the window again or wait for the next frame.")
        case "请先处理这个窗口的 Windows 弹窗": return t(s,"請先處理這個視窗的 Windows 對話框","Respond to the Windows dialog first.")
        case "仅查看，目标窗口的 Windows 权限较高": return t(s,"僅檢視，目標視窗的 Windows 權限較高","View only. This window has higher Windows privileges.")
        case "Windows 未切换到所选窗口，请先在 Windows 处理前台提示": return t(s,"Windows 未切換到所選視窗，請先在 Windows 處理前景提示","Windows could not focus that window. Respond to the prompt in Windows first.")
        case "无法确认窗口权限，请先选择普通的 Windows 窗口": return t(s,"無法確認視窗權限，請先選擇一般的 Windows 視窗","Window permissions could not be verified. Select a regular Windows window.")
        case "Windows 未切换到目标窗口，点击未发送": return t(s,"Windows 未切換到目標視窗，未傳送點按","Windows could not focus the window. Click withheld.")
        case "组合点击未发送，请先在 Windows 确认目标窗口": return t(s,"未傳送組合點按，請先在 Windows 確認目標視窗","Modified click withheld. Check the target window in Windows.")
        case "Windows 窗口状态已变化，请等待画面更新": return t(s,"Windows 視窗狀態已變更，請等候畫面更新","The remote window changed. Wait for the next frame.")
        case "无法确认点击位置，请等待窗口更新": return t(s,"無法確認點按位置，請等候視窗更新","Could not verify the click target. Wait for the window to update.")
        case "Windows 窗口暂未响应，点击未发送": return t(s,"Windows 視窗暫未回應，未傳送點按","The Windows app did not respond. Click withheld.")
        case "鼠标下的窗口已变化，请重新选择": return t(s,"指標下的視窗已變更，請重新選取","The window under the pointer changed. Select it again.")
        case "Windows 指针无法到达该位置": return t(s,"Windows 指標無法移至此位置","The Windows pointer cannot reach that spot.")
        case "Windows 未确认鼠标操作，请先检查窗口状态": return t(s,"Windows 未確認滑鼠操作，請先檢查視窗狀態","Windows could not confirm the mouse action. Check the window first.")
        case "配对已结束，尚未开始共享": return t(s,"配對已結束，尚未開始共享","Pairing ended before sharing started.")
        case "Windows 端确认超时": return t(s,"Windows 端確認逾時","Confirmation timed out on Windows.")
        case "Windows 端已拒绝连接": return t(s,"Windows 端已拒絕連線","The connection was declined on Windows.")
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
        if (!hostSide && !session.connected && session.selfHosted && session.account.state === "online")
            return t("账号在线","帳號上線","Signed in")
        if (!session.connected)
            return session.busy ? t("等待确认", "等候確認", "Pending") : t("未连接","未連線","Disconnected")
        if (session.transfersOnly) return t("仅传输","僅傳輸","Transfers only")
        if (session.desktopState === "locked") return t("Windows 已锁屏","Windows 已鎖定","Windows is locked")
        if (session.desktopState) return t("共享已暂停","分享已暫停","Sharing paused")
        if (session.inBackground) return t("后台 Agent","背景 Agent","Background")
        if (session.linkPaused) return t("网络延迟","網路延遲","Slow connection")
        if (session.paused) return session.manuallyPaused
            ? t("已暂停","已暫停","Paused") : t("本机优先","本機優先","Local priority")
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
