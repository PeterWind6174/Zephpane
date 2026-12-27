pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

ColumnLayout {
    id: history
    required property Design d
    required property var cardKeys
    property bool expanded: false
    readonly property var rows: {
        const byDevice = d.session.deviceSessions || ({})
        let list = []
        for (const key of cardKeys) list = list.concat(byDevice[key] || [])
        return list.sort((a,b) => b.endedAt - a.endedAt)
    }
    visible: rows.length > 0
    Layout.fillWidth: true
    spacing: 6
    readonly property string identity: cardKeys.join("/")
    onIdentityChanged: expanded = false

    ZButton {
        d: history.d; start: true; quiet: true; small: true; glyph: "time"
        text: d.t("最近连接","最近連線","Recent sessions") + "  ·  " + history.rows.length
        hint: d.t("仅保留本次运行的记录","僅保留本次執行的紀錄","Kept for this run only")
        selected: history.expanded
        trailingGlyph: selected ? "caretUp" : "down"
        onClicked: history.expanded = !history.expanded
    }
    Repeater {
        model: history.expanded ? history.rows : []
        ColumnLayout {
            id: record
            required property var modelData
            Layout.fillWidth: true; spacing: 3
            ZText {
                d: history.d; px: 12; strong: true; wrap: true; Layout.fillWidth: true
                text: {
                    const row = record.modelData
                    const view = row.hd ? d.t("高清融合","高畫質融合","HD Fusion") :
                        row.fusion ? d.t("标准融合","標準融合","Fusion") : d.t("整屏","全螢幕","Desktop")
                    const length = Math.max(1, Math.round(row.durationMs / 1000))
                    return [Qt.formatDateTime(new Date(row.endedAt), "MM/dd hh:mm"), view,
                            d.routeSummary(row.route), Math.floor(length/60) + "m " + length%60 + "s"].join("  ·  ")
                }
            }
            ZText {
                d: history.d; px: 12; muted: true; wrap: true; Layout.fillWidth: true
                text: {
                    const row = record.modelData
                    const parts = [d.t("首帧 ","首幀 ","First frame ") + row.firstFrame + " ms"]
                    if (row.replies) parts.push(d.t("控制中位延迟 ","控制中位延遲 ","Median control RTT ") + row.medianMs + " ms",
                                                "P95 " + row.p95Ms + " ms")
                    if (row.timeouts) parts.push(d.t("超时 ","逾時 ","Timeouts ") + row.timeouts)
                    if (row.routeChanges) parts.push(d.t("切换路径 ","切換路徑 ","Route changes ") + row.routeChanges)
                    return parts.join("  ·  ")
                }
            }
            ZText {
                d: history.d; px: 12; muted: true; wrap: true; Layout.fillWidth: true
                text: d.startBreakdown(record.modelData)
                visible: !!text
            }
            ZText {
                d: history.d; px: 12; muted: true; wrap: true; Layout.fillWidth: true
                visible: !!text
                text: (record.modelData.pathSections ?? []).map(leg =>
                    d.routeSummary(leg.route) + (leg.replies ? "  " + leg.medianMs + " ms" : "")).join("   →   ")
            }
        }
    }
}
