pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

PageFlow {
    id: center
    readonly property Design ui: d
    readonly property var s: ui.session
    readonly property int status: s.agentStatus
    readonly property bool editable: !s.busy && !s.server.active
    readonly property var peers: s.devices.filter(item => item.personal && item.grants)
    readonly property var statuses: [
        ui.t("单次交接已结束","單次交接已結束","Handoff ended"),
        ui.t("等待指定 Agent 连接","等候指定 Agent 連線","Waiting for the designated agent"),
        ui.t("Agent 正在后台连接","Agent 正在背景連線","Agent connected in background")
    ]
    property var events: []
    property bool initialized: false
    signal editScope()
    signal review(var device)
    signal accessSettings()
    function logStatus() {
        events = [{state: status, time: Qt.formatTime(new Date(), "hh:mm:ss")}].concat(events.slice(0,39))
    }
    Component.onCompleted: { initialized = true; if (status) logStatus() }
    onStatusChanged: if (initialized) logStatus()

    AgentTabs {
        id: tabs; d: center.ui
        onCurrentChanged: { center.cancelFlick(); center.contentY = 0 }
    }
    Box {
        d: center.ui; visible: tabs.current === "session"
        PanelTitle {
            d: center.ui; glyph: "agent"
            text: center.status ? center.statuses[center.status] : d.t("单次交接","單次交接","One-time handoff")
            hint: center.status ? "" : d.t("空闲","閒置","Idle")
        }
        ZText {
            d: center.ui; muted: true; wrap: true; Layout.fillWidth: true
            text: center.status === 2
                ? d.t("可随时结束后台连接。本机键鼠优先。","可隨時結束背景連線。本機鍵鼠優先。","End this session at any time. Local keyboard and mouse take priority.")
                : d.t("在 Mac 端的「会话与客户端」创建单次配置。配置只对指定设备有效，15 分钟内可用一次。","在 Mac 端的「連線與用戶端」建立單次設定。設定只對指定裝置有效，15 分鐘內可用一次。","Create a one-time configuration on Mac under Session & clients. It is device-specific and valid once within 15 minutes.")
        }
        ZButton {
            d: center.ui; visible: !!center.status; danger: true
            text: center.status === 2 ? d.t("结束后台连接","結束背景連線","End background session") : d.t("撤销交接","撤銷交接","Revoke handoff")
            onClicked: if (center.s.agentStatus) center.s.cancelAgentInvitation()
        }
        ZButton {
            d: center.ui; visible: !center.status; small: true; glyph: "plus"
            text: d.t("从 Windows 添加 MCP 客户端","從 Windows 新增 MCP 用戶端","Add MCP client from Windows")
            onClicked: d.unavailable(text)
        }
    }
    Box {
        d: center.ui; visible: tabs.current !== "history"
        PanelTitle { d: center.ui; glyph: "grid"; text: d.t("应用范围","應用程式範圍","App access") }
        ZText {
            d: center.ui; Layout.fillWidth: true; wrap: true
            text: d.t("允许查询 %1 项   ·   允许截图 %2 项","允許查詢 %1 項   ·   允許截圖 %2 項","Inspect %1   ·   Capture %2").arg(center.s.local.inspect).arg(center.s.local.screenshots)
        }
        ZText {
            d: center.ui; Layout.fillWidth: true; wrap: true; muted: true; px: 12
            text: center.editable ? d.t("仅开放选定应用。连接时还需核对设备和操作权限。","僅開放選定應用程式。連線時仍需核對裝置與操作權限。","Only selected apps are available. Device and action permissions also apply.")
                : center.s.server.active ? d.t("退出账号后可修改应用范围。","登出帳號後可修改應用程式範圍。","Sign out to edit app access.")
                : d.t("暂停接入或结束共享后可修改应用范围。","暫停連線或結束分享後可修改應用程式範圍。","Pause access or end sharing to edit app access.")
        }
        ZButton {
            objectName: "agentScopeButton"; d: center.ui; primary: true; enabled: center.editable; glyph: "prefs"
            text: d.t("管理应用范围","管理應用程式範圍","Manage apps")
            onClicked: center.editScope()
        }
    }
    Box {
        d: center.ui; visible: tabs.current === "access"
        PanelTitle { d: center.ui; glyph: "shield"; text: d.t("自动化访问","自動化存取","Automation access"); hint: String(center.peers.length) }
        ZText {
            d: center.ui; wrap: true; Layout.fillWidth: true; muted: true
            text: center.peers.length
                ? d.t("仅对选定的受信任设备生效。修改权限会结束该设备当前的连接。","僅對選定的受信任裝置生效。修改權限將結束該裝置目前的連線。","Applies only to selected trusted devices. Changing access ends that device’s current connection.")
                : d.t("配对自己的 Mac 后，可在这里选择允许访问的设备。","配對自己的 Mac 後，可在這裡選擇允許存取的裝置。","Pair your own Mac to manage access here.")
        }
        Repeater {
            model: center.peers
            RowLayout {
                id: peer
                required property var modelData
                Layout.fillWidth: true
                ZText { d: center.ui; Layout.fillWidth: true; text: peer.modelData.name }
                ZText {
                    d: center.ui; color: peer.modelData.agentAllowed ? d.success : d.quiet
                    text: peer.modelData.agentAllowed ? d.t("已允许","已允許","Allowed") : d.t("未授权","未授權","Not allowed")
                }
                ZButton {
                    d: center.ui; enabled: center.s.canReview; small: true; glyph: "shield"
                    text: d.t("管理","管理","Manage"); onClicked: center.review(peer.modelData)
                }
            }
        }
        ZButton {
            d: center.ui; small: true; text: d.t("接入设置","接入設定","Access settings")
            onClicked: center.accessSettings()
        }
    }
    Box {
        d: center.ui; visible: tabs.current === "history"
        PanelTitle { d: center.ui; glyph: "time"; text: d.t("单次交接记录","單次交接記錄","Handoff history"); hint: d.t("本次运行 · 40 条","本次執行 · 40 筆","This run · last 40") }
        ZText { d: center.ui; muted: true; visible: !center.events.length; text: d.t("暂无交接记录","尚無交接記錄","No handoffs yet") }
        Repeater {
            model: center.events
            ZText {
                required property var modelData
                d: center.ui; Layout.fillWidth: true; wrap: true
                text: modelData.time + "   " + center.statuses[modelData.state]
            }
        }
    }
}

