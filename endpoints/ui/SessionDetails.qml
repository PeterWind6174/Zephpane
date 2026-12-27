pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls.Basic

ZPopup {
    id: diag
    objectName: "sessionDetails"
    required property Design d
    readonly property var s: d.session
    readonly property var stats: visible ? s.video : ({})
    readonly property bool live: s.connected && !s.secureDesktop && stats.fps !== undefined
    readonly property bool archived: !s.connected && s.hasLastDiagnostics
    readonly property var rows: live ? stats.rows || [] : []
    // Prefer the foreground window, including its still image. A menu or a
    // hidden player may have completely different network and frame rates.
    readonly property string observation: {
        if (!live) return ""
        if (stats.waitingForReply) return "reply"
        const visibleRows = rows.filter(r => r.interest >= 2 && !r.popup && r.visibleHere !== false)
        const focus = visibleRows.filter(r => r.interest >= 3)
        const current = focus.length ? focus : visibleRows
        if (!current.length) return ""
        const moving = current.filter(r => !r.fixed)
        if (!moving.length) return "still"
        if (moving.some(r => r.limited === "bandwidth")) return "bandwidth"
        if (moving.some(r => r.limited === "cpu")) return "cpu"
        if (moving.some(r => r.lost >= 0.03 && r.lost <= 1)) return "loss"
        if (moving.some(r => r.activityKind === 4)) return "pressure"
        if (moving.some(r => r.activityKind === 6)) return "metered"
        if (moving.some(r => r.activityKind === 5)) return "battery"
        return ""
    }
    function explain(key: string): string {
        switch (key) {
        case "reply": return d.t("正在等待控制回复，恢复前请避免重复点击。","正在等候控制回覆，恢復前請避免重複點擊。","Waiting for a control reply. Avoid repeated clicks until input resumes.")
        case "still": return d.t("当前画面静止，已补齐原图。移动窗口时会恢复刷新。","目前畫面靜止，已補齊原圖。移動視窗時會恢復更新。","The still image is at full detail. Frames resume when the window changes.")
        case "bandwidth": return d.t("当前画面受带宽限制，可先暂停其他大文件传输。","目前畫面受頻寬限制，可先暫停其他大型檔案傳輸。","Bandwidth is limiting video. Try pausing other large transfers.")
        case "cpu": return d.t("发送端的处理能力限制了画面，可尝试降低帧率。","傳送端的處理能力限制了畫面，可嘗試降低影格率。","Processing on the remote PC is limiting video. Try a lower frame rate.")
        case "loss": return d.t("当前画面有丢包。如果持续卡顿，请检查两端网络。","目前畫面有封包遺失。若持續卡頓，請檢查兩端網路。","Video packets are being lost. If stuttering persists, check both connections.")
        case "pressure": return d.t("画面正在排队，已临时降低发送量以保持操作响应。","畫面正在排隊，已暫時降低傳送量以維持操作反應。","Video is queued. The sender is reducing traffic to keep controls responsive.")
        case "metered": return d.t("低数据模式已开启，自动画质会优先节省流量。","低數據模式已開啟，自動畫質會優先節省流量。","Low Data Mode is on. Automatic quality prioritizes saving data.")
        case "battery": return d.t("Mac 正在使用电池，自动画质会降低功耗。","Mac 正在使用電池，自動畫質會降低耗電量。","Your Mac is on battery. Automatic quality is saving power.")
        }
        return ""
    }
    readonly property var history: visible ? s.recentSessions : []
    readonly property var receipts: visible && !s.secureDesktop ? s.drops.receipts : []
    readonly property real audioQueue: {
        let largest = -1
        if (visible && s.connected && !s.secureDesktop && s.sound.listening)
            for (const ch of s.sound.channels)
                if (ch.state === "live" && ch.queuedMs >= 0)
                    largest = Math.max(largest, ch.queuedMs)
        return largest
    }
    property int page: 0
    property string expandedTrack: ""
    function fromRequest(key: string): string {
        const timing = s.startup
        if (typeof timing[key] !== "number") return "—"
        return number((timing.priorMs || 0) + timing[key], " ms")
    }
    function availableRate(row): string {
        if (!(row.bytesRate >= 0 || row.detailBytesRate >= 0)) return "—"
        const bytes = Math.max(0, row.bytesRate || 0) + Math.max(0, row.detailBytesRate || 0)
        return number(bytes * 8 / 1000000, " Mbps", 2)
    }
    anchors.centerIn: Overlay.overlay
    width: Math.min(660, (Overlay.overlay?.width || 710) - 50)
    height: Math.min(640, (Overlay.overlay?.height || 690) - 50)
    padding: 22
    modal: true
    focus: true
    popupDesign: diag.d
    function show(i: int) {
        page = i
        for (const pane of [summary, streams, records]) pane.contentY = 0
        open()
    }
    function number(n, suffix, digits = 0) {
        return typeof n === "number" && isFinite(n) && n >= 0 ? n.toFixed(digits) + suffix : "—"
    }
    function maximum(key: string): real {
        let value = -1
        for (const row of rows)
            if (row.interest && !row.fixed && typeof row[key] === "number" &&
                    (key !== "lost" || row[key] <= 1))
                value = Math.max(value, row[key])
        return value
    }
    function mode(fusion: bool): string {
        return fusion ? d.t("窗口融合","視窗融合","Fusion") : d.t("整屏","整個螢幕","Desktop")
    }
    function elapsed(ms): string {
        if (ms === undefined || ms < 0) return "—"
        const seconds = Math.floor(ms / 1000)
        return Math.floor(seconds / 60) + ":" + (seconds % 60).toString().padStart(2, "0")
    }
    onLiveChanged: {
        expandedTrack = ""
        if (preview.visible) preview.close()
    }
    onArchivedChanged: if (preview.visible) preview.close()
    onRowsChanged: if (expandedTrack && !rows.some(row => String(row.track) === expandedTrack))
        expandedTrack = ""
    onClosed: { expandedTrack = ""; preview.close() }

    component Measure: Rectangle {
        id: measure
        required property string label
        required property string value
        Layout.fillWidth: true; implicitHeight: 78
        radius: 12; color: diag.d.faint
        ColumnLayout {
            anchors.fill: parent; anchors.margins: 12; spacing: 4
            ZText { d: diag.d; Layout.fillWidth: true; text: measure.label; muted: true; px: 12 }
            ZText { d: diag.d; Layout.fillWidth: true; text: measure.value; strong: true; px: 19 }
        }
    }
    component Field: RowLayout {
        id: field
        required property string name
        required property string value
        Layout.fillWidth: true; spacing: 16
        ZText { d: diag.d; muted: true; text: field.name }
        ZText { d: diag.d; Layout.fillWidth: true; horizontalAlignment: Text.AlignRight; text: field.value }
    }
    contentItem: ColumnLayout {
        spacing: 14
        PanelTitle {
            d: diag.d; glyph: "pulse"; text: d.t("连接诊断","連線診斷","Connection diagnostics")
            ZButton { d: diag.d; quiet: true; glyph: "close"; hint: d.t("关闭","關閉","Close"); onClicked: diag.close() }
        }
        ZChoice {
            d: diag.d; spread: true; Layout.fillWidth: true
            current: diag.page
            options: [[0,d.t("连接概览","連線概覽","Overview")],
                      [1,d.t("画面与声音","畫面與聲音","Video & audio")],
                      [2,d.t("最近记录","最近記錄","Recent sessions")]]
            onPicked: v => diag.page = v
        }
        StackLayout {
            Layout.fillWidth: true; Layout.fillHeight: true
            currentIndex: diag.page
            PageFlow {
                id: summary
                d: diag.d; inset: 2
                RowLayout {
                    Layout.fillWidth: true; uniformCellSizes: true; spacing: 10
                    Measure { label: diag.d.t("往返延迟","往返延遲","Control RTT"); value: diag.live && !diag.stats.waitingForReply ? diag.number(diag.stats.controlMs," ms") : "—" }
                    Measure { label: diag.d.t("最高接收帧率","最高接收影格率","Peak receive FPS"); value: diag.number(diag.maximum("receivedRate")," fps",1) }
                    Measure { label: diag.d.t("最高丢包率","最高遺失率","Peak packet loss"); value: diag.number(100 * diag.maximum("lost"),"%",1) }
                }
                Box {
                    d: diag.d; visible: diag.live; inset: 16; gap: 6
                    PanelTitle {
                        d: diag.d; glyph: "pulse"; text: d.t("控制往返延迟","控制來回延遲","Control RTT")
                        hint: trend.high < 0 ? d.t("等待采样","等候取樣","Waiting for samples") :
                            d.t("最近 30 次  ·  最高 ","最近 30 次  ·  最高 ","Last 30  ·  Peak ") + diag.number(trend.high," ms")
                    }
                    Canvas {
                        id: trend
                        Layout.fillWidth: true; Layout.preferredHeight: 70
                        readonly property var points: diag.live && visible ?
                            (diag.stats.series || []).slice(-30).map(x => typeof x.controlMs === "number" ? x.controlMs : -1) : []
                        readonly property real high: Math.max(-1, ...points)
                        ZText {
                            d: diag.d; muted: true; px: 12; anchors.centerIn: parent
                            visible: trend.high < 0
                            text: d.t("收到控制回复后显示趋势","收到控制回覆後顯示趨勢","The chart starts with the first control reply")
                        }
                        readonly property color ink: diag.d.accent
                        readonly property color grid: diag.d.line
                        onPointsChanged: requestPaint()
                        onWidthChanged: requestPaint()
                        onInkChanged: requestPaint()
                        onGridChanged: requestPaint()
                        onPaint: {
                            const ctx = getContext("2d")
                            ctx.clearRect(0,0,width,height)
                            if (high < 0) return
                            ctx.fillStyle = grid
                            for (let i = 0; i <= 2; i++) ctx.fillRect(0,4 + (height - 10) * i / 2,width,1)
                            const top = Math.max(10, high)
                            let connected = false
                            ctx.strokeStyle = ink; ctx.fillStyle = ink; ctx.lineWidth = 2
                            ctx.beginPath()
                            for (let j = 0; j < points.length; j++) {
                                if (!(points[j] >= 0)) { connected = false; continue }
                                const x = width - 3 - (points.length - 1 - j) * (width - 6) / 29
                                const y = height - 6 - points[j] / top * (height - 10)
                                if (connected) ctx.lineTo(x,y)
                                else ctx.moveTo(x,y)
                                if (!connected || j === points.length - 1) ctx.fillRect(x-2,y-2,4,4)
                                connected = true
                            }
                            ctx.stroke()
                        }
                    }
                    ZText {
                        d: diag.d; muted: true; wrap: true; px: 12; Layout.fillWidth: true
                        visible: text.length > 0
                        text: diag.explain(diag.observation)
                    }
                }
                Box {
                    d: diag.d; inset: 16
                    Field { name: diag.d.t("目标设备","目標裝置","Device"); value: diag.s.connected ? diag.s.deviceName || "—" : diag.d.t("未连接","未連線","Disconnected") }
                    Field { name: diag.d.t("实际路径","實際路徑","Route"); value: diag.s.connected ? diag.d.routeSummary(diag.s.routeKind) : "—" }
                    Field {
                        name: diag.d.t("显示模式","顯示模式","View")
                        value: !diag.live ? "—" : !diag.stats.fusion || diag.stats.preview ? diag.mode(false) :
                               diag.s.layoutChanging || diag.s.layoutPending ? diag.s.hdIssue :
                               diag.s.layoutDisplay ? diag.d.t("高清融合","高畫質融合","HD Fusion") :
                               diag.d.t("标准融合","標準融合","Standard Fusion")
                    }
                    Field {
                        visible: diag.live && diag.s.layoutDuration > 0
                        name: diag.d.t("上次屏幕调整耗时","上次螢幕調整耗時","Last display adjustment")
                        value: diag.number(diag.s.layoutDuration, " ms")
                    }
                    Field {
                        visible: diag.live && diag.stats.controlTimeouts !== undefined
                        name: diag.d.t("控制超时次数","控制逾時次數","Control timeouts")
                        value: diag.number(diag.stats.controlTimeouts,"") + (diag.stats.waitingForReply ?
                            diag.d.t("  ·  等待回复","  ·  等候回覆","  ·  Waiting for a reply") : "")
                    }
                    Field {
                        visible: diag.live && diag.stats.controlTimeouts > 0 && diag.stats.controlQuietAcks !== undefined
                        name: diag.d.t("断线 / 未收到心跳 / 未收到回执","斷線 / 未收到心跳 / 未收到回執","Disconnected / missing probes / missing replies")
                        value: diag.number(diag.stats.controlInterruptions, "") + " / " +
                               diag.number(diag.stats.controlQuietProbes, "") + " / " +
                               diag.number(diag.stats.controlQuietAcks, "")
                    }
                    Field {
                        visible: diag.live && diag.stats.controlRecoveries > 0
                        name: diag.d.t("已恢复次数 / 最长暂停","已恢復次數 / 最長暫停","Resumed / longest pause")
                        value: diag.number(diag.stats.controlRecoveries, "") + " / " +
                               diag.number(diag.stats.longestControlHoldMs, " ms")
                    }
                    Field {
                        visible: diag.live && diag.stats.maxProbeGapMs > 0
                        name: diag.d.t("最长心跳间隔","最長心跳間隔","Longest heartbeat gap")
                        value: diag.number(diag.stats.maxProbeGapMs, " ms")
                    }
                    Field {
                        visible: diag.live && value.length > 0
                        name: diag.d.t("最长间隔结束时间","最長間隔結束時間","Longest gap ended")
                        value: diag.d.heartbeatTiming(diag.stats)
                    }
                    Field {
                        visible: diag.live && diag.stats.probeArrivalGapMs > 0
                        name: diag.d.t("发送间隔 / 到达间隔 / 本机处理延迟","傳送間隔 / 抵達間隔 / 本機處理延遲","Sent gap / arrival gap / local delay")
                        value: diag.number(diag.stats.probeSendGapMs, "") + " / " +
                               diag.number(diag.stats.probeArrivalGapMs, "") + " / " +
                               diag.number(diag.stats.probeDispatchMs, " ms")
                    }
                    Field {
                        visible: diag.live && value.length > 0
                        name: diag.d.t("期间 Windows 最耗时步骤","期間 Windows 最耗時步驟","Slowest Windows step in this gap")
                        value: diag.d.probeWork(diag.stats)
                    }
                    Field { name: diag.d.t("本机版本","本機版本","Local build"); value: diag.d.shell.build || "—" }
                    Field { name: diag.d.t("远端版本","遠端版本","Remote build"); value: diag.live ? diag.stats.peerBuild || "—" : "—" }
                    Field { name: diag.d.t("总接收码率","總接收位元率","Total bitrate"); value: diag.live && diag.stats.hasRate ? diag.number(diag.stats.mbps," Mbps",2) : "—" }
                }
                Box {
                    d: diag.d; inset: 16; visible: diag.s.connected
                    PanelTitle { d: diag.d; glyph: "time"; text: d.t("从发起连接开始计时","從發起連線開始計時","Time since connection request") }
                    Field { visible: !!diag.s.startup.priorMs; name: diag.d.t("等待与重试","等候與重試","Wait and retry"); value: diag.number(diag.s.startup.priorMs, " ms") }
                    Field { name: diag.d.t("授权完成","授權完成","Granted"); value: diag.fromRequest("granted") }
                    Field { name: diag.d.t("传输通道就绪","傳輸通道就緒","Transport ready"); value: diag.fromRequest("route") }
                    Field { name: diag.d.t("首帧显示","第一幀顯示","First frame"); value: diag.fromRequest("display") }
                }
                ZText {
                    d: diag.d; visible: !diag.live; muted: true; wrap: true; Layout.fillWidth: true
                    text: diag.s.secureDesktop ? d.t("安全桌面期间暂停显示诊断。","安全桌面期間暫停顯示診斷。","Diagnostics are paused on the secure desktop.") :
                        diag.s.connected ? d.t("等待首批画面和网络数据…","等待首批畫面和網路資料…","Waiting for the first video and network samples…") :
                        diag.archived ? d.t("连接已结束。可在「最近记录」查看摘要，或预览上一次连接的诊断数据。","連線已結束。可在「最近記錄」查看摘要，或預覽上一次連線的診斷資料。","Session ended. Review recent sessions or preview the last report.") :
                        d.t("连入设备后，这里会显示实时数据。","連入裝置後，這裡會顯示即時資料。","Live metrics appear after connecting.")
                }
            }
            PageFlow {
                id: streams
                objectName: "diagnosticStreams"
                d: diag.d; inset: 2
                Box {
                    d: diag.d; inset: 16
                    PanelTitle { d: diag.d; glyph: "speaker"; text: d.t("声音","聲音","Sound") }
                    Field { name: diag.d.t("本机播放","本機播放","Local playback"); value: !diag.s.connected ? "—" : diag.s.sound.listening ? diag.d.t("已开启","已開啟","Enabled") : diag.d.t("已关闭","已關閉","Off") }
                    Field {
                        visible: diag.audioQueue >= 0
                        name: diag.d.t("Mac 待播放音频（最长队列）","Mac 待播放音訊（最長佇列）","Mac audio pending (longest queue)")
                        value: diag.number(diag.audioQueue, " ms")
                    }
                    Field { name: diag.d.t("Windows 静音","Windows 靜音","Windows mute"); value: !diag.s.connected || !diag.s.sound.listening ? "—" : diag.s.sound.muteError ? diag.d.t("未能切换","未能切換","Unavailable") : diag.s.sound.outputMuted ? diag.d.t("已静音","已靜音","Muted") : diag.d.t("未静音","未靜音","Unmuted") }
                }
                Box {
                    d: diag.d; inset: 16; visible: diag.live
                    PanelTitle { d: diag.d; glyph: "pc"; text: d.t("画面","畫面","Video"); hint: diag.stats.pictureLabel || "" }
                    Field {
                        visible: !!diag.stats.poolSummary
                        name: diag.d.t("融合窗口编码","融合視窗編碼","Fusion encoders")
                        value: diag.stats.poolSummary || ""
                    }
                    Field { name: diag.d.t("最高显示帧率","最高顯示影格率","Peak displayed FPS"); value: diag.stats.stillVisible ? diag.d.t("静止画面","靜止畫面","Static") : diag.number(diag.stats.peakShownRate," fps",1) }
                    Field { name: "Windows CPU  ·  Mac CPU"; value: diag.number(diag.stats.hostCpu,"%",1) + "  ·  " + diag.number(diag.stats.macCpu,"%",1) }
                    Field {
                        name: diag.d.t("内存占用  ·  Windows / Mac","記憶體用量  ·  Windows / Mac","Memory  ·  Windows / Mac")
                        value: diag.number(diag.stats.hostMB," MiB") + " / " + diag.number(diag.stats.macMB," MiB")
                    }
                }
                Repeater {
                    model: diag.rows.length
                    delegate: Box {
                        id: track
                        objectName: "streamCard" + index
                        required property int index
                        readonly property var modelData: diag.rows[index] || ({})
                        readonly property string key: modelData.track ? String(modelData.track) : ""
                        readonly property bool expanded: !!key && diag.expandedTrack === key
                        function reveal() {
                            if (!visible || !expanded) return
                            const edge = mapToItem(streams.contentItem, 0, 0).y
                            const end = edge + height
                            if (end > streams.contentY + streams.height)
                                streams.contentY = Math.min(edge, end - streams.height)
                        }
                        // Wait for the layout to grow before revealing details.
                        onHeightChanged: if (expanded) Qt.callLater(reveal)
                        d: diag.d; inset: 16; gap: 9
                        PanelTitle {
                            d: diag.d; glyph: "panel"; text: track.modelData.label || "Windows"
                            hint: !track.modelData.interest ? d.t("暂停采集","暫停擷取","Paused") :
                                track.modelData.fixed ? d.t("已补原图","原圖","Source pixels") : track.modelData.pictureCodec || track.modelData.codec || "—"
                        }
                        Field {
                            objectName: "streamSize" + track.index
                            readonly property var sizes: diag.d.streamSize(track.modelData)
                            name: sizes.label
                            value: sizes.value
                        }
                        Field { name: diag.d.t("接收 / 显示","接收 / 顯示","Received / displayed"); value: diag.number(track.modelData.receivedRate,"",1) + " / " + diag.number(track.modelData.shownRate," fps",1) }
                        Field {
                            visible: !!track.modelData.yielding
                            name: diag.d.t("后台窗口节流","背景視窗節流","Background throttling")
                            value: diag.d.t("优先前台 · %1 fps","優先前景 · %1 fps","Prioritizing foreground · %1 fps").arg(track.modelData.target || 0)
                        }
                        Field { name: diag.d.t("编码与解码","編碼與解碼","Encoder / decoder"); value: (track.modelData.encoder || "—") + " → " + (track.modelData.decoder || "—") }
                        Field { name: diag.d.t("平均缓冲","平均緩衝","Jitter buffer"); value: diag.number(track.modelData.bufferMs," ms",1) }
                        RowLayout {
                            Layout.fillWidth: true
                            ZText {
                                d: diag.d; muted: true; px: 12; Layout.fillWidth: true
                                text: diag.availableRate(track.modelData)
                            }
                            ZButton {
                                d: diag.d; quiet: true; small: true
                                visible: !!track.key
                                objectName: "inspectTrack" + track.index
                                trailingGlyph: track.expanded ? "caretUp" : "down"
                                text: track.expanded ? d.t("收起详情","收合詳細資料","Hide details") : d.t("传输详情","傳輸詳細資料","Stream details")
                                onClicked: diag.expandedTrack = track.expanded ? "" : track.key
                            }
                        }
                        ColumnLayout {
                            Layout.fillWidth: true
                            // Keep the user's disclosure open when moving between
                            // live video and a verified copy of a static document.
                            visible: track.expanded
                            spacing: 9
                            Field {
                                name: diag.d.t("采集 / 编码","擷取 / 編碼","Captured / encoded")
                                value: diag.number(track.modelData.capturedRate,"",1) + " / " + diag.number(track.modelData.encodedRate," fps",1)
                            }
                            Field {
                                visible: !!track.modelData.windowRate && !!track.modelData.interest
                                name: diag.d.t("当前窗口策略","目前視窗策略","Window policy")
                                value: diag.d.streamActivity(track.modelData.activityKind) + "  ·  " +
                                       diag.number(track.modelData.streamCeiling || track.modelData.windowRate, " fps") + "  ·  " +
                                       diag.number(track.modelData.windowKbps, " kbps")
                            }
                            Field {
                                visible: track.modelData.appRate !== undefined && !!track.modelData.interest
                                name: diag.d.t("应用帧率偏好","應用程式影格率偏好","App frame rate")
                                value: track.modelData.appRate > 0
                                       ? diag.number(track.modelData.appRate, " fps")
                                       : diag.d.t("自动","自動","Auto")
                            }
                            Field {
                                objectName: "encoderTarget" + track.index
                                readonly property string reason: diag.d.streamLimit(track.modelData)
                                visible: !!track.modelData.interest && !track.modelData.fixed &&
                                         (track.modelData.encoderKbps > 0 || !!reason)
                                name: diag.d.t("编码目标码率","編碼目標位元率","Target video bitrate")
                                value: diag.number(track.modelData.encoderKbps, " kbps") + (reason ? "  ·  " + reason : "")
                            }
                            Field {
                                objectName: "stillReceipts" + track.index
                                visible: !!track.modelData.fixed || track.modelData.stillRetries > 0
                                name: diag.d.t("静止原图确认 / 重试","靜止原圖確認 / 重試","Still confirmations / retries")
                                value: diag.number(track.modelData.exact, "") + " / " + diag.number(track.modelData.stillRetries, "")
                            }
                            Field {
                                name: diag.d.t("输入后下次采集","輸入後下次擷取","Input to next capture")
                                value: diag.number(track.modelData.inputToFrame," ms",1)
                            }
                            Field {
                                name: diag.d.t("编码 / 解码耗时","編碼 / 解碼時間","Encode / decode time")
                                value: diag.number(track.modelData.encodeMs," ms",1) + " / " + diag.number(track.modelData.decodeMs," ms",1)
                            }
                            Field {
                                name: diag.d.t("发送前平均排队","傳送前平均排隊","Mean send queue per packet")
                                value: diag.number(track.modelData.packetSendMs," ms",1)
                            }
                            Field {
                                name: diag.d.t("媒体往返延迟","媒體來回延遲","Media RTT")
                                value: diag.number(track.modelData.rtt, " ms",1)
                            }
                            Field {
                                name: diag.d.t("丢包率","遺失率","Packet loss")
                                value: typeof track.modelData.lost === "number" && track.modelData.lost <= 1 ?
                                    diag.number(100 * track.modelData.lost, "%",2) : "—"
                            }
                        }
                    }
                }
                ZText { d: diag.d; muted: true; text: d.t("等待远端画面","等待遠端畫面","Waiting for video"); visible: !diag.rows.length }
            }
            PageFlow {
                id: records
                d: diag.d; inset: 2
                RowLayout {
                    Layout.fillWidth: true
                    ZText {
                        d: diag.d; Layout.fillWidth: true; wrap: true; muted: true
                        text: d.t("仅在本次运行中保留最近 5 次连接摘要，不含设备名和窗口标题。","僅在本次執行中保留最近 5 次連線摘要，不含裝置名稱與視窗標題。","Up to five summaries in memory, without device names or window titles.")
                    }
                    ZButton {
                        d: diag.d; small: true; quiet: true; glyph: "trash"
                        text: d.t("清空","清空","Clear"); enabled: diag.history.length > 0 || diag.archived || diag.receipts.length > 0
                        onClicked: diag.s.clearSessionHistory()
                    }
                }
                DropReceipts { d: diag.d; receipts: diag.receipts }
                Repeater {
                    model: diag.history
                    delegate: Box {
                        id: entry
                        required property var modelData
                        required property int index
                        d: diag.d; inset: 16; gap: 9
                        PanelTitle {
                            d: diag.d; glyph: entry.modelData.fusion ? "fusion" : "pc"
                            text: (entry.modelData.hd ? d.t("高清融合","高畫質融合","HD Fusion") : diag.mode(entry.modelData.fusion)) + "  ·  " + d.routeSummary(entry.modelData.route)
                            hint: (entry.index === 0 ? d.t("最近一次","最近一次","Most recent") + "   " : "") +
                                  Qt.formatDateTime(new Date(entry.modelData.endedAt), "MM/dd hh:mm") + "   ·   " + diag.elapsed(entry.modelData.durationMs)
                        }
                        Field { name: diag.d.t("首帧显示","第一幀顯示","First frame"); value: diag.number(entry.modelData.firstFrame," ms") }
                        ZText {
                            d: diag.d; muted: true; px: 12; Layout.fillWidth: true; wrap: true
                            text: d.startBreakdown(entry.modelData)
                            visible: !!text
                        }
                        Field {
                            visible: entry.modelData.replies > 0
                            name: diag.d.t("控制延迟 · 中位 / P95","控制延遲 · 中位 / P95","Control RTT · median / P95")
                            value: diag.number(entry.modelData.medianMs," ms") + "  /  " + diag.number(entry.modelData.p95Ms," ms")
                        }
                        Field {
                            name: diag.d.t("响应 / 超时 / 路径切换","回應 / 逾時 / 路徑切換","Replies / timeouts / path changes")
                            value: [entry.modelData.replies, entry.modelData.timeouts, entry.modelData.routeChanges].join("  /  ")
                        }
                        Field { name: diag.d.t("结束时延迟与码率","結束時延遲與位元率","Final RTT and bitrate"); value: diag.number(entry.modelData.delay," ms") + "  ·  " + diag.number(entry.modelData.mbps," Mbps",2) }
                        ZText {
                            d: diag.d; strong: true; px: 12; Layout.fillWidth: true
                            visible: !!entry.modelData.pathSections
                            text: d.t("路径变化 · 最近 8 段","路徑變化 · 最近 8 段","Path changes · last 8 segments")
                        }
                        Repeater {
                            model: entry.modelData.pathSections ?? []
                            Field {
                                required property var modelData
                                name: "+" + diag.elapsed(modelData.atMs) + "   " + diag.d.routeSummary(modelData.route)
                                value: (modelData.replies ? diag.number(modelData.medianMs, " ms") + "  /  P95 " +
                                         diag.number(modelData.p95Ms, " ms") : "—") +
                                       (modelData.timeouts ? diag.d.t("  超时 ","  逾時 ","  Timeouts ") + modelData.timeouts : "")
                            }
                        }
                    }
                }
                ZText {
                    d: diag.d; visible: !diag.history.length && !diag.receipts.length; muted: true; Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter; Layout.topMargin: 40
                    text: d.t("还没有结束的画面会话","還沒有結束的畫面連線","No completed video sessions")
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            ZText {
                d: diag.d; muted: true; Layout.fillWidth: true; wrap: true; px: 12
                text: diag.archived ? d.t("上一次连接","上一次連線","Previous session") : diag.live ? d.t("实时更新","即時更新","Live data") : ""
            }
            ZButton {
                d: diag.d; glyph: "doc"; primary: true; enabled: diag.live || diag.archived
                text: d.t("预览脱敏数据","預覽去識別資料","Preview redacted data")
                onClicked: preview.open()
            }
        }
    }
    ZPopup {
        id: preview
        modal: true; focus: true; anchors.centerIn: Overlay.overlay
        width: diag.width; height: diag.height; padding: 22
        popupDesign: diag.d
        onAboutToShow: { report.text = diag.s.previewStats(); report.cursorPosition = 0; saved.text = "" }
        onClosed: { report.text = ""; diag.s.closeStatsPreview() }
        contentItem: ColumnLayout {
            spacing: 12
            PanelTitle { d: diag.d; glyph: "shield"; text: d.t("仅导出下方内容","僅匯出下方內容","Only the data below will be saved") }
            ScrollView {
                Layout.fillWidth: true; Layout.fillHeight: true; clip: true
                TextArea {
                    id: report
                    readOnly: true; selectByMouse: true; textFormat: TextEdit.PlainText
                    color: diag.d.ink; font.family: "Menlo"; font.pixelSize: 12; padding: 12
                    background: Rectangle { radius: 9; color: diag.d.faint }
                }
            }
            RowLayout {
                Layout.fillWidth: true
                ZText { id: saved; d: diag.d; Layout.fillWidth: true; wrap: true }
                ZButton { d: diag.d; text: d.t("关闭","關閉","Close"); onClicked: preview.close() }
                ZButton {
                    d: diag.d; primary: true; enabled: !!report.text
                    text: d.t("导出 JSON","匯出 JSON","Export JSON")
                    onClicked: saved.text = diag.s.exportStats() ? d.t("已导出","已匯出","Saved") : d.t("未能导出，请重新预览。","無法匯出，請重新預覽。","Could not save. Preview again.")
                }
            }
        }
    }
}
