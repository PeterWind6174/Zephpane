pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

PageFlow {
    id: pane
    inset: 1
    readonly property var api: d.session.sharing
    readonly property var info: api.tunnel
    signal toast(string message)
    function status(n: int): string {
        switch (n) {
        case 1: return d.t("正在监听","正在監聽","Listening")
        case 2: return d.t("Mac 端口被占用或不可用","Mac 連接埠已佔用或無法使用","Mac port in use or unavailable")
        case 3: return d.t("目标未获准","目標未獲准","Target denied")
        case 4: return d.t("目标未响应，等待新连接","目標未回應，等候新連線","Target unavailable, awaiting a new connection")
        case 5: return d.t("连接中断","連線中斷","Connection lost")
        case 6: return d.t("连接数已满","連線數已滿","Connection limit reached")
        default: return d.t("已停止","已停止","Stopped")
        }
    }
    readonly property bool targetDenied: info.ready && target.text.length > 0 &&
            (Number(target.text) > 65535 || (!info.personal && info.allowedTargets.indexOf(target.text) < 0))
    readonly property bool canAdd: info.ready && titleInput.text.trim().length > 0 &&
            local.acceptableInput && Number(local.text) <= 65535 &&
            target.acceptableInput && !targetDenied
    function add() {
        if (!canAdd) return
        if (!api.addPort(titleInput.text, Number(local.text), Number(target.text))) {
            toast(d.t("请核对名称、端口和重复项，最多 16 条规则","請核對名稱、連接埠及重複項目，最多 16 條規則","Check the name and ports. Use up to 16 unique Mac ports."))
            return
        }
        titleInput.clear(); local.clear(); target.clear()
    }
    Box {
        d: pane.d
        PanelTitle { d: pane.d; glyph: "link"; text: d.t("本地端口转发","本機連接埠轉送","Local port forwarding"); hint: "127.0.0.1" }
        ZText {
            d: pane.d; Layout.fillWidth: true; wrap: true; muted: true
            text: pane.info.personal ? d.t("我的设备 · 仅连接两端本机端口。添加规则后按需启用。","我的裝置 · 僅連線雙方本機連接埠。新增規則後按需啟用。","My device · Loopback only on both computers. Add a rule to get started.")
                : pane.info.ready ?
                d.t("Windows 本次允许的本机端口    ","Windows 本次允許的本機連接埠    ","Windows ports allowed this session    ") + pane.info.targets
                : pane.info.failed ? pane.status(5)
                : pane.info.granted ? d.t("等待端口清单…","等候連接埠清單…","Waiting for port list…")
                : d.t("请在 Windows 核对连接时勾选「指定端口转发」，用英文逗号分隔允许访问的本机端口。","請在 Windows 確認連線時勾選「指定連接埠轉送」，以英文逗號分隔允許的本機連接埠。","When approving the connection, select TCP forwarding on Windows and list allowed local ports separated by commas.")
        }
        RowLayout {
            Layout.fillWidth: true; enabled: pane.info.ready
            ZInput { id: titleInput; d: pane.d; Layout.fillWidth: true; maximumLength: 48
                placeholderText: d.t("规则名称","規則名稱","Rule name"); objectName: "portName" }
            ZInput { id: local; d: pane.d; Layout.preferredWidth: 104; placeholderText: "Mac"; code: true; maximumLength: 5
                validator: RegularExpressionValidator { regularExpression: /[1-9][0-9]{0,4}/ } }
            ZText { d: pane.d; muted: true; text: "→" }
            ZInput { id: target; objectName: "targetPort"; d: pane.d; Layout.preferredWidth: 104; placeholderText: "Windows"; code: true; maximumLength: 5
                validator: RegularExpressionValidator { regularExpression: /[1-9][0-9]{0,4}/ }
                onAccepted: pane.add() }
            ZButton { d: pane.d; primary: true; objectName: "addPortRule"; enabled: pane.canAdd; text: d.t("添加","新增","Add"); onClicked: pane.add() }
        }
        ZText { d: pane.d; Layout.fillWidth: true; visible: pane.targetDenied || Number(local.text) > 65535
            wrap: true; color: d.warning; px: 12; objectName: "portWarning"
            text: pane.targetDenied
                ? d.t("Windows 未授权此端口，请使用上方列出的端口。","Windows 未授權此連接埠，請使用上方列出的連接埠。","Windows did not allow this port. Choose a port listed above.")
                : d.t("Mac 端口须在 1 到 65535 之间。","Mac 連接埠須介於 1 和 65535 之間。","The Mac port must be between 1 and 65535.") }
        ZText { d: pane.d; Layout.fillWidth: true; muted: true; wrap: true; px: 12
            text: pane.info.ready && !pane.info.remember
                ? d.t("本次规则仅供本机程序连接，撤权或断开后清除。已保存的设备规则不受影响。",
                      "本次規則只供本機程式連線，撤權或中斷後清除。已儲存的裝置規則不受影響。",
                      "Only local apps can connect. These rules are cleared on revocation or disconnect. Saved device rules stay unchanged.")
                : d.t("仅供本机程序连接。关闭画面后继续，撤权或断开后停止，原连接不恢复。","只供本機程式連線。關閉畫面仍可用，撤權或中斷後停止，不恢復舊連線。","Only local apps can connect. Forwarding continues when views close. Revocation or disconnect closes all connections.") }
    }
    Repeater {
        model: pane.info.rules.length
        Box {
            id: rule
            required property int index
            readonly property var item: pane.info.rules[index] ?? ({})
            d: pane.d; gap: 7
            RowLayout {
                ZText { d: pane.d; Layout.fillWidth: true; strong: true; px: 15; text: rule.item.name ?? "" }
                ZText { d: pane.d; font.family: "Menlo"; text: "Mac " + rule.item.local + "  →  Windows " + rule.item.target }
            }
            RowLayout {
                ZText { d: pane.d; wrap: true; Layout.fillWidth: true
                    color: rule.item.status > 1 ? d.warning : rule.item.on ? d.success : d.quiet
                    text: !rule.item.allowed && pane.info.ready ? pane.status(3) : pane.status(rule.item.status ?? 0) }
                ZButton { d: pane.d; enabled: !!rule.item.allowed; primary: !rule.item.on
                    text: rule.item.on ? d.t("停止","停止","Stop") : d.t("启动","啟動","Start")
                    onClicked: pane.api.changePort(rule.item.local,rule.item.on ? "stop" : "start") }
                ZButton { d: pane.d; enabled: !rule.item.on; text: d.t("移除","移除","Remove")
                    onClicked: pane.api.changePort(rule.item.local,"remove") }
            }
            ZText { d: pane.d; visible: !!rule.item.on; muted: true; px: 12; Layout.fillWidth: true; wrap: true
                text: d.t("当前 / 累计连接   ","目前 / 累計連線   ","Active / total   ") + rule.item.active + " / " + rule.item.total +
                      "     ↑ " + rule.item.sent + " B    ↓ " + rule.item.received + " B" }
            ZToggle { d: pane.d; Layout.fillWidth: true; on: !!rule.item.automatic
                visible: pane.info.remember; enabled: !!rule.item.allowed || on
                text: d.t("此设备再次授权后自动启动","此裝置再次授權後自動啟動","Start on this device after fresh approval")
                onUpdateValue: value => pane.api.changePort(rule.item.local,value ? "automatic" : "manual") }
        }
    }
}
