pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

ZSheet {
    id: sheet
    objectName: "releaseSheet"
    readonly property var updater: d.session.updates
    readonly property var info: updater.state
    readonly property string phase: info.phase
    readonly property bool canRetryPeer: ["dismissed", "busy", "account", "network", "channel",
                                         "error", "unconfirmed"].includes(info.peerStep)
    readonly property bool canStage: info.canStage && !!info.available &&
                                     info.available !== info.peer && !info.checking && !info.error && info.afterPeer !== 0
    onCanStageChanged: { if (!canStage && confirm === "windows") confirm = "" }
    property string confirm: ""
    property string chosenRevision: ""
    readonly property string currentAction: [info.revision, info.available, info.previous, phase].join("/")
    onCurrentActionChanged: confirm = ""
    onConfirmChanged: chosenRevision = confirm ? info.revision : ""
    preferredWidth: 536
    title: d.t("软件更新", "軟體更新", "Software update")
    glyph: "refresh"
    onClosed: { confirm = ""; updater.dismiss() }
    Connections {
        target: sheet.updater
        function onPresent() { sheet.confirm = ""; sheet.open() }
    }
    function errorText(n) {
        switch (n) {
        case -1: return d.t("更新服务暂时无法连接，请稍后再试。","更新服務暫時無法連線，請稍後再試。","Update service unavailable. Try again later.")
        case -2: return d.t("自建服务身份不符，请核对账号中的公钥。","自建服務身分不符，請核對帳號中的公鑰。","Server identity mismatch. Check the account's public key.")
        case -3: return d.t("自建服务尚未发布更新。可以继续使用当前版本。","自建服務尚未發佈更新。可以繼續使用目前版本。","No releases published on this server yet.")
        case -4: return d.t("无法验证发布者签名或版本清单。","無法驗證發佈者簽章或版本清單。","Invalid publisher signature or manifest.")
        case -5: return d.t("更新清单已过期或版本较旧，请核对系统时间。","更新清單已過期或版本較舊，請核對系統時間。","Expired or older manifest. Check the system clock.")
        case -6: return d.t("更新源或目标版本已变化，请重新检查。","更新來源或目標版本已變更，請重新檢查。","The source or release has changed. Check again.")
        case -7: return d.t("无法保存更新，请检查可用空间与写入权限。","無法儲存更新，請檢查可用空間與寫入權限。","Cannot save the update. Check disk space and permissions.")
        case -8: return d.t("安装包校验未通过，请重新下载。","安裝包驗證未通過，請重新下載。","Package integrity check failed. Download again.")
        case -10: return d.t("请先在「设置 → 账号」中配置自建服务。","請先在「設定 → 帳號」中設定自建服務。","Configure a self-hosted account in Settings first.")
        case -11: return d.t("请先结束当前连接或等待正在进行的操作完成。","請先結束目前連線或等待操作完成。","Disconnect or wait for the current operation to finish.")
        case -12: return d.t("无法启动安装程序，请确认安装位置和系统授权。","無法啟動安裝程式，請確認安裝位置和系統授權。","Check the installation location and OS permissions.")
        case -13: return d.t("本机使用固定开发版，更新包的窗口代理不同。请使用固定应用换版流程。","本機使用固定開發版，更新包的視窗代理不同。請使用固定應用程式換版流程。","This development Mac needs a build with matching window helpers.")
        case -14: return d.t("安装包的 Mac 签名、应用身份或构建号不符。","安裝包的 Mac 簽章、應用程式身分或建置號不符。","Mac signer, app identity or build mismatch.")
        case -15: return d.t("请登录自建账号，确认设备已获准后重新检查。","請登入自建帳號，確認裝置已獲准後重新檢查。","Sign in with an approved device, then check again.")
        case -16: return d.t("换版未完成，已恢复原版本。请重新检查更新。","切換版本未完成，已回復原版本。請重新檢查更新。","The switch failed. Your original version was restored. Check for updates again.")
        case -17: return d.t("已停止安装，目标版本无法连接当前设备。","已停止安裝，目標版本無法連線目前裝置。","Installation stopped. The new release cannot connect to this peer.")
        case -18: return d.t("安装向导已关闭，当前版本未切换。可以重试。","安裝精靈已關閉，目前版本未切換。可重試。","Setup closed without switching versions. You can try again.")
        }
        return ""
    }
    function status() {
        if (info.error) return errorText(info.error)
        switch (phase) {
        case "verifying": return d.t("正在校验安装文件，请稍候…","正在驗證安裝檔案，請稍候…","Checking the installation files…")
        case "checking": return d.t("正在检查自建服务…","正在檢查自建服務…","Checking your server…")
        case "available": return d.t("服务发布版  ·  ","服務發佈版  ·  ","Published release  ·  ") + info.available
        case "current": return d.t("本机与服务发布版一致","本機與服務發佈版一致","This device matches the published release")
        case "ready": return d.t("下载完成，安装包校验通过","下載完成，安裝包驗證通過","Download verified")
        case "wizard": return d.t("请在 Windows 中完成安装或回退。","請在 Windows 完成安裝或回復。","Finish in the Windows installer.")
        case "restart": return d.t("正在重新启动…","正在重新啟動…","Restarting…")
        case "downloading": return (info.resuming
            ? d.t("网络中断，正在尝试续传","網路中斷，正在嘗試續傳","Connection interrupted. Resuming download")
            : d.t("正在下载","正在下載","Downloading")) + "  " +
            (info.progress / 1048576).toFixed(1) + " / " + (info.total / 1048576).toFixed(1) + " MB"
        }
        return d.t("检查是否有可用版本","檢查是否有可用版本","Check for available updates")
    }
    function pace(bytes, sec) {
        if (!bytes) return ""
        const speed = bytes < 1024 ? bytes + " B/s" : bytes < 1048576 ? Math.round(bytes / 1024) + " KB/s"
                                                                    : (bytes / 1048576).toFixed(1) + " MB/s"
        if (!sec) return speed
        const eta = sec < 60 ? sec + d.t(" 秒"," 秒"," s")
                             : Math.ceil(sec / 60) + d.t(" 分钟"," 分鐘"," min")
        return speed + "   ·   " + d.t("预计还需 ","預計還需 ","About ") + eta
    }
    function peerStatus() {
        switch (info.peerStep) {
        case "checking": return d.t("Windows 正在检查版本…","Windows 正在檢查版本…","Windows is checking the release…")
        case "available": return d.t("请在 Windows 确认下载。","請在 Windows 確認下載。","Confirm the download on Windows.")
        case "downloading": return (info.peerResuming
            ? d.t("Windows 正在尝试续传 ","Windows 正在嘗試續傳 ","Windows is resuming the download ")
            : d.t("Windows 正在下载 ","Windows 正在下載 ","Windows is downloading ")) + info.peerPercent + "%"
        case "ready": return d.t("Windows 安装包已就绪，请在 Windows 确认安装。","Windows 安裝包已就緒，請在 Windows 確認安裝。","Download verified. Confirm installation on Windows.")
        case "unconfirmed": return d.t("尚未收到 Windows 的进度，未自动重复请求。","尚未收到 Windows 的進度，未自動重送要求。","No progress report yet. The request was not repeated.")
        case "verifying": return d.t("Windows 正在核对安装包…","Windows 正在核對安裝包…","Windows is checking the installer…")
        case "wizard": return d.t("Windows 已启动安装向导。升级会断开连接，完成后重新连接核对版本。","Windows 已啟動安裝精靈。升級會中斷連線，完成後重新連線核對版本。","Windows started setup. Reconnect after the upgrade to verify the version.")
        case "dismissed": return d.t("Windows 已关闭更新提示。","Windows 已關閉更新提示。","Windows dismissed the request.")
        case "busy": return d.t("Windows 正在处理其他更新。","Windows 正在處理其他更新。","Windows is handling another update.")
        case "account": return d.t("请在 Windows 登录自建服务并确认设备已获准。","請在 Windows 登入自建服務並確認裝置已獲准。","Sign in on Windows and check that the device is approved.")
        case "channel": return d.t("Windows 未找到同一版本。请核对两端使用的自建服务。","Windows 未找到同一版本。請核對兩端使用的自建服務。","Windows could not find this release. Check the server on both devices.")
        case "network": return d.t("Windows 暂时无法连接更新服务。请在 Windows 重试。","Windows 暫時無法連線更新服務。請在 Windows 重試。","Windows could not reach the update service. Retry on Windows.")
        case "invalid": return d.t("Windows 未通过更新校验，已停止安装。","Windows 未通過更新驗證，已停止安裝。","Windows stopped the update because verification failed.")
        case "error": return d.t("Windows 更新遇到问题，请查看远端提示。","Windows 更新遇到問題，請查看遠端提示。","Check the update error on Windows.")
        }
        return d.t("请求已送达。请在 Windows 中确认。","要求已送達。請在 Windows 中確認。","Request received. Confirm on Windows.")
    }
    component Line: ZText {
        d: sheet.d
        Layout.fillWidth: true
        wrap: true
        visible: !!text
        muted: true
    }
    RowLayout {
        Layout.fillWidth: true
        Line { text: (sheet.d.hostSide ? "Windows" : "Mac") + "   " + sheet.info.local; strong: true; muted: false }
        Line { text: sheet.info.peer ? (sheet.d.hostSide ? "Mac" : "Windows") + "   " + sheet.info.peer : "" }
    }
    Line {
        text: {
            if (!sheet.info.peer) return ""
            const current = sheet.info.peer === sheet.info.local ?
                d.t("两端版本一致","兩端版本一致","Both devices have the same version") :
                d.t("两端版本不同","兩端版本不同","Different builds")
            return current + "  ·  " + (sheet.info.protocol > 0 ?
                d.t("协商协议 v","協商協定 v","Negotiated protocol v") + sheet.info.protocol :
                d.t("协议版本待确认","協定版本待確認","Protocol not confirmed"))
        }
    }
    RowLayout {
        Layout.fillWidth: true
        visible: !sheet.d.hostSide && !!sheet.info.peer && !!sheet.info.lastOffer.target && !sheet.info.remote
        Line {
            text: {
                const last = sheet.info.lastOffer
                if (!last.target) return ""
                if (sheet.info.peer === last.target)
                    return d.t("刚核对过，Windows 正在运行上次下载的版本。","已核對，Windows 正在執行上次下載的版本。","Windows is running the last downloaded build.")
                if (sheet.info.peer === last.from)
                    return d.t("Windows 仍在使用原版本。上次下载了 ","Windows 仍在使用原版本。上次下載了 ","Windows is still on its earlier build. Last download · ") + last.target
                return d.t("当前版本与上次下载的版本不同。上次下载了 ","目前版本與上次下載的版本不同。上次下載了 ","Windows is on a different build. Last download · ") + last.target
            }
            color: sheet.info.peer === sheet.info.lastOffer.target ? d.accent : d.quiet
        }
        ZButton {
            d: sheet.d; small: true; quiet: true; glyph: "close"
            hint: d.t("清除本次更新记录","清除此筆更新紀錄","Clear this update record")
            onClicked: sheet.updater.dismissOfferResult()
        }
    }
    Line {
        visible: !!sheet.info.peer && !!sheet.info.available && !!text
        color: d.warning
        text: {
            const local = sheet.info.local !== sheet.info.available && sheet.info.afterLocal === 0
            const remote = sheet.info.peer !== sheet.info.available && sheet.info.afterPeer === 0
            if (local && remote)
                return d.t("单独更新任一端都会中断互通，请在两台设备旁分别升级。","單獨更新任一端都會中斷互通，請在兩台裝置旁分別升級。","Updating either device alone breaks compatibility. Update both in person.")
            if (local)
                return d.t("先更新另一台设备，再更新本机，以免无法重连。","先更新另一台裝置，再更新本機，以免無法重新連線。","Update the other device first so you can reconnect.")
            if (remote)
                return d.t("请先更新本机，否则另一端更新后将无法重连。","請先更新本機，否則另一端更新後將無法重新連線。","Update this device first so you can reconnect.")
            return ""
        }
    }
    Line {
        visible: !!sheet.info.previousIncompatible && sheet.info.available !== sheet.info.local
        color: d.warning
        text: d.t("上次连接的 Windows（%1）与新版 Mac 不兼容。请先更新 Windows，或在两台电脑旁分别升级。",
                  "上次連線的 Windows（%1）與新版 Mac 不相容。請先更新 Windows，或在兩部電腦旁分別升級。",
                  "The last connected PC (%1) is incompatible with this Mac update. Update Windows first or upgrade both computers in person.")
                .arg(sheet.info.previousIncompatible || "")
    }
    Line {
        text: sheet.info.wanted ? d.t("你的 Mac 请求更新此电脑至 ","你的 Mac 要求更新此電腦至 ","Your Mac requested an update to ") + sheet.info.wanted : ""
    }
    RowLayout {
        Layout.fillWidth: true
        Line {
            objectName: "releaseStatus"
            text: sheet.status(); strong: true; px: 15
            color: sheet.info.error ? d.warning : d.accent
        }
        ZButton {
            objectName: "refreshStaged"
            visible: sheet.phase === "ready" && !sheet.info.fixed && !sheet.confirm && !sheet.info.peerBusy
            d: sheet.d; small: true; quiet: true; glyph: "refresh"
            text: d.t("检查新版","檢查新版","Check again")
            onClicked: { sheet.updater.dismiss(); sheet.updater.check() }
        }
    }
    Line {
        text: sheet.info.available && sheet.info.available !== sheet.info.local &&
              ["downloading","ready","verifying","wizard"].includes(sheet.phase)
              ? d.t("目标版本  ","目標版本  ","Target version  ") + sheet.info.available : ""
    }
    Rectangle {
        visible: sheet.phase === "downloading"; Layout.fillWidth: true
        implicitHeight: 6; radius: 3; color: sheet.d.line
        Rectangle { height: parent.height; radius: 3; color: sheet.d.focus
            width: parent.width * Math.min(1, sheet.info.progress / Math.max(1, sheet.info.total)) }
    }
    Line { text: sheet.pace(sheet.info.speed, sheet.info.secondsLeft) }
    Line {
        visible: !!text && !sheet.info.error && ["available", "downloading", "ready", "current"].includes(sheet.phase)
        color: sheet.info.order < 0 || sheet.info.peerOrder < 0 ? d.warning : d.quiet
        text: {
            if (sheet.info.order < 0)
                return d.t("服务发布版比本机版本发布得早。安装会切换到较早的版本。",
                           "服務發佈版比本機版本發佈得早。安裝會切換到較早的版本。",
                           "The server offers an earlier release. Installing switches to that release.")
            if (!sheet.d.hostSide && sheet.info.peerOrder < 0)
                return d.t("Windows 正在使用发布较晚的版本。","Windows 正在使用發佈較晚的版本。",
                           "Windows is running a later release.")
            if (sheet.info.available && sheet.info.available !== sheet.info.local && !sheet.info.order)
                return d.t("缺少版本发布记录，无法判断哪个版本更新。",
                           "缺少版本發佈記錄，無法判斷哪個版本較新。",
                           "Release history is incomplete. It is unclear which build is newer.")
            return ""
        }
    }
    Line { text: sheet.info.notes; muted: false }
    Line {
        text: sheet.info.fixed && ["available", "ready"].includes(sheet.phase)
            ? d.t("这台 Mac 使用固定开发版。保留窗口授权需要按本机换版流程更新。Windows 可单独更新。",
                  "這台 Mac 使用固定開發版。保留視窗授權需要按本機換版流程更新。Windows 可單獨更新。",
                  "Use the local development workflow to keep this Mac’s window permissions. Windows can update separately.") : ""
    }
    Line {
        text: sheet.info.issued ? Qt.formatDateTime(new Date(sheet.info.issued * 1000), "yyyy-MM-dd HH:mm") +
              "   ·   " + d.t("发布者签名已验证","發佈者簽章已驗證","Verified publisher") : ""
    }
    RowLayout {
        Layout.fillWidth: true
        visible: !sheet.d.hostSide && !!sheet.info.peer && !!sheet.info.available &&
                 sheet.info.peer !== sheet.info.available && !sheet.info.error
        Line {
            text: sheet.info.remote === "waiting"
                ? d.t("正在联系 Windows…","正在聯絡 Windows…","Contacting Windows…")
                : sheet.info.remote === "sent"
                ? sheet.peerStatus()
                : sheet.info.remote === "failed" ? d.t("未收到确认，请在 Windows 检查更新。","未收到確認，請在 Windows 檢查更新。","No confirmation. Check on Windows.")
                : sheet.info.afterPeer === 0 ? d.t("与本机协议不兼容","與本機協定不相容","Incompatible with this device")
                : sheet.info.canStage ? d.t("Windows 可下载同一版本，安装前需确认。","Windows 可下載相同版本，安裝前需確認。","Windows can download this release. Installation needs confirmation.")
                : sheet.info.canOffer ? d.t("让 Windows 核对同一版本","讓 Windows 核對相同版本","Check the same release on Windows")
                : d.t("需要支持更新请求的个人控制会话。","需要支援更新要求的個人控制工作階段。","Requires a compatible personal control session.")
        }
        ZButton {
            d: sheet.d
            property bool canShow: !sheet.d.hostSide && sheet.info.remote === "sent" && !sheet.canRetryPeer
                                    && sheet.d.session.fusion && !sheet.d.session.preview && sheet.d.allowed(1)
            text: canShow ? d.t("查看 Windows 桌面","查看 Windows 桌面","Show desktop")
                : sheet.canRetryPeer ? d.t("再次请求","再次請求","Ask again")
                : sheet.info.remote === "sent" ? d.t("已发送","已傳送","Sent")
                : sheet.info.canStage ? d.t("下载到 Windows","下載至 Windows","Download on Windows")
                : d.t("Windows 检查更新","Windows 檢查更新","Check on Windows")
            enabled: !sheet.confirm && (canShow || (sheet.info.canOffer && sheet.info.afterPeer !== 0 && sheet.info.remote !== "waiting"
                                && (sheet.info.remote !== "sent" || sheet.canRetryPeer) && !sheet.info.checking))
            onClicked: {
                if (canShow) {
                    sheet.close()
                    sheet.d.session.showDesktop("", true, false)
                } else if (sheet.canStage) sheet.confirm = "windows"
                else sheet.updater.requestPeer()
            }
        }
    }
    Rectangle {
        visible: sheet.info.peerStep === "downloading"; Layout.fillWidth: true
        implicitHeight: 6; radius: 3; color: sheet.d.line
        Rectangle { height: parent.height; radius: 3; color: sheet.d.focus
            width: parent.width * sheet.info.peerPercent / 100 }
    }
    Line {
        objectName: "remoteDownloadPace"
        text: sheet.pace(sheet.info.peerSpeed, sheet.info.peerSecondsLeft)
    }
    ZToggle {
        Layout.fillWidth: true; d: sheet.d
        text: d.t("自动检查更新","自動檢查更新","Check automatically")
        caption: d.t("每天检查一次，下载与安装前由你确认。","每天檢查一次，下載與安裝前由你確認。","Check daily. You choose when to download and install.")
        on: sheet.updater.automatic
        onUpdateValue: value => sheet.updater.automatic = value
    }
    Line {
        text: !sheet.confirm ? "" : sheet.confirm === "windows"
            ? d.t("让 Windows 下载并核验 ","讓 Windows 下載並驗證 ","Have Windows download and verify ") +
              sheet.info.available + d.t("？不会安装或中断连接。","？不會安裝或中斷連線。","? This will not install or disconnect.")
            : (sheet.confirm === "back" ?
            d.t("回退至 ","回復至 ","Restore ") + sheet.info.previous : d.t("安装 ","安裝 ","Install ") + sheet.info.available) +
            d.t("？请先保存工作，应用将重启。","？請先儲存工作，應用程式將重新啟動。","? Save your work first. The app will restart.")
    }
    actions: [
        ZButton {
            d: sheet.d; visible: !!sheet.info.previous && !sheet.confirm && !sheet.info.checking &&
                                 sheet.phase !== "wizard" && sheet.phase !== "restart"
            text: d.t("回退版本","回復版本","Roll back"); quiet: true; onClicked: sheet.confirm = "back"
        },
        Item { Layout.fillWidth: true },
        ZButton {
            d: sheet.d
            text: sheet.confirm || sheet.info.checking ? d.t("取消","取消","Cancel") : d.t("关闭","關閉","Close")
            onClicked: {
                if (sheet.confirm) sheet.confirm = ""
                else if (sheet.info.checking) sheet.updater.cancel()
                else sheet.close()
            }
        },
        ZButton {
            d: sheet.d; primary: true
            readonly property bool rechecks: !sheet.confirm && sheet.phase !== "available" &&
                                             (sheet.phase !== "ready" || sheet.info.fixed)
            visible: !sheet.info.checking && sheet.phase !== "restart" && sheet.phase !== "wizard" &&
                     !(rechecks && sheet.info.peerBusy)
            enabled: sheet.confirm === "back" || sheet.confirm === "windows" ||
                     sheet.phase !== "ready" || sheet.info.fixed || sheet.info.afterLocal !== 0
            text: sheet.confirm ? d.t("确认并继续","確認並繼續","Confirm")
                : sheet.phase === "available" && sheet.info.fixed ? d.t("下载并校验","下載並驗證","Verify download")
                : sheet.phase === "available" ? (sheet.info.order > 0 ? d.t("下载更新","下載更新","Download")
                    : d.t("下载发布版","下載發佈版","Download release"))
                : sheet.phase === "ready" && sheet.info.fixed ? d.t("重新检查","重新檢查","Check again")
                : sheet.phase === "ready" ? (sheet.info.order > 0 ? d.t("安装更新","安裝更新","Install")
                    : d.t("安装发布版","安裝發佈版","Install release"))
                : d.t("重新检查","重新檢查","Check again")
            onClicked: {
                if (sheet.confirm) {
                    if (sheet.confirm === "windows") {
                        if (sheet.canStage) sheet.updater.downloadOnPeer(sheet.chosenRevision)
                    } else if (sheet.confirm === "back") sheet.updater.rollback()
                    else sheet.updater.install()
                    sheet.confirm = ""
                } else if (sheet.phase === "available") sheet.updater.download()
                else if (sheet.phase === "ready" && !sheet.info.fixed) sheet.confirm = "install"
                else sheet.updater.check()
            }
        }
    ]
}
