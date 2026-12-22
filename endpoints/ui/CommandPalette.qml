pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Popup {
    id: picker
    required property Design d
    required property var pages
    readonly property var s: d.session
    signal go(int page)
    signal showDevice(string token)
    property string chosen: ""
    function actions() {
        const list = []
        function add(key, glyph, text, words, kind, data, label = "") {
            if (d.match(query.text, text + " " + words + " " + label))
                list.push({key, glyph, text, kind, payload: data, label})
        }
        if (d.allowed(3) && !s.inBackground)
            add("mode", "fusion", d.modeTitle, "fusion coherence desktop chuangkou ronghe zhuomian 融合整屏", "mode", 0)
        if (!d.hostSide && s.fusion && !s.inBackground && d.allowed(1))
            add("preview", "pc", d.previewTitle, "temp desktop linshi zhuomian", "preview", 0)
        if (d.allowed(16) && !s.agentsPaused)
            add("pause", "pause", d.t("暂停 Agent","暫停 Agent","Pause agents"), "zanting", "pause", 0)
        if (!d.hostSide && s.fusion && !s.inBackground) {
            for (const item of d.appCatalog.matches(query.text, "all")) {
                if (list.length >= 120) break
                list.push({key: "a" + item.uid, glyph: "grid", text: item.title, kind: "app", payload: item, label: ""})
            }
        }
        if (!d.hostSide && !s.busy) {
            for (const m of s.devices) {
                const words = (m.group || "") + " Windows "
                add("d" + m.key, "devices", m.name, words + "xiangqing", "device", m,
                    d.t("设备详情","裝置詳情","Device details"))
                if (!m.direct) continue
                if (m.canInput)
                    add("c" + m.key, "pc", m.name, words + "kongzhi", "control", m,
                        m.saved ? d.t("远程控制","遠端控制","Control") : d.t("申请控制","申請控制","Request control"))
                add("w" + m.key, "view", m.name, words + "guankan", "watch", m,
                    d.t("仅观看","僅觀看","View only"))
            }
        }
        for (const index of d.hostSide ? d.primaryPages.concat([5]) : d.primaryPages) {
            const page = pages[index]
            add("p" + page.id, page.icon, page.label, page.keys, "page", page.id)
        }
        return list.slice(0, 120)
    }
    readonly property var results: visible ? actions() : []
    readonly property int active: chosen.length ? results.findIndex(x => x.key === chosen) : (results.length ? 0 : -1)
    function step(by: int) {
        if (!results.length) return
        const i = Math.max(0, Math.min(results.length - 1, active + by))
        chosen = results[i].key
        list.positionViewAtIndex(i, ListView.Contain)
    }
    function perform(key: string) {
        const act = results.find(item => item.key === key)
        if (!act || (act.kind === "app" && s.paused)) return
        close()
        switch (act.kind) {
        case "page": go(act.payload); break
        case "device": go(0); showDevice(act.payload.key); break
        case "control":
        case "watch":
            go(0)
            s.connectDevice(act.payload.key, act.kind === "watch", "", false)
            break
        case "app": s.selectEntry(act.payload); break
        case "mode": s.switchMode(); break
        case "preview": s.preview ? s.hidePreview() : s.showDesktop("", true, false); break
        case "pause": s.pauseAgents(true); break
        }
    }
    anchors.centerIn: Overlay.overlay
    width: Math.min(596, parent.width - 60)
    height: Math.min(430, parent.height - 64)
    padding: 15
    modal: true; focus: true
    onOpened: { chosen = ""; query.clear(); query.forceActiveFocus(); list.positionViewAtBeginning() }
    background: Rectangle { color: picker.d.panel; border.color: picker.d.line; radius: 17 }
    contentItem: ColumnLayout {
        spacing: 10
        ZInput {
            id: query
            objectName: "paletteQuery"
            d: picker.d; glyph: "search"; Layout.fillWidth: true
            implicitHeight: 42; font.pixelSize: 15
            placeholderText: d.hostSide ? d.t("搜索页面和设置","搜尋頁面和設定","Search pages and settings") : d.t("搜索应用、设备或操作","搜尋應用程式、裝置或操作","Search apps, devices and actions")
            onTextChanged: { picker.chosen = ""; list.positionViewAtBeginning() }
            // Leave candidate navigation to the input method while composing.
            Keys.onDownPressed: event => {
                if (inputMethodComposing) event.accepted = false
                else picker.step(1)
            }
            Keys.onUpPressed: event => {
                if (inputMethodComposing) event.accepted = false
                else picker.step(-1)
            }
            onAccepted: if (!inputMethodComposing && picker.active >= 0) picker.perform(picker.results[picker.active].key)
        }
        ListView {
            id: list
            Layout.fillWidth: true; Layout.fillHeight: true
            clip: true; model: picker.results; spacing: 3; currentIndex: -1
            ScrollBar.vertical: ScrollBar {}
            ZText {
                d: picker.d; anchors.centerIn: parent; muted: true; visible: !picker.results.length
                text: d.t("没有匹配项","沒有相符項目","No results")
            }
            delegate: ZButton {
                id: option
                required property var modelData
                required property int index
                d: picker.d; start: true; quiet: true; glyph: modelData.glyph
                text: modelData.text; selected: index === picker.active
                enabled: modelData.kind !== "app" || !picker.s.paused
                detail: modelData.kind === "app" ? d.openAction(modelData.payload) : modelData.label
                Accessible.name: detail ? text + "  ·  " + detail : text
                width: list.width - 9; height: 39
                // Presence updates may replace a result during a click.
                property string pressedKey: ""
                onPressed: pressedKey = modelData.key
                onCanceled: pressedKey = ""
                onClicked: {
                    const key = pressedKey
                    pressedKey = ""
                    if (key && key === modelData.key) picker.perform(key)
                }
            }
        }
        ZText {
            d: picker.d; px: 11; muted: true; Layout.alignment: Qt.AlignRight
            text: !d.hostSide && picker.s.paused ? d.notice : d.t("↑ ↓ 选择     ↵ 打开     Esc 关闭","↑ ↓ 選取     ↵ 開啟     Esc 關閉","↑ ↓ Navigate     ↵ Open     Esc Close")
        }
    }
}
