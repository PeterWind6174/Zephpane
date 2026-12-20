pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

PageFlow {
    id: center
    readonly property Design ui: d
    readonly property var s: ui.session
    readonly property bool permitted: ui.allowed(16)
    readonly property var eligible: ui.appCatalog.rows.filter(row => row.open && row.inspectable)
    property var picked: []
    property bool limited: true
    property bool allowInput: false
    property bool allowCapture: false
    property string configKey: ""
    signal toast(string message)
    function resetTicket() {
        client.clear()
        limited = true
        picked = []
        allowInput = false
        allowCapture = false
    }
    function issue() {
        const selected = eligible.filter(row => picked.includes(row.uid))
        if (limited && (!selected.length || selected.length !== picked.length)) {
            toast(ui.t("窗口范围已变化，请重新选择","視窗範圍已變更，請重新選取","Window list changed. Select your scope again."))
            return
        }
        configKey = s.enableAgent(client.text.trim(), allowInput, allowCapture, limited ? selected.map(row => row.id) : [])
        if (!configKey) {
            toast(ui.t("未能授权，请检查权限和客户端数量","無法授權，請檢查權限與用戶端數量","Check permissions and the number of clients."))
            return
        }
        resetTicket()
        toast(ui.t("已创建本次会话配置","已建立本次連線設定","Session configuration created"))
    }
    onPermittedChanged: if (!permitted) resetTicket()

    Box {
        d: center.ui
        RowLayout {
            PanelTitle {
                d: center.ui; glyph: "shield"
                text: center.s.singleAgent ? d.t("单次 Agent 连接","單次 Agent 連線","One-time agent connection")
                    : center.permitted ? center.s.deviceName : d.t("Windows 未授权 Agent","Windows 尚未授權 Agent","Agent access is off")
            }
            ZButton {
                d: center.ui; visible: center.permitted || center.s.singleAgent
                text: center.s.agentsPaused ? d.t("恢复 Agent","恢復 Agent","Resume agents") : d.t("暂停全部","全部暫停","Pause all")
                glyph: center.s.agentsPaused ? "play" : "pause"
                onClicked: center.s.pauseAgents(!center.s.agentsPaused)
            }
        }
        ZText {
            d: center.ui; Layout.fillWidth: true; wrap: true; muted: true
            text: center.s.singleAgent
                ? (center.s.connected ? d.t("后台连接中。只允许已授权的窗口操作。结束连接会撤销此配置。","背景連線中。只允許已授權的視窗操作。結束連線會撤銷此設定。","Connected in the background. Only approved windows are available. Ending the session revokes the ticket.")
                                     : d.t("本次配置仅限这台设备。15 分钟内可连接一次，到期自动结束。","本次設定僅限這部裝置。15 分鐘內可連線一次，到期自動結束。","This PC only. One use within 15 minutes. The session ends at expiry."))
                : center.permitted
                ? d.t("Agent 可查询 Windows 放行的窗口。截图和操作需单独授权。本机操作始终优先。","Agent 可查詢 Windows 允許的視窗。螢幕截圖與操作須另行授權。本機操作優先。","Agents can inspect windows allowed by Windows. Control and capture require separate grants. Local input takes priority.")
                : d.t("连接时在 Windows 允许查询，并为指定应用开通权限。随后可使用 Mac 辅助功能或为 MCP 客户端创建配置。","連線時在 Windows 允許查詢並指定應用程式。之後可使用 Mac 輔助使用或建立 MCP 用戶端設定。","When pairing, allow inspection on Windows and choose the permitted apps. Then use Mac Accessibility or issue a local MCP configuration.")
        }
        RowLayout {
            visible: center.permitted
            ZText { d: center.ui; Layout.fillWidth: true; strong: true; color: center.s.agentsPaused ? d.warning : d.success
                text: center.s.agentsPaused ? d.t("已暂停","已暫停","Paused") : (center.s.currentAction || d.t("空闲","閒置","Idle")) }
            ZButton {
                d: center.ui; visible: d.allowed(128) && !center.s.singleAgent; small: true
                text: center.s.inBackground ? d.t("显示画面并接管","顯示畫面並接管","Show & take over") : d.t("仅后台运行","只在背景執行","Run in background")
                glyph: center.s.inBackground ? "play" : "pc"
                onClicked: { if (center.s.inBackground) center.s.pauseAgents(true); center.s.setBackground(!center.s.inBackground) }
            }
        }
    }
    Box {
        d: center.ui
        visible: center.s.clients.length > 0
        PanelTitle { d: center.ui; glyph: "agent"; text: d.t("已授权的 MCP 客户端","已授權的 MCP 用戶端","Authorized MCP clients"); hint: center.s.clients.length + " / 8" }
        Repeater {
            model: center.s.clients
            ColumnLayout {
                id: ticket
                required property var modelData
                Layout.fillWidth: true
                RowLayout {
                    ColumnLayout {
                        Layout.fillWidth: true; spacing: 3
                        ZText { d: center.ui; text: ticket.modelData.label; strong: true; Layout.fillWidth: true }
                        ZText {
                            d: center.ui; Layout.fillWidth: true; wrap: true; muted: true; px: 12
                            text: (ticket.modelData.scope ? ticket.modelData.scope + d.t(" 个窗口"," 個視窗"," windows") : d.t("所有已放行窗口","所有已允許視窗","All approved windows"))
                                + (ticket.modelData.input ? d.t(" · 操作"," · 操作"," · Input") : "")
                                + (ticket.modelData.capture ? d.t(" · 截图"," · 截圖"," · Capture") : "")
                        }
                    }
                    ZButton {
                        d: center.ui; text: d.t("配置","設定","Config"); small: true
                        onClicked: center.configKey = center.configKey === ticket.modelData.key ? "" : ticket.modelData.key
                    }
                    ZButton {
                        d: center.ui; danger: true; small: true; text: d.t("撤权","撤權","Revoke")
                        onClicked: center.s.disableAgent(ticket.modelData.key)
                    }
                }
                RowLayout {
                    visible: center.configKey === ticket.modelData.key
                    ZInput { d: center.ui; code: true; readOnly: true; text: ticket.modelData.configuration; Layout.fillWidth: true; placeholderText: "MCP JSON" }
                    ZButton {
                        d: center.ui; glyph: "copy"; hint: d.t("复制 MCP 配置","複製 MCP 設定","Copy MCP configuration")
                        onClicked: {
                            center.ui.shell.copyText(ticket.modelData.configuration)
                            center.toast(d.t("已复制配置，请只交给可信客户端","已複製設定，請僅提供給可信任的用戶端","Copied. Share only with a trusted client."))
                        }
                    }
                }
            }
        }
    }
    Box {
        d: center.ui; visible: center.permitted && !center.s.singleAgent
        PanelTitle { d: center.ui; glyph: "plus"; text: d.t("添加 MCP 客户端","新增 MCP 用戶端","Add MCP client") }
        ZText {
            d: center.ui; muted: true; px: 12; wrap: true; Layout.fillWidth: true
            text: d.t("名称仅供辨认。同一 Mac 用户下能读取票据的程序可行使该权限。断开后自动失效。","名稱僅供辨識。同一 Mac 使用者下可讀取票證的程式可使用該權限。中斷後失效。","Labels are for reference. Programs under this Mac user that can read a ticket can use its permissions. Tickets expire on disconnect.")
        }
        ZInput { id: client; d: center.ui; maximumLength: 60; Layout.fillWidth: true; placeholderText: d.t("客户端名称","用戶端名稱","Client label") }
        ZChoice {
            d: center.ui; current: center.limited
            options: [[true,d.t("选定窗口","選取的視窗","Selected windows")],[false,d.t("所有已放行窗口","所有已允許視窗","All approved windows")]]
            onPicked: value => center.limited = value
        }
        ZText {
            d: center.ui; visible: center.limited; px: 12; muted: true; Layout.fillWidth: true; wrap: true
            text: center.eligible.length ? d.t("切换视图时，限定窗口的票据自动失效。","切換檢視時，限定視窗的票證會失效。","Window-specific tickets expire when switching views.")
                : d.t("在融合模式中选择已放行的窗口，或使用 Windows 设定的完整范围。","請在融合模式選取已允許的視窗，或使用 Windows 設定的完整範圍。","Select windows in Fusion or use the full scope approved on Windows.")
        }
        Repeater {
            model: center.limited ? center.eligible : []
            ZToggle {
                required property var modelData
                d: center.ui; Layout.fillWidth: true; text: modelData.title
                on: center.picked.includes(modelData.uid)
                onUpdateValue: v => center.picked = v ? center.picked.concat([modelData.uid]) : center.picked.filter(k => k !== modelData.uid)
            }
        }
        ZToggle { objectName: "clientCapture"; d: center.ui; enabled: d.allowed(32); Layout.fillWidth: true; text: d.t("允许窗口截图","允許視窗截圖","Allow window capture"); on: center.allowCapture; onUpdateValue: v => center.allowCapture = v }
        ZToggle { d: center.ui; enabled: d.allowed(64); Layout.fillWidth: true; text: d.t("允许操作和输入","允許操作與輸入","Allow actions and input"); on: center.allowInput; onUpdateValue: v => center.allowInput = v }
        ZButton {
            d: center.ui; primary: true; glyph: "shield"; text: d.t("授权本次会话","授權本次連線","Authorize for this session")
            enabled: center.permitted && !center.s.agentsPaused && !!client.text.trim() && (!center.limited || !!center.picked.length) && center.s.clients.length < 8
            onClicked: center.issue()
        }
        ZText {
            d: center.ui; visible: center.s.canHandOff; wrap: true; muted: true; Layout.fillWidth: true
            text: d.t("单次交接会结束当前控制并撤销原客户端。选择「所有已放行窗口」后，可为这台设备创建一份 15 分钟的后台连接配置。","單次交接會結束目前控制並撤銷原用戶端。選擇「所有已允許視窗」後，可為這部裝置建立 15 分鐘的背景連線設定。","Handoff ends this session and revokes current clients. Select All approved windows for one background connection to this PC, lasting up to 15 minutes.")
        }
        ZButton {
            objectName: "handOffAgent"; d: center.ui; visible: center.s.canHandOff
            text: d.t("结束控制并创建单次连接","結束控制並建立單次連線","End control and issue one connection")
            enabled: !center.limited && !!client.text.trim()
            onClicked: {
                const token = center.s.handOffAgent(client.text, center.allowInput, center.allowCapture)
                if (!token) {
                    center.toast(d.t("未能创建，请核对本机和 Windows 授权","未能建立，請核對本機和 Windows 授權","Check this Mac and Windows permissions."))
                    return
                }
                center.configKey = token
                center.resetTicket()
            }
        }
    }
    Box {
        d: center.ui
        PanelTitle { d: center.ui; glyph: "grid"; text: d.t("Mac 辅助功能","Mac 輔助使用","Mac Accessibility") }
        ZToggle {
            d: center.ui; Layout.fillWidth: true
            text: d.t("向辅助功能提供融合窗口的控件","提供融合視窗的控制項","Expose Fusion controls to Accessibility")
            caption: d.t("只提供 Windows 授权的内容。此设置对获得系统辅助功能权限的应用生效。","僅提供 Windows 授權內容。此設定適用於擁有系統輔助使用權限的應用程式。","Applies to apps with system Accessibility permission. Only Windows-approved content is available.")
            on: d.pref.axEnabled; onUpdateValue: v => center.s.setPreference("axEnabled", v)
        }
        ZToggle {
            d: center.ui; Layout.fillWidth: true; enabled: d.pref.axEnabled
            text: d.t("允许辅助功能执行操作","允許輔助使用執行操作","Allow Accessibility actions")
            on: d.pref.axInput; onUpdateValue: v => center.s.setPreference("axInput", v)
        }
    }
    Box {
        d: center.ui
        PanelTitle { d: center.ui; glyph: "time"; text: d.t("最近活动","最近活動","Recent activity"); hint: d.t("仅本机 · 40 条","僅本機 · 40 筆","Local · last 40") }
        ZText { d: center.ui; visible: !center.s.activity.length; muted: true; text: d.t("暂无操作记录","尚無操作記錄","No actions yet") }
        Repeater {
            model: center.s.activity
            ZText { required property string modelData; d: center.ui; text: modelData; px: 12; font.family: "Menlo"; Layout.fillWidth: true }
        }
    }
}
