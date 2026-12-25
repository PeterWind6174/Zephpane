pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls.Basic

Box {
    id: panel
    objectName: "videoPanel"
    signal details()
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
    readonly property string chosen: settings.quality || "auto"
    function recentRoutes(history): string {
        const labels = []
        for (const entry of history) {
            const label = d.routeSummary(entry.route)
            if (labels[labels.length - 1] !== label)
                labels.push(label)
        }
        return labels.length > 1 ? labels.slice(-3).join("  →  ") : ""
    }
    function change(key: string, value) {
        if (!d.hostSide && ["codec","chroma","hdr","frameRate"].includes(key))
            d.session.requestPictureSetting(key, value)
        else
            d.session.setPreference(key, value)
    }
    function num(n, precision: int): string {
        return typeof n === "number" && n >= 0 ? n.toFixed(precision) : "—"
    }
    function firstPicture(times): string {
        if (times.display === undefined) return ""
        if (times.appRequested !== undefined && times.display >= times.appRequested)
            return d.t("启动应用到首帧 ", "啟動應用到首幀 ", "App launch to first frame ") +
                   panel.num(times.display - times.appRequested, 0) + " ms"
        return d.t("从连接到首帧 ", "從連線到首幀 ", "Connection to first frame ") +
               panel.num(times.display, 0) + " ms"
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
    }
    readonly property var presets: [["auto",panel.d.t("自动","自動","Auto")],["office",panel.d.t("高清办公","高畫質辦公","Office")],
                    ["balanced",panel.d.t("均衡","均衡","Balanced")],["smooth",panel.d.t("流畅","流暢","Smooth")],
                    ["economy",panel.d.t("节能省流","節能省流","Economy")],["original",panel.d.t("原画","原畫","Original")],
                    ["custom",panel.d.t("自定义","自訂","Custom")]]
    RowLayout {
        Layout.fillWidth: true; spacing: 16
        ColumnLayout {
            Layout.fillWidth: true; spacing: 6
            ZText { d: panel.d; strong: true; text: d.t("画质预设","畫質預設","Quality preset") }
            ZText {
                d: panel.d; Layout.fillWidth: true; wrap: true; muted: true; px: 12
                text: panel.chosen === "auto" ? d.t("局域网 UDP 直连优先 60 fps，静止后补清晰画面。拥塞时自动降速。","區域網路 UDP 直連優先 60 fps，靜止後補清晰畫面。壅塞時自動降速。","Targets 60 fps on local UDP, sharpens still images and slows down during congestion.")
                    : panel.chosen === "smooth" ? d.t("优先保持动态画面流畅。","優先保持動態畫面流暢。","Prioritizes smooth motion.")
                    : panel.chosen === "economy" ? d.t("减少后台与静止画面流量。","減少背景及靜止畫面流量。","Reduces background and static image traffic.")
                    : panel.chosen === "custom" ? d.t("填写目标帧率和单路码率上限。实际值受设备与网络限制。","輸入目標幀率及單路位元速率上限。實際值受裝置及網路限制。","Set target fps and a bitrate ceiling per stream. Hardware and network conditions affect actual rates.")
                    : d.t("动态画面优先响应，静止后补传源像素。显示缩放仍会影响文字。","動態畫面優先回應，靜止時補傳來源像素。顯示縮放仍會影響文字。","Motion favors responsiveness. Still images recover source pixels. Display scaling can still soften text.")
            }
        }
        ZButton {
            id: preset; d: panel.d; trailingGlyph: menu.visible ? "caretUp" : "down"
            objectName: "qualityPreset"
            text: (panel.presets.find(p => p[0] === panel.chosen) || panel.presets[0])[1]
            hint: d.t("选择画质预设","選擇畫質預設","Select quality preset")
            Layout.minimumWidth: 94
            onClicked: menu.open()
            AnchoredMenu {
                id: menu; trigger: preset
                width: panel.d.lang === "en" ? 192 : 154; modal: true
                contentItem: ColumnLayout {
                    spacing: 2
                    Repeater {
                        model: panel.presets
                        ZButton {
                            required property var modelData
                            d: panel.d; quiet: true; start: true; menuRow: true; Layout.fillWidth: true; small: true
                            text: modelData[1]; selected: modelData[0] === panel.chosen
                            trailingGlyph: selected ? "tick" : ""
                            Accessible.checkable: true; Accessible.checked: selected
                            onClicked: { menu.close(); panel.change("quality", modelData[0]) }
                        }
                    }
                }
            }
        }
    }
    Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: panel.d.hairline }
    RowLayout {
        Layout.fillWidth: true
        ColumnLayout {
            Layout.fillWidth: true; spacing: 6
            ZText { d: panel.d; strong: true; text: d.t("编码设置","編碼設定","Encoding") }
            ZText {
                d: panel.d; muted: true; px: 12; wrap: true; Layout.fillWidth: true
                text: [({hevc:"HEVC", avc:"H.264", vp8:"VP8"})[panel.settings.codec] || d.t("自动协商","自動協商","Auto codec"),
                       panel.settings.frameRate ? panel.settings.frameRate + " fps" : d.t("自动帧率","自動幀率","Auto fps"),
                       String(panel.settings.chroma || 420).split("").join(":"),
                       "HDR " + (panel.settings.hdr === "on" ? d.t("开启","開啟","On")
                                 : panel.settings.hdr === "off" ? d.t("关闭","關閉","Off") : d.t("自动","自動","Auto"))].join(" · ")
            }
        }
        ZButton {
            d: panel.d; small: true; glyph: "prefs"; objectName: "toggleCodec"
            text: panel.showCodec ? d.t("收起","收合","Collapse") : d.t("调整","調整","Adjust")
            onClicked: panel.showCodec = !panel.showCodec
        }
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
            model: [["auto",panel.d.t("自动协商","自動協商","Automatic")],["hevc","HEVC"],["avc","H.264"],["vp8","VP8"]]
            ZButton {
                required property var modelData
                d: panel.d; small: true; text: modelData[1]; selected: modelData[0] === panel.settings.codec
                Accessible.checkable: true; Accessible.checked: selected
                onClicked: panel.change("codec",modelData[0])
            }
        }
    }
    Repeater {
        model: [
            ["frameRate",panel.d.t("帧率","幀率","Frame rate"),[0,30,60,120],[panel.d.t("自动","自動","Auto"),"30 fps","60 fps","120 fps"]],
            ["chroma",panel.d.t("色度","色度","Chroma"),[420,422,444],["4:2:0","4:2:2","4:4:4"]],
            ["hdr","HDR",["auto","on","off"],[panel.d.t("自动","自動","Auto"),panel.d.t("开启","開啟","On"),panel.d.t("关闭","關閉","Off")]]
        ]
        Flow {
            id: setting
            required property var modelData
            visible: panel.showCodec
            Layout.fillWidth: true; spacing: 6
            ZText {
                d: panel.d; muted: true; px: 12
                text: setting.modelData[1]; height: 28; verticalAlignment: Text.AlignVCenter
            }
            Repeater {
                // Each button owns its key while Qt retires the old row on a language change.
                model: setting.modelData[2].map((value, i) => ({
                    key: setting.modelData[0], label: setting.modelData[3][i], value: value
                }))
                ZButton {
                    required property var modelData
                    d: panel.d; small: true; text: modelData.label
                    selected: modelData.value === panel.settings[modelData.key]
                    Accessible.checkable: true; Accessible.checked: selected
                    onClicked: panel.change(modelData.key, modelData.value)
                }
            }
        }
    }
    ZText {
        d: panel.d; Layout.fillWidth: true; wrap: true; px: 12
        visible: panel.live && !!panel.stats.pictureLabel
        text: (panel.stats.pictureLabel ?? "") + (panel.stats.effectiveFps ?
                d.t(" · 当前流目标 "," · 目前串流目標 "," · Stream target ") + panel.stats.effectiveFps + " fps" : "")
    }
    ZText {
        d: panel.d; Layout.fillWidth: true; wrap: true; muted: true; px: 12
        visible: panel.live && !!panel.stats.poolSummary
        text: panel.stats.poolSummary || ""
    }
    ZText {
        d: panel.d; Layout.fillWidth: true; wrap: true; muted: true; px: 12
        visible: panel.live && (panel.stats.displayHz > 0 || panel.stats.viewerHz > 0)
        text: d.t("屏幕刷新率   ","螢幕更新率   ","Display refresh rate   ") +
                [panel.stats.displayHz > 0 ? "Windows  " + panel.stats.displayHz + " Hz" : "",
                 panel.stats.viewerHz > 0 ? "Mac  " + panel.stats.viewerHz + " Hz" : ""].filter(s => s.length).join("    ·    ")
    }
    ZText {
        d: panel.d; Layout.fillWidth: true; wrap: true; px: 12
        visible: panel.live && !!panel.stats.pictureNotice
        color: d.warning
        text: panel.stats.pictureNotice ?? ""
    }
    ZText {
        d: panel.d; Layout.fillWidth: true; wrap: true; muted: true; px: 12
        visible: panel.showCodec
        text: d.t("HDR 优先使用 HEVC 10 位。4:2:2 和 4:4:4 使用 VP9 软编，帧率受画面大小限制。硬件或网络不支持时自动调整。选 VP8 固定使用 4:2:0 SDR。",
                  "HDR 優先使用 HEVC 10 位元。4:2:2 和 4:4:4 使用 VP9 軟編，幀率受畫面大小限制。硬體或網路不支援時自動調整。選 VP8 固定使用 4:2:0 SDR。",
                  "HDR favors 10-bit HEVC. 4:2:2 and 4:4:4 use software VP9 at a size-dependent rate. Settings adapt to the hardware and network. VP8 forces 4:2:0 SDR.")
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
            text: d.controlSummary(panel.stats) + "    " + d.t("策略上限 ","策略上限 ","Rate limit ") + panel.num(panel.stats.fps,0) + " fps" }
        ZButton {
            d: panel.d; small: true; quiet: true
            text: panel.expanded ? d.t("收起","收合","Collapse") : d.t("技术数据","技術資料","Raw metrics")
            onClicked: panel.expanded = !panel.expanded
        }
        ZButton {
            d: panel.d; small: true; glyph: "pulse"; text: d.t("详细诊断","詳細診斷","Diagnostics")
            onClicked: panel.details()
        }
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
                  panel.firstPicture(timings) +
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
        ZText {
            d: panel.d; Layout.fillWidth: true; wrap: true; px: 12; muted: true
            visible: panel.stats.probeSendGapMs > 0
            text: (panel.stats.controlTimeouts === 0 ?
                   d.t("控制超时 0 次    ", "控制逾時 0 次    ", "0 control timeouts    ") : "") +
                  d.t("最长心跳间隔时，Windows 发出间隔 %1 ms，Mac 收到间隔 %2 ms，收到后等待处理 %3 ms",
                      "最長心跳間隔時，Windows 送出間隔 %1 ms，Mac 收到間隔 %2 ms，收到後等待處理 %3 ms",
                      "Longest heartbeat gap    Windows send interval %1 ms    Mac arrival interval %2 ms    Mac queue %3 ms")
                     .arg(panel.stats.probeSendGapMs ?? 0).arg(panel.stats.probeArrivalGapMs ?? 0)
                     .arg(panel.stats.probeDispatchMs ?? 0) +
                  (panel.stats.probeDispatchMs >= 50 && panel.stats.probeWaitMs !== undefined ?
                     d.t("。其中等待 Mac 开始处理 %1 ms，处理同批消息 %2 ms。",
                         "。其中等候 Mac 開始處理 %1 ms，處理同批訊息 %2 ms。",
                         ". Mac waited %1 ms before polling and spent %2 ms in that poll.")
                        .arg(panel.stats.probeWaitMs)
                        .arg(Math.max(0, panel.stats.probeDispatchMs - panel.stats.probeWaitMs)) : "") +
                  (d.probeWork(panel.stats) ? "  ·  Windows " + d.probeWork(panel.stats) : "") +
                  (d.heartbeatTiming(panel.stats) ? "  ·  " + d.heartbeatTiming(panel.stats) : "")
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
                               stream.row.fixed ? d.t("已补原图","已補原圖","Source pixels") : (stream.row.pictureCodec || stream.row.codec || "—") }
                    }
                    ZText { d: panel.d; Layout.fillWidth: true; px: 12; wrap: true
                        readonly property var sizes: d.streamSize(stream.row)
                        readonly property string reason: d.streamLimit(stream.row)
                        text: panel.frames(stream.row) + "   fps    ·    " + sizes.label + "  " + sizes.value +
                              (reason ? "    ·    " + reason : "") }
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
                    summary.push(panel.firstPicture(times))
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
