pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls.Basic

Box {
    id: panel
    objectName: "videoPanel"
    property bool expanded: false
    property bool showCodec: false
    property string previewText: ""
    readonly property bool preview: previewText.length > 0
    property bool exported: false
    readonly property bool archived: !!d.session.hasLastDiagnostics && !live
    function hidePreview() {
        if (preview) {
            previewText = ""
            d.session.closeStatsPreview()
        }
        exported = false
    }
    onArchivedChanged: hidePreview()
    onLiveChanged: hidePreview()
    onExpandedChanged: if (!expanded) hidePreview()
    onVisibleChanged: if (!visible) hidePreview()
    readonly property var settings: d.pref
    readonly property var stats: d.session.video
    readonly property var rows: stats.rows ?? []
    readonly property var samples: stats.series ?? []
    readonly property bool live: stats.fps !== undefined
    readonly property string chosen: settings.quality || "balanced"
    function recentRoutes(history): string {
        const labels = []
        for (const entry of history) {
            const label = d.routeSummary(entry.route)
            if (labels[labels.length - 1] !== label)
                labels.push(label)
        }
        return labels.length > 1 ? labels.slice(-3).join("  →  ") : ""
    }
    function change(key: string, value) { d.session.setPreference(key,value) }
    function num(n, precision: int): string {
        return typeof n === "number" && n >= 0 ? n.toFixed(precision) : "—"
    }
    function packetLoss(fraction): string {
        // WebRTC reports a fraction for the most recent RTCP interval.
        return typeof fraction === "number" && fraction >= 0 && fraction <= 1
                ? (fraction * 100).toFixed(1) + "%" : "—"
    }
    function frames(row): string {
        return [row.capturedRate,row.encodedRate,row.receivedRate,row.decodedRate,row.shownRate].map(n => num(n,1)).join("   /   ")
    }
    PanelTitle {
        d: panel.d; glyph: "pc"; text: d.t("画质与性能","畫質與效能","Picture & performance")
        objectName: "videoRoute"
        hint: panel.live ? d.routeSummary(panel.stats.route ?? "") : ""
        ZButton {
            d: panel.d; quiet: true; small: true
            glyph: panel.showCodec ? "down" : "chevron"
            text: d.t("编码设置","編碼設定","Codec")
            onClicked: panel.showCodec = !panel.showCodec
        }
    }
    Flow {
        id: modes
        Layout.fillWidth: true; spacing: 6
        Repeater {
            model: [["auto",panel.d.t("自动","自動","Auto")],["office",panel.d.t("高清办公","高畫質辦公","Office")],
                    ["balanced",panel.d.t("均衡","均衡","Balanced")],["smooth",panel.d.t("流畅","流暢","Smooth")],
                    ["economy",panel.d.t("节能省流","節能省流","Economy")],["original",panel.d.t("原画","原畫","Original")],
                    ["custom",panel.d.t("自定义","自訂","Custom")]]
            ZButton {
                required property var modelData
                d: panel.d; small: true; text: modelData[1]; selected: modelData[0] === panel.chosen
                Accessible.checkable: true; Accessible.checked: selected
                onClicked: panel.change("quality",modelData[0])
            }
        }
    }
    ZText {
        d: panel.d; Layout.fillWidth: true; wrap: true; muted: true; px: 12
        text: panel.chosen === "auto" ? d.t("结合两端供电和实际连接路径调整。","依雙端電源與實際連線調整。","Uses power status on both ends and the selected route.")
            : panel.chosen === "smooth" ? d.t("优先连续动态画面，目标 60 帧。","優先連續動態畫面，目標 60 幀。","Prioritizes motion with a target of 60 fps.")
            : panel.chosen === "economy" ? d.t("目标 15 帧，减少后台与静止画面流量。","目標 15 幀，減少背景及靜止畫面的流量。","Targets 15 fps with less background traffic.")
            : panel.chosen === "custom" ? d.t("填写目标帧率和单路码率上限。实际值受设备与网络限制。","輸入目標幀率及單路位元速率上限。實際值受裝置及網路限制。","Set target fps and a bitrate ceiling per stream. Hardware and network conditions affect actual rates.")
            : d.t("动态画面优先响应，静止后补传源像素。显示缩放仍会影响文字。","動態畫面優先回應，靜止時補傳來源像素。顯示縮放仍會影響文字。","Motion favors responsiveness. Still images recover source pixels. Display scaling can still soften text.")
    }
    Flow {
        visible: panel.showCodec
        Layout.fillWidth: true; spacing: 6
        ZText {
            d: panel.d; muted: true; px: 12
            text: d.t("编解码","編解碼","Codec")
            height: 28; verticalAlignment: Text.AlignVCenter
        }
        Repeater {
            model: [["auto",panel.d.t("自动协商","自動協商","Automatic")],["vp8","VP8"],["avc",panel.d.t("优先硬件 H.264","優先硬體 H.264","Prefer hardware H.264")]]
            ZButton {
                required property var modelData
                d: panel.d; small: true; text: modelData[1]; selected: modelData[0] === panel.settings.codec
                Accessible.checkable: true; Accessible.checked: selected
                onClicked: panel.change("codec",modelData[0])
            }
        }
    }
    ZText {
        d: panel.d; Layout.fillWidth: true; wrap: true; muted: true; px: 12
        visible: panel.showCodec && panel.settings.codec !== "vp8"
        text: panel.settings.codec === "avc"
            ? d.t("最多两路。尺寸不兼容或解码失败时使用 VP8。","最多兩路。尺寸不相容或解碼失敗時使用 VP8。","Up to two streams. Incompatible sizes or decode failures use VP8.")
            : d.t("在局域网、UDP 直连或 UDP 中继时，大画面优先使用硬件编码。切换编码会短暂刷新画面。","在區域網路、UDP 直連或 UDP 中繼時，大畫面優先使用硬體編碼。切換編碼會短暫重新整理畫面。","Large streams on LAN, direct UDP or relayed UDP prefer hardware encoding. Changing codecs briefly refreshes video.")
    }
    RowLayout {
        visible: panel.chosen === "custom"; spacing: 8
        ZInput {
            d: panel.d; placeholderText: "FPS"; text: panel.settings.frameLimit.toString(); code: true
            Layout.preferredWidth: 74; validator: IntValidator { bottom: 1; top: 240 }
            onEditingFinished: panel.change("frameLimit",Number(text))
        }
        ZText { d: panel.d; text: "FPS"; muted: true }
        ZInput {
            d: panel.d; placeholderText: "kbps"; text: panel.settings.bitrate.toString(); code: true
            Layout.leftMargin: 16; Layout.preferredWidth: 96; validator: IntValidator { bottom: 256; top: 64000 }
            onEditingFinished: panel.change("bitrate",Number(text))
        }
        ZText { d: panel.d; text: "kbps"; muted: true }
        Item { Layout.fillWidth: true }
        ZToggle {
            d: panel.d; on: panel.settings.stillImages; text: d.t("静帧无损","靜幀無損","Lossless stills")
            onUpdateValue: value => panel.change("stillImages",value)
        }
    }
    RowLayout {
        visible: panel.live; Layout.fillWidth: true
        ZText { d: panel.d; strong: true; Layout.fillWidth: true; wrap: true
            objectName: "controlSummary"
            text: d.controlSummary(panel.stats) + "    " + d.t("目标 ","目標 ","Target  ") + panel.num(panel.stats.fps,0) + " fps" }
        ZButton { d: panel.d; text: panel.expanded ? d.t("收起","收合","Collapse") : d.t("详细诊断","詳細診斷","Diagnostics")
            onClicked: panel.expanded = !panel.expanded }
    }
    ColumnLayout {
        visible: panel.live && panel.expanded
        Layout.fillWidth: true; spacing: 9
        ZText {
            objectName: "startupSummary"
            d: panel.d; wrap: true; Layout.fillWidth: true; px: 12
            readonly property var timings: d.session.startup || ({})
            visible: timings.display !== undefined
            text: d.t("网络 ","網路 ","Network ") + panel.num(timings.route, 0) + " ms   ·   " +
                  d.t("授权 ","授權 ","Access ") + panel.num(timings.granted, 0) + " ms   ·   " +
                  d.t("首帧 ","首幀 ","First frame ") + panel.num(timings.display, 0) + " ms" +
                  (timings.ack !== undefined ? "   ·   " + d.t("首次操作确认 ","首次操作確認 ","First input ACK ") +
                        panel.num(timings.ack - timings.input, 0) + " ms" : "")
        }
        ZText {
            objectName: "routeChanges"
            d: panel.d; Layout.fillWidth: true; wrap: true; px: 12
            readonly property string recent: panel.recentRoutes(panel.stats.routeHistory ?? [])
            visible: recent.length > 0
            text: d.t("最近路径    ","最近路徑    ","Recent paths    ") + recent
        }
        ZText {
            objectName: "directTcpHelp"
            d: panel.d; Layout.fillWidth: true; wrap: true; muted: true; px: 12
            visible: !d.hostSide && !d.session.selfHosted &&
                ["host/tcp","host+prflx/tcp","prflx+host/tcp","prflx/tcp"].includes(panel.stats.route)
            text: d.t("TCP 直连可继续使用。若局域网操作有延迟，可检查 Mac「系统设置 → 隐私与安全性 → 本地网络」中的 Zephpane 权限，以及两端网络是否支持 UDP。",
                "TCP 直連可繼續使用。若區域網路操作有延遲，可檢查 Mac「系統設定 → 隱私權與安全性 → 區域網路」中的 Zephpane 權限，以及雙端網路是否支援 UDP。",
                "You can keep using TCP. For lag on a local network, check Zephpane in System Settings → Privacy & Security → Local Network on your Mac and check whether both networks support UDP.")
        }
        ZText {
            objectName: "hostControlHolds"
            d: panel.d; Layout.fillWidth: true; wrap: true; px: 12; muted: true
            readonly property int localHolds: panel.stats.localControlHolds ?? 0
            readonly property int manualHolds: panel.stats.manualControlHolds ?? 0
            visible: localHolds > 0 || manualHolds > 0
            text: d.t("本次连接    Windows 本机优先 %1 次  ·  手动暂停 %2 次",
                "本次連線    Windows 本機優先 %1 次  ·  手動暫停 %2 次",
                "This session    Local control  %1  ·  Manual pauses  %2").arg(localHolds).arg(manualHolds)
                + (localHolds > 0 ? d.t("。如果 Windows 前没有人在操作，请检查其他远程工具是否也在转发鼠标或键盘。",
                    "。如果 Windows 前沒有人在操作，請檢查其他遠端工具是否也在轉送滑鼠或鍵盤。",
                    ". If nobody is using the PC, check whether another remote app is forwarding pointer or keyboard input.") : "")
        }
        ZText {
            objectName: "controlTimeouts"
            d: panel.d; Layout.fillWidth: true; wrap: true; px: 12
            visible: panel.stats.controlTimeouts > 0
            color: panel.stats.waitingForReply ? d.warning : d.quiet
            text: d.t("本次连接控制超时 %1 次","本次連線控制逾時 %1 次","Control timeouts this session  %1").arg(panel.num(panel.stats.controlTimeouts,0)) +
                  "  ·  " + (panel.stats.waitingForReply ? d.t("正在等待恢复","正在等候恢復","Waiting for a reply") :
                  d.t("最长心跳间隔 ","最長心跳間隔 ","Longest heartbeat gap ") + panel.num(panel.stats.maxProbeGapMs,0) + " ms  ·  " +
                  d.t("上次暂停时长 ","上次暫停時間 ","Last input hold ") + panel.num(panel.stats.lastControlHoldMs,0) + " ms")
        }
        ZText { d: panel.d; Layout.fillWidth: true; wrap: true; px: 12; muted: true
            text: "Windows  " + panel.num(panel.stats.hostCpu,1) + "% CPU  ·  " + panel.num(panel.stats.hostMB,0) +
                " MiB        Mac  " + panel.num(panel.stats.macCpu,1) + "% CPU  ·  " + panel.num(panel.stats.macMB,0) + " MiB" }
        Rectangle {
            Layout.fillWidth: true; implicitHeight: 84; radius: 9; color: panel.d.faint
            Canvas {
                id: plot
                anchors.fill: parent; anchors.margins: 10
                readonly property var history: panel.samples
                onHistoryChanged: requestPaint()
                onVisibleChanged: if (visible) requestPaint()
                onPaint: {
                    let ctx = getContext("2d")
                    ctx.clearRect(0,0,width,height)
                    for (let field of ["hostCpu","macCpu"]) {
                        let top = 100
                        for (let s of history) top = Math.max(top,s.hostCpu,s.macCpu)
                        ctx.strokeStyle = field === "hostCpu" ? panel.d.accent : panel.d.success
                        ctx.lineWidth = 2
                        ctx.beginPath()
                        for (let i=0; i<history.length; ++i) {
                            let x = width * i / Math.max(12,history.length-1)
                            let y = height - 2 - (height-4)*Math.max(0,history[i][field])/top
                            if (i) ctx.lineTo(x,y)
                            else ctx.moveTo(x,y)
                        }
                        ctx.stroke()
                    }
                }
            }
        }
        RowLayout {
            ZText { d: panel.d; color: d.accent; px: 12; text: "Windows" }
            ZText { d: panel.d; color: d.success; px: 12; text: "Mac" }
            ZText { d: panel.d; Layout.fillWidth: true; wrap: true; muted: true; px: 12
                text: d.t("主进程 CPU · 单核 100% · 最近 90 个样本","主程序 CPU · 單核 100% · 最近 90 個樣本","Main processes · 100% per core · Last 90 samples") }
        }
        ZText { d: panel.d; muted: true; px: 12; wrap: true; Layout.fillWidth: true
            text: d.t("每秒采集 / 编码 / 接收 / 解码 / 提交图层。编解码耗时为累计每帧平均值，发送排队为本次采样的每包平均值。",
                      "每秒擷取 / 編碼 / 接收 / 解碼 / 提交圖層。編解碼耗時為累計每幀平均值，傳送排隊為本次取樣的每個封包平均值。",
                      "Capture / encode / receive / decode / layer updates per second. Encode and decode times are cumulative averages per frame. Send queue time is per packet for the latest interval.") }
        Repeater {
            model: panel.rows.length
            Rectangle {
                id: stream
                required property int index
                readonly property var row: panel.rows[index] ?? ({})
                implicitHeight: detail.implicitHeight+22; Layout.fillWidth: true; radius: 10
                color: panel.d.canvas; border.color: panel.d.line
                ColumnLayout {
                    id: detail
                    x: 12; y: 11; width: parent.width - 24; spacing: 5
                    RowLayout {
                        ZText { d: panel.d; Layout.fillWidth: true; strong: true; text: stream.row.label || "Windows" }
                        ZText { d: panel.d; px: 12; color: stream.row.fixed ? d.success : d.quiet
                            text: !stream.row.interest ? d.t("暂停采集","暫停擷取","Capture paused") :
                               stream.row.fixed ? d.t("已补原图","已補原圖","Source pixels") : (stream.row.codec || "—") + "  " +
                               panel.num(stream.row.width,0) + " × " + panel.num(stream.row.height,0) }
                    }
                    ZText { d: panel.d; Layout.fillWidth: true; px: 12; wrap: true
                        text: panel.frames(stream.row) + "   fps    ·    " + panel.num(stream.row.sourceW,0) + " × " + panel.num(stream.row.sourceH,0) }
                    ZText { d: panel.d; Layout.fillWidth: true; px: 12; muted: true; wrap: true
                        text: (stream.row.fallback ? d.t("回退 VP8   ","回退 VP8   ","VP8 fallback   ") :
                            stream.row.efficient === 1 && stream.row.decodePower === 1 ? d.t("双端硬件   ","雙端硬體   ","Hardware on both ends   ") : "") +
                            (stream.row.encoder || "—") + "  " + panel.num(stream.row.encodeMs,2) + " ms    →    " +
                            (stream.row.decoder || "—") + "  " + panel.num(stream.row.decodeMs,2) + " ms     RTP RTT  " + panel.num(stream.row.rtt,1) + " ms" }
                    ZText { d: panel.d; Layout.fillWidth: true; px: 12; muted: true; wrap: true
                        objectName: "streamTiming" + stream.index
                        text: d.t("输入后下次采集 ","輸入後下次擷取 ","Next capture after input ") +
                           panel.num(stream.row.inputToFrame,1) + " ms  ·  " +
                           d.t("平均缓冲 ","平均緩衝 ","Avg. jitter buffer ") + panel.num(stream.row.bufferMs,1) + " ms  ·  " +
                           d.t("最近报告丢包率 ","最近回報封包遺失率 ","Last reported packet loss ") +
                           panel.packetLoss(stream.row.lost) }
                    ZText { d: panel.d; Layout.fillWidth: true; px: 12; muted: true; wrap: true
                        objectName: "streamSendDelay" + stream.index
                        visible: !stream.row.fixed && (stream.row.packetSendMs !== undefined ||
                                                       stream.row.shortSendPeakMs !== undefined ||
                                                       stream.row.encoderKbps !== undefined)
                        text: d.t("发送前每包平均排队 ","傳送前每包平均排隊 ","Avg. send queue per packet ") +
                            panel.num(stream.row.packetSendMs,1) + " ms  ·  " +
                            (stream.row.shortSendPeakMs !== undefined ?
                                d.t("短时均值峰值 ","短時均值峰值 ","Peak short-term average ") +
                                panel.num(stream.row.shortSendPeakMs,1) + " ms  ·  " : "") +
                            d.t("编码目标 ","編碼目標 ","Encoder target ") +
                            panel.num(stream.row.encoderKbps,0) + " kbps" }
                    ZText { d: panel.d; Layout.fillWidth: true; px: 12; muted: true; wrap: true
                        visible: stream.row.excessPeakMs !== undefined
                        text: d.t("本次采样积压峰值 ","本次取樣積壓峰值 ","Peak excess delay this interval ") +
                            panel.num(stream.row.excessPeakMs,0) + " ms  ·  " +
                            d.t("当前目标 ","目前目標 ","Current target ") + panel.num(stream.row.target,0) + " fps  ·  " +
                            d.t("累计反馈 ","累計回報 ","Total reports ") + panel.num(stream.row.delayReports,0) }
                }
            }
        }
    }
    ColumnLayout {
        objectName: "diagnosticActions"
        Layout.fillWidth: true; spacing: 8
        visible: panel.archived || (panel.live && panel.expanded)
        ZText {
            objectName: "lastSessionSummary"
            d: panel.d; Layout.fillWidth: true; wrap: true; strong: true
            visible: panel.archived && text.length > 0
            text: {
                if (!panel.archived) return ""
                const times = d.session.startup || ({})
                const route = d.session.lastRouteKind
                const summary = []
                if (route && route !== "unknown") summary.push(d.routeSummary(route))
                if (times.display !== undefined && times.background === undefined)
                    summary.push(d.t("首帧 ","首幀 ","First frame ") + panel.num(times.display, 0) + " ms")
                if (times.ack !== undefined && times.input !== undefined && times.ack >= times.input)
                    summary.push(d.t("首次操作确认 ","首次操作確認 ","First input ACK ") +
                                 panel.num(times.ack - times.input, 0) + " ms")
                if (times.desktopUnavailable !== undefined)
                    summary.push(d.t("Windows 桌面暂不可用，共享已结束",
                                     "Windows 桌面暫時無法使用，分享已結束",
                                     "Sharing ended when the Windows desktop became unavailable"))
                else if (times.desktopRestored !== undefined && times.desktopRequested !== undefined)
                    summary.push(d.t("桌面重新核验 ","桌面重新核驗 ","Desktop recheck ") +
                                 panel.num(times.desktopRestored - times.desktopRequested, 0) + " ms")
                if (!summary.length) return ""
                return d.t("上次连接    ","上次連線    ","Last connection    ") + summary.join("   ·   ")
            }
        }
        ZText {
            d: panel.d; visible: panel.archived; Layout.fillWidth: true; wrap: true; muted: true; px: 12
            text: d.t("上次连接的脱敏诊断仅保存在内存中。下次连接或退出时清除。",
                      "上次連線的去識別診斷僅保留在記憶體中。下次連線或結束時清除。",
                      "The last redacted report stays in memory until the next connection or until you quit.")
        }
        RowLayout {
            Layout.fillWidth: true
            ZButton {
                objectName: "previewDiagnostics"
                d: panel.d
                text: panel.preview ? d.t("收起预览","收合預覽","Hide preview")
                                    : d.t("预览脱敏数据","預覽去識別資料","Preview redacted data")
                onClicked: {
                    if (panel.preview) panel.hidePreview()
                    else panel.previewText = panel.d.session.previewStats()
                }
            }
            ZButton { objectName: "exportDiagnostics"; d: panel.d; enabled: panel.preview; text: d.t("导出 JSON","匯出 JSON","Export JSON")
                onClicked: panel.exported = panel.d.session.exportStats() }
            ZText { d: panel.d; visible: panel.exported; text: d.t("已导出","已匯出","Exported"); color: d.success }
            Item { Layout.fillWidth: true }
            ZButton {
                objectName: "forgetDiagnostics"
                d: panel.d; quiet: true; small: true; visible: panel.archived
                text: d.t("清除记录","清除紀錄","Clear report")
                onClicked: panel.d.session.forgetDiagnostics()
            }
        }
        ZText {
            d: panel.d; visible: panel.preview; Layout.fillWidth: true; wrap: true; muted: true; px: 12
            text: d.t("导出内容与本次预览一致。收起再打开可刷新。最近 30 秒的性能时间线只记录数值，不含画面、标题或输入内容。",
                      "匯出內容與本次預覽一致。收合再開啟可重新整理。最近 30 秒的效能時間軸只記錄數值，不含畫面、標題或輸入內容。",
                      "Export saves this preview. Close and reopen it to refresh. The 30-second performance timeline contains numbers only, with no images, titles or typed text.")
        }
        ScrollView {
            visible: panel.preview
            Layout.fillWidth: true; Layout.preferredHeight: 182
            TextArea { text: panel.previewText; readOnly: true
                font.family: "Menlo"; font.pixelSize: 11; color: panel.d.ink; selectByMouse: true }
        }
    }
}
