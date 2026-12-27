pragma ComponentBehavior: Bound
import QtQuick

QtObject {
    function transferEta(job): string {
        if (!job.payload || job.paused || job.waiting || !(job.bytesPerSecond > 0) ||
            !(job.total > job.bytes)) return ""
        const seconds = Math.ceil((job.total - job.bytes) / job.bytesPerSecond)
        if (seconds <= 2 || !isFinite(seconds)) return ""
        if (seconds >= 3600)
            return t("约 %1 小时","約 %1 小時","~%1 h").arg(Math.ceil(seconds / 360) / 10)
        return seconds >= 60
            ? t("约 %1 分钟","約 %1 分鐘","~%1 min").arg(Math.ceil(seconds / 60))
            : t("约 %1 秒","約 %1 秒","~%1 s").arg(seconds)
    }
    function fileSize(n: real): string {
        let i = 0
        while (n >= 1024 && i < 4) { n /= 1024; ++i }
        return n.toFixed(i ? 1 : 0) + " " + ["B","KiB","MiB","GiB","TiB"][i]
    }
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
    readonly property color canvas: dark ? "#141922" : "#f7f9fc"
    readonly property color panel: dark ? "#202734" : "#ffffff"
    readonly property color sidebar: dark ? "#191f2a" : "#eef3fa"
    readonly property color ink: dark ? "#edf3ff" : "#192638"
    readonly property color quiet: contrast ? ink : dark ? "#b3c0d3" : "#53657c"
    readonly property color dim: contrast ? ink : dark ? "#9cabbe" : "#687990"
    readonly property color line: contrast ? quiet : dark ? "#364152" : "#dee5ee"
    readonly property color hairline: contrast ? line : dark ? "#2e394a" : "#e8edf3"
    readonly property color faint: dark ? "#29313f" : "#f2f5f9"
    readonly property color rail: dark ? "#191f2a" : "#e9eef5"
    // Keep the stored blue swatch compatible with both existing clients.
    readonly property bool defaultBlue: !pref.useSystemAccent && (!pref.accent || pref.accent === "#1465e5")
    readonly property color focus: pref.useSystemAccent ? palette.highlight : defaultBlue ? "#0969e8" : pref.accent
    readonly property color accent: defaultBlue ? (dark ? "#8cc1ff" : "#095ed1")
                                         : dark ? Qt.tint(focus, Qt.rgba(1, 1, 1, .42)) : focus
    readonly property color active: defaultBlue ? (dark ? "#1f3b60" : "#dceaff")
                                         : Qt.tint(panel, Qt.rgba(focus.r, focus.g, focus.b, dark ? .25 : .14))
    readonly property color tint: Qt.tint(panel, Qt.rgba(focus.r, focus.g, focus.b, dark ? .2 : .08))
    readonly property color hoverColor: dark ? "#303e51" : "#e6ecf4"
    readonly property color success: dark ? "#56ddb7" : "#118665"
    readonly property color danger: dark ? "#ff8684" : "#d14443"
    readonly property color warning: dark ? "#ffd38a" : "#ae6812"
    readonly property int cardRadius: 17
    readonly property int controlRadius: 9
    readonly property int dialogRadius: 21
    readonly property int menuRadius: 14
    readonly property int titleSize: 25
    readonly property int headingSize: 17
    readonly property int bodySize: 14
    readonly property int labelSize: 13
    function gutter(width: real): int {
        return Math.max(Math.round((width - 1072) / 2), Math.min(48, Math.max(22, Math.round(width * 0.042))))
    }
    signal unavailable(string feature)
    readonly property color lead: dark ? "#254565" : "#e3f0ff"
    readonly property color end: dark ? "#1e343c" : "#e3f8f7"
    function t(c: string, tw: string, en: string): string { return lang === "en" ? en : lang === "zh-Hant" ? tw : c }
    function heartbeatTiming(stats: var): string {
        if (!stats || !(stats.maxProbeGapMs >= 1000)) return ""
        let parts = []
        if (stats.maxProbeAtMs >= 0)
            parts.push(t("连接后 %1 秒","連線後 %1 秒","%1 s after connecting")
                .arg((stats.maxProbeAtMs / 1000).toFixed(1)))
        if (stats.probePacketsInGap !== undefined) {
            parts.push(stats.probePacketsInGap ?
                t("间隔中数据通道仍有收包","間隔中資料通道仍有收包","Data channel packets arrived during the gap") :
                t("间隔中未见数据通道收包","間隔中未見資料通道收包","No data channel packets observed in the gap"))
            if (stats.probeFramesInGap)
                parts.push(t("仍有画面解码完成","仍有畫面解碼完成","Frames still decoded"))
        }
        if (stats.probeBunched > 0)
            parts.push(t("随后 100 ms 又收到 %1 次心跳","隨後 100 ms 又收到 %1 次心跳",
                         "%1 more heartbeats in the next 100 ms").arg(stats.probeBunched))
        return parts.join("  ·  ")
    }
    function probeWork(stats: var): string {
        if (!stats || !(stats.probeHostMs > 0)) return ""
        let name
        switch (stats.probeHostStep) {
        case "wait": name = t("等待调度","等候排程","Scheduling"); break
        case "local-messages": name = t("本机消息","本機訊息","Local messages"); break
        case "message-queue": name = t("系统消息分发","系統訊息分派","System message dispatch"); break
        case "local-paint": name = t("本机窗口绘制","本機視窗繪製","Local window painting"); break
        case "local-panel": name = t("共享浮窗布局","分享浮窗配置","Sharing panel layout"); break
        case "access": name = t("会话检查","工作階段檢查","Session checks"); break
        case "app-list": name = t("应用列表","應用程式清單","App list"); break
        case "catalog": name = t("枚举窗口和显示器","列舉視窗與顯示器","Window and display discovery"); break
        case "remap": name = t("更新窗口布局","更新視窗配置","Window layout"); break
        case "planning": name = t("分配视频流","分配視訊串流","Video stream allocation"); break
        case "publish": name = t("发布窗口","發佈視窗","Publishing windows"); break
        case "transport": name = t("处理传输事件","處理傳輸事件","Transport events"); break
        case "control": case "before-refresh": name = t("处理控制消息","處理控制訊息","Control processing"); break
        case "before-video": case "poll": name = t("会话任务","工作階段工作","Session tasks"); break
        case "readback": case "capture": name = t("画面采集","畫面擷取","Capture"); break
        case "submit": case "frame": name = t("提交画面","送出畫面","Frame submission"); break
        case "stats": name = t("画面统计","畫面統計","Video statistics"); break
        case "detail": name = t("静帧更新","靜態畫面更新","Still image update"); break
        case "sender": name = t("配置视频流","設定視訊串流","Sender settings"); break
        case "sample": name = t("读取视频统计","讀取視訊統計","Sampling video statistics"); break
        case "report": name = t("发送画面统计","傳送畫面統計","Sending video statistics"); break
        default: return ""
        }
        return name + "  " + stats.probeHostMs + " ms"
    }
    function firewallResult(result, fallback: string): string {
        return result === true ? "TCP + UDP · Private + Public"
            : result === false ? t("当前程序的规则不全或未启用","目前程式規則不完整或未啟用","Missing or disabled rules") : fallback
    }
    function serviceResult(result, fallback: string): string {
        return result === 2 ? t("运行中","執行中","Running") : result === 1 ? t("已停止","已停止","Stopped")
            : result === 0 ? t("未安装服务","未安裝服務","Not installed") : fallback
    }
    function viewAction(view: string): string {
        if (view === "desktop") return t("整屏","整個桌面","Desktop")
        if (view === "hd") return t("高清融合","高畫質融合","HD Fusion")
        return t("融合","融合","Fusion")
    }
    function connectionViews(source: var): var {
        const saved = source && source.savedViews
        return saved && saved.length ? saved : ["standard", "desktop", "hd"]
    }
    function viewChoices(available: var): var {
        return Array.from(available).map(mode => [mode, mode === "standard"
            ? t("标准融合","標準融合","Fusion") : viewAction(mode)])
    }
    function updatesLabel(info): string {
        if (info.phase === "downloading") return t("查看下载进度","查看下載進度","Download progress")
        if (info.phase === "ready") return t("查看安装包","查看安裝包","View download")
        if (info.phase !== "available") return t("检查更新","檢查更新","Check for updates")
        return info.order > 0 ? t("发现新版本","發現新版本","Update available")
                              : t("服务版本不同","服務版本不同","Different release")
    }
    function selectedCard(cards, id, previous) {
        if (!id) return null
        const exact = cards.find(row => row.id === id)
        if (exact) return exact
        if (previous?.id !== id || !previous.selection) return null
        const matches = cards.filter(row => row.selection === previous.selection)
        return matches.length === 1 ? matches[0] : null
    }
    function initialView(available: var, choice: string, device: var, personal: bool): string {
        // Older versions saved a UI-only choice in connection-views.ini.
        // A later explicit selection in either UI takes precedence.
        const mode = device.defaultView || choice || (device.view === "desktop" || (personal && device.view === "hd")
                                 ? device.view : "standard")
        return available.indexOf(mode) >= 0 ? mode : available[0]
    }
    function trustLabel(until: real): string {
        if (until === -1) return t("长期信任","長期信任","Trusted until revoked")
        if (!(until > 0)) return t("信任已过期","信任已到期","Trust expired")
        return t("信任至 %1","信任至 %1","Trusted until %1")
            .arg(Qt.formatDateTime(new Date(until * 1000), "yyyy/MM/dd hh:mm"))
    }
    readonly property int personalRights: 130575 // zeph::personalRights, excluding Agent grants
    function savedExtras(rights: int): string {
        const list = []
        if (rights & 32768) list.push(t("声音","聲音","Audio"))
        if (rights & 512) list.push(t("剪贴板文字","剪貼簿文字","Clipboard text"))
        if (rights & 1024) list.push(t("剪贴板图片","剪貼簿圖片","Clipboard images"))
        if (rights & 2048) list.push(t("剪贴板文件","剪貼簿檔案","Clipboard files"))
        if (rights & 4096) list.push(t("读取交换目录","讀取交換目錄","Read Exchange"))
        if (rights & 8192) list.push(t("新建交换文件","新增交換檔案","Add to Exchange"))
        if (rights & 16384) list.push(t("端口转发","連接埠轉送","Port forwarding"))
        return list.join("  ·  ")
    }
    function allowed(bits: int): bool { return !hostSide && session.connected && (session.grants & bits) === bits }
    function finderCopyFailure(info): string {
        if (info.copyLimit)
            return t("这批文件超过快速复制限制。请到「文件」分批传输。",
                     "這批檔案超過快速複製限制。請到「檔案」分批傳輸。",
                     "This selection exceeds the copy limit. Transfer it in smaller groups in Files.")
        if (info.copyBusy)
            return t("正在传其他文件，请等传输结束再复制。","正在傳輸其他檔案，請等傳輸結束再複製。",
                     "Wait for the current transfer to finish, then copy again.")
        return t("本次文件复制失败，请重新复制后再粘贴。","這次檔案複製失敗，請重新複製後再貼上。","Files weren’t copied. Copy them again before pasting.")
    }
    // Encoded dimensions come from the last outbound video sample. A held
    // original or paused capture can outlive that sample.
    function streamSize(row) {
        const source = row.sourceW > 0 && row.sourceH > 0 ? row.sourceW + " × " + row.sourceH : ""
        const sent = row.interest && !row.fixed && row.width > 0 && row.height > 0
            ? row.width + " × " + row.height : ""
        if (!sent)
            return {label: t("源尺寸","來源尺寸","Source dimensions"), value: source || "—"}
        if (!source)
            return {label: t("发送尺寸","傳送尺寸","Sent dimensions"), value: sent}
        if (source === sent)
            return {label: t("源与发送尺寸","來源與傳送尺寸","Source and sent dimensions"), value: sent}
        return {label: t("源尺寸 → 发送尺寸","來源尺寸 → 傳送尺寸","Source → sent"),
                value: source + " → " + sent}
    }
    function streamActivity(kind): string {
        switch (kind) {
        case 1: return t("静态阅读","靜態閱讀","Reading")
        case 2: return t("交互","互動","Interaction")
        case 3: return t("连续画面","連續畫面","Motion")
        case 4: return t("排队节流","佇列節流","Queue backoff")
        case 5: return t("电池供电","電池供電","Battery")
        case 6: return t("低数据模式","低數據模式","Low Data Mode")
        default: return t("手动画质","手動畫質","Manual quality")
        }
    }
    function windowVideo(entry, rows): string {
        if (!entry?.open || !entry.videoTrack || entry.restricted || entry.owner) return ""
        // Window IDs can be reused during a stream replacement. Never report
        // a sibling, old track or aggregate rate as this window's result.
        const row = rows.find(x => x.source === entry.id && x.track === entry.videoTrack)
        if (!row) return ""
        if (!row.interest) return t("已暂停采集","已暫停擷取","Capture paused")
        const parts = []
        if (row.pictureCodec || row.codec) parts.push(row.pictureCodec || row.codec)
        if (row.fixed) parts.push(t("已补原图","已補原圖","Source pixels"))
        else if (row.yielding) parts.push(t("后台节流","背景節流","Background throttling"))
        else if (row.activityKind !== undefined) parts.push(streamActivity(row.activityKind))
        if (row.streamCeiling > 0)
            parts.push(t("发送上限 %1 fps","傳送上限 %1 fps","Send limit %1 fps").arg(row.streamCeiling))
        if (!row.fixed && row.shownRate > 0)
            parts.push(t("显示 %1 fps","顯示 %1 fps","Showing %1 fps").arg(row.shownRate < 1 ? "<1" : Math.round(row.shownRate)))
        const limit = streamLimit(row)
        if (limit) parts.push(limit)
        return parts.join("  ·  ")
    }
    function streamLimit(row): string {
        if (row.interest && !row.fixed) {
            if (row.limited === "bandwidth") return t("带宽受限","頻寬受限","Limited by bandwidth")
            if (row.limited === "cpu") return t("处理器受限","處理器受限","Limited by CPU")
        }
        return ""
    }
    // The account used to find the PC doesn't tell us which network won ICE.
    function connectionPath(kind: string): string {
        if (!kind || kind === "unknown" || !kind.includes("/")) return ""
        const candidates = kind.split("/")[0].split("+")
        if (candidates.includes("relay")) return t("中继连接","中繼連線","Relayed")
        if (candidates.every(c => c === "host") && session.localNetwork)
            return t("局域网直连","區域網路直連","Local network")
        return t("直接连接","直接連線","Direct")
    }
    function startBreakdown(row): string {
        const parts = []
        if (row.accountRetry) parts.push(t("改用账号线路","改用帳號連線","Switched to account"))
        else if (row.lanReturn) parts.push(t("恢复时选用局域网","恢復時選用區域網路","Resumed over LAN"))
        else if (row.resumed) parts.push(t("重新连接","重新連線","Reconnect"))
        if (row.priorMs) parts.push(t("等待与重试 ","等候與重試 ","Wait and retry ") + row.priorMs + " ms")
        if (typeof row.grantMs === "number") {
            parts.push(t("建立连接与授权 ","建立連線與授權 ","Connect and authorize ") + row.grantMs + " ms")
            parts.push(t("授权后至首帧 ","授權後至首幀 ","From grant to first frame ") + row.renderMs + " ms")
        }
        return parts.join("  ·  ")
    }
    function routeSummary(kind: string): string {
        if (!kind || kind === "unknown") return t("连接路径待确认","連線路徑待確認","Checking connection path")
        const [candidates, transport] = kind.split("/")
        if (!transport) return t("连接路径待确认","連線路徑待確認","Checking connection path")
        const via = candidates.split("+").includes("relay") ? t("中继","中繼","Relay") : t("直连","直連","Direct")
        return via + "  ·  " + transport.toUpperCase()
    }
    function controlSummary(stats): string {
        if (stats.waitingForReply) return t("正在等待控制回复","正在等候控制回覆","Waiting for a control reply")
        const measured = stats.controlMs >= 0
        const rtt = measured ? stats.controlMs + " ms" : "—"
        const rate = stats.mbps >= 0 ? stats.mbps.toFixed(2) + " Mbps" : "—"
        return t("控制往返 ","控制往返 ","Control RTT  ") + rtt + "     " + rate
    }
    readonly property string windowsFolder: (hostSide ? session.local.folderSelected : session.transfers.state.selectedFolder) ? t("本次共享目录","本次共享目錄","Shared folder") : "Exchange"
    function windowsPath(path: string): string {
        if (!path) return windowsFolder
        const parts = path.split("/")
        if (hostSide || !session.transfers.state.locations?.includes(parts[0])) return windowsFolder + "/" + path
        const location = parts.shift()
        if (location === "@home")
            return [t("用户目录","使用者目錄","Home")].concat(parts).join("/")
        return location.slice(-1) + ":/" + parts.join("/")
    }
    readonly property string comingSoon: t("正在开发中","開發中","In development")
    // Stable IDs are also used by native menu actions and persisted links.
    // The command palette and the visible tabs use the same labels and
    // destinations. IDs stay stable across language and layout changes.
    readonly property var settingsTabs: [
        ["general", t("常用","常用","General"), "general changyong 常用 画质 畫質 性能 编码 編碼 帧率 quality codec fps"],
        ["account", t("账号","帳號","Account"), "account zhanghao 账号 帳號 denglu server 自建服务 自建服務 公钥 公鑰 登录 登入 login"],
        ["access", t("接入设置","接入設定","Access"), "access jieru beikong 本机被控 本機被控 接入 防火墙 防火牆 service firewall host"],
        ["permissions", t("权限管理","權限管理","Permissions"), "permissions 权限管理 權限管理 quanxian shouxinren 受信任 信任 trust grants"],
        ["display", t("显示","顯示","Display"), "display 显示 顯示 xianshi 虚拟屏 虛擬螢幕 缩放 縮放 状态条 狀態列 hd fusion resolution zoom"],
        ["keyboard", t("键鼠与快捷键","鍵盤與快速鍵","Input & shortcuts"), "input shortcuts 快捷键 快速鍵 jianpan kuaijiejian shurufa 键盘 鼠标 滑鼠 输入法 輸入法 keyboard mouse hotkey ime"],
        ["appearance", t("外观","外觀","Appearance"), "appearance 外观 外觀 waiguan yuyan zhuti 主题 主題 语言 語言 深色 浅色 淺色 theme dark light language"],
        ["advanced", t("高级","進階","Advanced"), "advanced 高级 進階 gaoji 关于 關於 更新 版本 about update version"]
    ]
    readonly property var fileTools: [
        [t("浏览","瀏覽","Browse"), "folder", "mulu 文件目录 檔案目錄 browse folder"],
        [t("传输队列","傳輸佇列","Transfers"), "transfer", "transfers 传输队列 傳輸佇列 chuanshu duilie 拖放 拖拽 下载 下載 queue drag drop download"],
        [t("剪贴板","剪貼簿","Clipboard"), "copy", "clipboard 剪贴板 剪貼簿 jiantieban 粘贴 貼上 paste"],
        [t("端口转发","連接埠轉送","Ports"), "link", "ports 端口转发 連接埠轉送 duankou tcp tunnel forwarding"],
        [t("声音","音訊","Sound"), "speaker", "sound 声音 音訊 shengyin yinpin 音频 静音 靜音 audio mute"],
        [t("目录同步","目錄同步","Sync"), "refresh", "sync 目录同步 目錄同步 tongbu 文件夹比较 資料夾比較 compare"],
        [t("文档","文件","Documents"), "doc", "documents 文档 wendang 备份 備份 写回 寫回 文档恢复 backup restore"]
    ]
    readonly property var primaryPages: [0, 1, 4, 2, 3, 6, 7]
    readonly property var pages: [
        {id: 0, icon: "devices", label: t("设备","裝置","Devices"), keys: "shebei lianjie connect network 配对网络"},
        {id: 1, icon: "grid", label: t("应用","應用程式","Apps"), keys: "yingyong qidongqi windows launcher 窗口启动器"},
        {id: 2, icon: "agent", label: "AI Agent", keys: "mcp ax access shouquan agent pause 授权"},
        {id: 3, icon: "prefs", label: t("设置","設定","Settings"), keys: "shezhi pianhao yuyan 显示输入法键盘画质 about language appearance shortcuts"},
        {id: 4, icon: "folder", label: t("文件","檔案","Files"), keys: "chuanshu wenjian jian tie ban yinpin file clipboard sound audio port tcp 传输声音剪贴板"},
        {id: 5, icon: "shield", label: t("允许本机被控","允許控制本機","Allow access"), keys: "beikong host share 共享 被控"},
        {id: 6, icon: "assist", label: t("远程协助","遠端協助","Remote assistance"), keys: "xiezhu invitation help temporary 验证码 临时协助"},
        {id: 7, icon: "pulse", label: t("连接体检","連線檢查","Connection check"), keys: "tijian network diagnostics 环境检查 诊断"}
    ]
    readonly property string modeTitle: !hostSide && session.fusion ? t("返回整屏", "返回整個桌面", "Return to desktop")
                                                       : t("进入融合", "進入融合", "Enter Fusion")
    readonly property string previousHd: t("此设备没有保存高清融合权限。可直接使用标准融合，或单独申请高清融合。",
                                           "此裝置未儲存高畫質融合權限。可直接使用標準融合，或另行申請高畫質融合。",
                                           "HD access is not saved for this device. Connect in standard Fusion or request HD access.")
    readonly property string stopTitle: t("断开", "中斷連線", "Disconnect")
    readonly property string renewDataTitle: t("重连并核验权限","重新連線並核對權限","Reconnect and verify")
    readonly property string renewDataHint: t("切换安全桌面时，Windows 已停止数据共享。重连会短暂中断画面，并重新核验文件、剪贴板和声音权限。",
        "切換安全桌面時，Windows 已停止資料分享。重新連線會短暫中斷畫面，並重新核對檔案、剪貼簿和聲音權限。",
        "Windows stopped sharing data when it switched desktops. Reconnecting briefly interrupts video and rechecks file, clipboard and audio access.")
    readonly property string previewTitle: !hostSide && session.preview ? t("收起临时桌面", "收起臨時桌面", "Hide preview")
                                                           : t("临时桌面", "臨時桌面", "Desktop preview")
    readonly property string codes: hostSide || session.verifyingSaved ? "" : session.status.split("\n").slice(1).join("\n")
    readonly property string notice: hostSide ? "" : describe(session.status.split("\n")[0])
    readonly property string accountProgress: hostSide ? ""
        : session.accountCheck === "restore" ? t("正在恢复登录","正在恢復登入","Restoring sign-in")
        : session.accountCheck === "signin" ? t("正在登录","正在登入","Signing in") : ""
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
        case "正在恢复已验证的自建账号": return t(s,"正在恢復已驗證的自架帳號","Restoring your self-hosted account")
        case "正在验证自建服务": return t(s,"正在驗證自建服務","Verifying the self-hosted server")
        case "自建服务地址或签名校验失败": return t(s,"服務位址或簽章驗證失敗","Check the server URL and signing key.")
        case "登录或设备授权失败": return t(s,"登入或裝置授權失敗","Sign-in or device authorization failed.")
        case "无法连接自建服务": return t(s,"無法連接自建服務","Could not reach the self-hosted server.")
        case "账号会话已结束或授权失效": return t(s,"帳號工作階段已結束或授權失效","Session ended or access expired.")
        case "服务节点不可用或达到限额": return t(s,"服務節點無法使用或達到限額","Node unavailable or quota reached.")
        case "请校准两端和服务的时钟": return t(s,"請校準兩端和服務時鐘","Check the device and server clocks.")
        case "自建连接失败，请检查配置和权限": return t(s,"連線失敗，請檢查設定與權限","Check your server settings and permissions.")
        case "请求被拒绝。请核对设备状态和权限": return t(s,"要求被拒絕，請檢查裝置狀態與權限","Request denied. Check the device status and permissions.")
        case "已断开连接": return t(s,"已中斷連線","Disconnected")
        case "授权服务离线": return t(s,"授權服務離線","Authorization server offline.")
        case "请在另一台受信任设备核对本机公钥": return t(s,"在另一部受信任的裝置核對本機公鑰","Verify this key on a trusted device.")
        case "已登录，请选择在线设备": return t(s,"已登入，請選擇線上裝置","Signed in. Select an online device.")
        case "本次请求未获接受，当前账号仍已登录": return t(s,"本次要求未獲接受，目前帳號仍已登入","This request was not accepted. You’re still signed in.")
        case "正在等待主机接受": return t(s,"正在等候主機接受","Waiting for the host to accept.")
        case "account-closed": return t("账号会话已结束或授权失效","帳號工作階段已結束或授權失效","Session ended or access expired.")
        case "TURN unavailable": case "relay route not selected": return t("中继不可用，已停止连接","中繼無法使用，連線已停止","Relay unavailable. Connection stopped.")
        case "没有收到 Windows 的响应。请确认「允许本机被控」已开启，并检查两端网络。":
            return t(s,"未收到 Windows 的回應。請確認已開啟「允許控制本機」，並檢查兩端網路。","No reply from Windows. Check Allow remote access and the network on both computers.")
        case "connection timed out": return t("连接超时","連線逾時","Connection timed out.")
        case "正在验证已配对设备": return t(s,"正在驗證已配對裝置","Verifying your paired device")
        case "Windows 授权已撤销或过期，请重新配对": return t(s,"Windows 授權已撤銷或到期，請重新配對","Windows access was revoked or expired. Pair again to reconnect.")
        case "请在 Windows 选择添加 Mac，重新核对配对码": return t("请在 Windows 选择「添加 Mac」，再从附近设备配对。","請在 Windows 選擇「新增 Mac」，再從附近裝置配對。","Select Add a Mac on Windows and pair from Nearby.")
        case "没有可用的局域网地址。同一网络可重新查找，异地请用账号连接。":
            return t(s,"沒有可用的區域網路位址。在同一網路可重新搜尋，在外請用帳號連線。",
                     "No local address is available. Try searching again on the same network, or use your account when away.")
        case "正在连接 Windows": return t(s,"正在連線至 Windows","Connecting to Windows")
        case "正在请求 Windows 配对": return t(s,"正在要求 Windows 配對","Requesting pairing from Windows")
        case "输入 Windows 上的六位码，或在 Windows 点允许": return t(s,"輸入 Windows 上的六位碼，或在 Windows 點允許","Enter the six-digit code or choose Allow on Windows")
        case "正在验证配对码": return t(s,"正在驗證配對碼","Checking code")
        case "配对成功，正在连接": return t(s,"配對成功，正在連線","Paired. Connecting…")
        case "配对验证失败，请重新连接": return t(s,"配對驗證失敗，請重新連線","Pairing failed. Connect again.")
        case "请在 Windows 核对两组代码并允许连接": return t(s,"請在 Windows 核對兩組代碼並允許連線","Check both codes on Windows before you approve.")
        case "两组代码均与 Windows 一致后，在两端确认": return t(s,"兩組代碼皆與 Windows 一致後，在兩端確認","Verify both codes on Windows, then confirm on both devices.")
        case "设备密钥已更改，已停止连接。请当面重新配对。": return t(s,"裝置金鑰已變更，連線已停止。請當面重新配對。","Device key changed. Connection stopped. Pair again in person.")
        case "请先处理上一次钥匙串提示，再登录账号。": return t(s,"請先處理上次的鑰匙圈提示，再登入帳號。","Resolve the previous Keychain prompt before signing in.")
        case "登录等待超时。请处理 Mac 钥匙串提示后重试。": return t(s,"登入等候逾時。請處理 Mac 鑰匙圈提示後重試。","Sign-in timed out. Check your Mac’s Keychain prompt and try again.")
        case "正在打开本机钥匙串": return t(s,"正在開啟本機鑰匙圈","Opening Keychain")
        case "无法读取配对身份。请检查钥匙串，或在手动连接中选择「仅连接这一次」。": return t(s,"無法讀取配對身分。請檢查鑰匙圈，或在手動連線時選取「僅連線這一次」。","Check Keychain access or select “Connect just once” under Manual connection.")
        case "请先处理上一次钥匙串提示，再连接或选择「仅连接这一次」。": return t(s,"請先處理上次的鑰匙圈提示，再連線或選取「僅連線這一次」。","Respond to the previous Keychain prompt, then reconnect or choose “Connect just once”.")
        case "读取配对身份超时。请检查钥匙串提示后重试。": return t(s,"讀取配對身分逾時。請檢查鑰匙圈提示後再試一次。","Keychain timed out. Check for a permission prompt, then retry.")
        case "自建账号需要钥匙串中的设备密钥。请允许 Zephpane 读取后再登录。": return t(s,"自建帳號需要鑰匙圈中的裝置金鑰。請允許 Zephpane 讀取後再登入。","Signing in requires your device key. Allow Zephpane to read it from Keychain and try again.")
        case "附近设备搜索正被占用": return t("搜索端口已被占用。如果旧版 Zephpane 仍在运行，请在旧版按 ⌘Q 退出，再重新查找。也可手动连接。",
                                                    "搜尋連接埠使用中。若舊版 Zephpane 還在執行，請在舊版按 ⌘Q 結束後再搜尋。也可手動連線。",
                                                    "Discovery is in use. Quit any other copy of Zephpane with ⌘Q and scan again, or connect manually.")
        case "无法访问本地网络": return t("请检查 Mac「系统设置 → 隐私与安全性 → 本地网络」是否允许 Zephpane。",
                                                "請檢查 Mac「系統設定 → 隱私權與安全性 → 區域網路」是否允許 Zephpane。",
                                                "Check Zephpane in System Settings → Privacy & Security → Local Network.")
        case "无法发现附近设备，请手动输入地址": return t(s,"無法探索附近裝置，請手動輸入位址","Discovery unavailable. Enter the address manually.")
        case "未发现设备，请手动输入地址": return t("没有找到电脑。检查两端是否在同一网络，也可以手动输入地址。","找不到電腦。檢查兩端是否在同一網路，也可以手動輸入位址。","No PC found. Check that both devices are on the same network or enter an address.")
        case "配对已超时": case "device proof timed out": return t("配对已超时","配對逾時","Pairing timed out.")
        case "设备验证失败": case "无法初始化本机身份": case "device proof failed": case "device greeting failed": case "certificate changed": case "premature data":
            return t("设备验证失败。请核对版本和目标。","裝置驗證失敗。請核對版本與目標。","Device verification failed. Check the app version and target.")
        case "已在 Mac 暂停操作": return t(s,"已在 Mac 暫停操作","Input paused on this Mac.")
        case "Windows 已暂停远程操作": return t(s,"Windows 已暫停遠端操作","Windows has paused remote control.")
        case "Windows 本机正在操作": return t(s,"Windows 本機正在操作","Someone is using Windows locally.")
        case "Windows 已切换桌面，共享已暂停": return t(s,"Windows 已切換桌面，分享已暫停","Windows switched desktops. Sharing is paused.")
        case "Windows 正在等待本机确认或解锁。返回桌面后请重新连接": return t(s,"Windows 正在等候本機確認或解鎖。返回桌面後請重新連線。","Windows needs confirmation or unlocking. Reconnect after returning to the desktop.")
        case "Windows 普通桌面暂不可用。恢复后请重新连接": return t(s,"Windows 一般桌面暫時無法使用。恢復後請重新連線。","The regular Windows desktop is unavailable. Reconnect when it returns.")
        case "等待桌面恢复超时。请重新连接": return t(s,"等候桌面恢復逾時。請重新連線。","The desktop did not return in time. Reconnect to try again.")
        case "未能核对原设备和权限。请重新连接": return t(s,"無法核對原裝置及權限。請重新連線。","Could not verify the original device and permissions. Please reconnect.")
        case "正在重新核验设备与数据权限": return t(s,"正在重新核對裝置與資料權限","Verifying device and data permissions")
        case "Windows 已锁屏。请在 Windows 解锁后重新连接": return t(s,"Windows 已鎖定。請在 Windows 解鎖後重新連線。","Windows is locked. Unlock the PC before reconnecting.")
        case "正在重新核验原设备": return t(s,"正在重新核驗原裝置","Verifying the original device again.")
        case "桌面已恢复，正在重新核验设备": return t(s,"桌面已恢復，正在重新核驗裝置","The desktop is back. Verifying the device again.")
        case "网络连接中断，正在重新核验设备": return t(s,"網路中斷，正在重新核驗裝置","Connection lost. Verifying the device again.")
        case "正在等待网络恢复": return t(s,"正在等待網路恢復","Waiting for a network")
        case "局域网无响应，正在通过账号重新核验设备": return t(s,"區域網路無回應，正在透過帳號重新核對裝置","No LAN response. Checking the device through your account.")
        case "控制响应中断，正在重新核验设备": return t(s,"控制回應中斷，正在重新核驗裝置","Control stopped responding. Verifying the device again.")
        case "未能恢复原授权，请在设备页重新连接": return t(s,"無法恢復原授權，請在裝置頁重新連線","Couldn’t verify the previous permissions. Reconnect from Devices.")
        case "网络尚未恢复，联网后请重新连接": return t(s,"網路尚未恢復，連網後請重新連線","No network yet. Reconnect when you're back online.")
        case "等待设备上线超时，请检查 Windows 的接入状态": return t(s,"等待裝置上線逾時，請檢查 Windows 的接入狀態","The PC is still offline. Check access on Windows.")
        case "自动重连超时，请在设备页重新连接": return t(s,"自動重連逾時，請在裝置頁重新連線","Automatic reconnection timed out. Try again from Devices.")
        case "局域网设备未响应，请检查网络或设备状态": return t(s,"區域網路裝置未回應，請檢查網路或裝置狀態","The local PC didn’t respond. Check the connection and the PC.")
        case "等待期间连接中断。请重新连接": return t(s,"等候期間連線中斷。請重新連線。","The connection dropped while waiting. Please reconnect.")
        case "控制响应超时，已暂停远程操作": return t(s,"控制回應逾時，已暫停遠端操作","Control timed out. Remote input is paused.")
        case "网络已恢复，正在更新画面": return t(s,"網路已恢復，正在更新畫面","Connection restored. Updating the picture.")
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
        case "当前窗口没有键盘焦点，请点击目标窗口后再输入": return t(s,"目前視窗沒有鍵盤焦點，請點選目標視窗後再輸入","Click the target window before typing. It doesn’t have keyboard focus.")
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
        if (!hostSide && !session.connected && session.opening) {
            if (session.awaitingPairCode) return t("等待配对","等候配對","Pairing")
            if (session.checkCodes || session.needsHostApproval) return t("等待确认","等候確認","Pending")
            return t("连接中","連線中","Connecting")
        }
        if (!session.connected && accountProgress) return accountProgress
        if (!hostSide && !session.connected && session.selfHosted && session.account.state === "online")
            return t("账号在线","帳號上線","Signed in")
        if (!session.connected)
            return session.busy ? t("等待确认", "等候確認", "Pending") : t("未连接","未連線","Disconnected")
        if (session.transfersOnly) return t("仅传输","僅傳輸","Transfers only")
        if (session.desktopState === "locked") return t("Windows 已锁屏","Windows 已鎖定","Windows is locked")
        if (!hostSide && session.secureDesktop) return t("Windows 系统界面","Windows 系統介面","Windows system screen")
        if (session.desktopState) return t("共享已暂停","分享已暫停","Sharing paused")
        if (session.inBackground) return t("后台 Agent","背景 Agent","Background")
        if (session.linkPaused) return t("控制超时","控制逾時","Control timeout")
        if (!hostSide && session.inputHeld) return t("已暂停操作","已暫停操作","Input paused")
        if (session.paused) return session.manuallyPaused
            ? t("已暂停","已暫停","Paused") : t("本机优先","本機優先","Local priority")
        return session.fusion ? t("融合模式","融合模式","Fusion") : t("传统桌面","傳統桌面","Desktop")
    }
    function screen(m, i): string {
        if (!m) return ""
        const suffix = /DISPLAY([1-9][0-9]{0,4})$/i.exec(m.display || "")
        const number = m.displayNumber || (suffix ? suffix[1] : (i + 1))
        if (m.virtualOutput || m.virtualScreen) {
            const label = m.primary ? t("虚拟主屏","虛擬主螢幕","Virtual main display") : t("虚拟屏","虛擬螢幕","Virtual display")
            return label + " " + number + (m.adapter ? " · " + m.adapter : "")
        }
        if (m.primary) return t("主显示器","主要顯示器","Main display")
        return t("显示器 ","顯示器 ","Display ") + number
    }
    function screenStats(m, includeRates: bool): string {
        if (!m) return ""
        const parts = [m.width + " × " + m.height]
        if (m.refreshHz) parts.push(m.refreshHz + " Hz")
        if (m.dpi) parts.push(Math.round(m.dpi * 100 / 96) + "% (" + m.dpi + " DPI)")
        if (m.virtualOutput) {
            parts.push(m.hdrActive ? t("HDR 已开启","HDR 已開啟","HDR on")
                       : m.hdrSupported === true ? t("支持 HDR · 未开启","支援 HDR · 未開啟","HDR supported · off")
                       : m.hdrSupported === false ? t("不支持 HDR","不支援 HDR","No HDR")
                       : t("HDR 待确认","HDR 待確認","HDR unknown"))
        }
        let text = parts.join("  ·  ")
        if (includeRates && m.refreshRates?.length > 1)
            text += "\n" + t("此分辨率可用 ","此解析度可用 ","Available at this resolution  ") +
                    m.refreshRates.join(" / ") + " Hz"
        return text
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
