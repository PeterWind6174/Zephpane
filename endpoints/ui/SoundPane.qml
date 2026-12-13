pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

PageFlow {
    id: page
    inset: 1
    readonly property var engine: d.session.sound
    readonly property bool fusion: !!d.session.fusion
    property bool low: false
    signal toast(string text)
    function db(n: int): string { return n <= -90 ? "−∞" : String(n) }
    function status(s: string): string {
        switch (s) {
        case "live": return d.t("正在共享","正在共享","Sharing")
        case "starting": return d.t("正在连接…","連線中…","Connecting…")
        case "duplicate": return d.t("同一进程已开启","同一處理程序已開啟","Already sharing this process")
        case "limit": return d.t("最多同时共享四路声音","最多同時分享四路聲音","Up to four simultaneous streams")
        case "denied": return d.t("没有权限或窗口已关闭","未授權或視窗已關閉","Access denied or window closed")
        case "output": return d.t("请检查 Mac 输出设备","請檢查 Mac 輸出裝置","Check Mac audio output")
        case "network": return d.t("连接中断","連線中斷","Connection interrupted")
        case "unavailable": return fusion
            ? d.t("无法分离应用声音，已停止","無法分離程式音訊，已停止","App audio could not be isolated. Stopped.")
            : d.t("系统声音不可用","系統音訊無法使用","System audio unavailable")
        default: return d.t("已关闭","已關閉","Off")
        }
    }
    Box {
        d: page.d
        PanelTitle { d: page.d; glyph: "speaker"; hint: "Opus · 48 kHz"
            text: page.fusion ? d.t("应用声音","應用程式音訊","App audio") : d.t("桌面声音","桌面音訊","Desktop audio") }
        ZText { d: page.d; wrap: true; muted: true; Layout.fillWidth: true
            text: !page.engine.granted
                ? d.t("请在 Windows 核对连接时单独允许声音。暂停共享期间不可用。","請在 Windows 確認連線時單獨允許音訊。暫停分享時無法使用。","Allow audio separately on Windows when connecting. Unavailable while sharing is paused.")
                : page.fusion ?
                    d.t("仅共享所选窗口所属进程和子进程的声音，可能包括其他标签页。无法分离时停止。","僅分享所選視窗所屬程序及子程序的音訊，可能包括其他分頁。無法分離時停止。","Shares the selected process and its children, which can include other tabs. Stops if isolation fails.")
                    : d.t("启动后可听到 Windows 默认输出的所有声音。切换视图会停止，Mac 音量与 Windows 独立。","啟動後可聽到 Windows 預設輸出的所有聲音。切換檢視會停止，Mac 音量獨立。","Includes all sound on the default Windows output. Changing views stops sharing. Mac volume is independent.") }
        RowLayout {
            enabled: page.engine.granted
            ZChoice { d: page.d; current: page.low ? 1 : 0
                options: [[0,d.t("标准","標準","Standard") + "  96 kbps"], [1,d.t("省流量","節省流量","Economy") + "  32 kbps"]]
                onPicked: value => page.low = value === 1 }
            Item { Layout.fillWidth: true }
            ZButton { d: page.d; text: d.t("全部停止","全部停止","Stop all"); onClicked: page.engine.stopAll() }
        }
        ZText { d: page.d; Layout.fillWidth: true; muted: true; px: 12; visible: page.engine.granted; wrap: true
            text: page.fusion && page.engine.channels.length === 0
                ? d.t("等待可用的应用窗口","等候可用的程式視窗","Waiting for an eligible window")
                : d.t("音质选择在下次启动时生效，Windows 本机继续播放。","音質將於下次啟動生效，Windows 本機繼續播放。","Quality applies when starting a stream. Windows keeps playing locally.") }
    }
    Repeater {
        model: page.engine.channels.length
        Box {
            id: line
            required property int index
            readonly property var ch: page.engine.channels[index] ?? ({})
            d: page.d; gap: 8
            RowLayout {
                ZText { d: page.d; Layout.fillWidth: true; strong: true; px: 15
                    text: line.ch.title || d.t("Windows 系统声音","Windows 系統音訊","Windows system audio") }
                ZButton { d: page.d; primary: !line.ch.active
                    text: line.ch.active ? d.t("停止","停止","Stop") : d.t("开始收听","開始收聽","Listen")
                    onClicked: {
                        if (line.ch.active) page.engine.stop(line.ch.source)
                        else if (!page.engine.listen(line.ch.source,page.low)) page.toast(d.t("暂时无法启动音频","暫時無法啟動音訊","Unable to start audio"))
                    } }
            }
            RowLayout {
                ZText { d: page.d; text: d.t("本机音量","本機音量","Mac volume") }
                Slider {
                    Layout.fillWidth: true; from: 0; to: 100; stepSize: 1
                    Accessible.name: line.ch.title || "Windows"; value: line.ch.level ?? 0
                    objectName: "streamLevel"
                    // AX value setters do not emit moved(). Ignore the reverse
                    // binding from the model, including delegate replacement.
                    onValueChanged: if (line.ch.level !== undefined && line.ch.source !== undefined &&
                                        Math.round(value) !== line.ch.level)
                        page.engine.volume(line.ch.source, Math.round(value))
                    palette.highlight: page.d.accent
                }
                ZText { d: page.d; text: (line.ch.level ?? 0) + "%"; Layout.preferredWidth: 41; horizontalAlignment: Text.AlignRight }
            }
            ZText {
                d: page.d; px: 12; muted: true; Layout.fillWidth: true; visible: line.ch.state === "live"
                text: d.t("接收电平","接收電平","Input peaks") + "    L  " + page.db(line.ch.leftDb ?? -96)
                      + "    R  " + page.db(line.ch.rightDb ?? -96) + "  dBFS"
            }
            ZText {
                d: page.d; px: 12; wrap: true; Layout.fillWidth: true
                color: line.ch.state === "live" ? d.success : line.ch.state && !line.ch.active ? d.warning : d.quiet
                text: page.status(line.ch.state || "") + (line.ch.active ? "    " + (line.ch.low ? "32" : "96") + " kbps    " + line.ch.frames +
                        d.t(" 帧  ·  跳过 "," 幀  ·  略過 "," frames  ·  skipped ") + line.ch.skipped : "")
            }
        }
    }
}
