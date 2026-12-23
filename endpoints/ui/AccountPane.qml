pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

ColumnLayout {
    id: account
    objectName: "accountPane"
    required property Design d
    readonly property var s: d.session
    readonly property var dataView: s.account || ({})
    readonly property bool online: dataView.state === "online"
    readonly property bool available: online && !dataView.submitting
    readonly property var devices: online ? s.deviceHome.remote || [] : []
    // Rebuild rows for an identity or consent change. An online/offline
    // update must keep the chosen path and view. DeviceButton cancels an
    // in-flight press when its route changes or becomes unavailable.
    readonly property string actions: JSON.stringify(devices.map(m => [
        dataView.device, dataView.extended, m.device, m.public_key, m.binding,
        m.state, m.trusted, m.canInput, m.canPersonal, m.canPairAgain, m.canUpgradeHd, m.view, m.validUntil, m.extraAccess, m.savedViews,
        m.lan ? [m.lan.key, m.lan.canInput, m.lan.personal, m.lan.validUntil, m.lan.extraAccess, m.lan.savedViews] : []
    ]))
    property string candidate: ""
    property string details: ""
    property bool assisting: false
    property bool assistExtended: false
    property int assistRevision: 0
    function resetAssistScope() {
        assistExtended = false
        ++assistRevision
    }
    spacing: 11
    Layout.fillWidth: true
    onVisibleChanged: if (!visible) { assisting = false; code.text = ""; candidate = ""; details = "" }
    onOnlineChanged: if (!online) assisting = false
    onDataViewChanged: candidate = ""

    component DeviceButton: ZButton {
        required property string target
        property string pressedTarget: ""
        signal chosen()
        d: account.d
        onTargetChanged: pressedTarget = ""
        onEnabledChanged: if (!enabled) pressedTarget = ""
        onVisibleChanged: if (!visible) pressedTarget = ""
        onPressed: pressedTarget = target
        onCanceled: pressedTarget = ""
        onClicked: {
            const stillCurrent = visible && enabled && account.available && target && pressedTarget === target
            pressedTarget = ""
            if (stillCurrent) chosen()
        }
    }

    ZText {
        objectName: "accountHistoryHint"
        d: account.d; wrap: true; muted: true; px: 12; Layout.fillWidth: true
        visible: !d.pref.rememberDevices && (!account.s.busy || account.available)
        text: d.t("本机已关闭设备记录，连接时需要双方确认。要直接连接，请在设置中打开「保存最近连接的设备」。",
                  "本機已關閉裝置記錄，連線時需要雙方確認。若要直接連線，請在設定開啟「儲存最近連線的裝置」。",
                  "Device history is off. Turn on “Remember recent devices” in Settings for direct access to paired PCs.")
    }
    ServiceLogin { d: account.d; target: account.s; visible: !account.s.busy }
    ServiceSummary { d: account.d; target: account.s; info: account.dataView; visible: account.online }
    ZText {
        d: account.d; visible: !!account.dataView.key && (!account.online || !!account.candidate); wrap: true; Layout.fillWidth: true; px: 12
        text: "Mac   ·   " + (account.dataView.key || ""); font.family: "Menlo"
    }
    ZText {
        objectName: "noAccountDevices"
        d: account.d; muted: true; wrap: true; Layout.fillWidth: true
        visible: account.online && !account.devices.some(pc => pc.device !== account.dataView.device && pc.state !== "revoked")
        text: d.t("还没有 Windows 电脑。请在电脑上登录同一个账号。","還沒有 Windows 電腦。請在電腦上登入同一個帳號。","No PCs yet. Sign in with this account on your Windows PC.")
    }
    Repeater {
        model: JSON.parse(account.actions)
        delegate: ColumnLayout {
            id: row
            required property int index
            readonly property var modelData: account.devices[index] || ({
                device: "", name: "", state: "revoked", public_key: "", online: false
            })
            readonly property bool pending: modelData.state === "pending"
            readonly property var lan: modelData.lan || ({})
            property string path: "auto"
            readonly property bool useLocal: !!lan.key && (path === "lan" ||
                (path === "auto" && lan.online && lan.direct &&
                 (lan.canInput || !modelData.online || !modelData.canInput)))
            readonly property bool actionable: (useLocal ? !!lan.direct : !!modelData.online) &&
                                                !modelData.paused && modelData.state === "active"
            readonly property bool canControl: useLocal ? !!lan.canInput : !!modelData.canInput
            readonly property string destination: identity + "/" + (useLocal ? lan.key : "service") + "/" + preferred
            readonly property string identity: modelData.device + "/" + modelData.public_key
            readonly property bool expanded: account.details === identity
            property string chosenView: ""
            readonly property var availableViews: account.d.connectionViews(useLocal ? lan : modelData)
            readonly property string preferred: account.d.initialView(availableViews, chosenView, modelData, personal)
            readonly property string alternate: preferred === "desktop" ? "standard" : "desktop"
            readonly property bool quickViews: personal && canControl && actionable
            readonly property bool pairAgain: !useLocal && !!modelData.canPairAgain
            readonly property bool personal: useLocal ? !!lan.personal : !!modelData.canPersonal && !pairAgain
            readonly property bool hdUpgrade: !useLocal && !!modelData.canUpgradeHd && preferred === "hd"
            readonly property bool hdRequested: !personal && preferred === "hd" && (useLocal || hdUpgrade || !!account.dataView.extended)
            function toggleDetails() {
                account.details = expanded ? "" : identity
            }
            function request(watch: bool, fresh: bool) {
                account.s.connectHome(modelData.binding || "", lan.key || "",
                                      path === "auto" && !fresh ? "auto" : useLocal ? "lan" : "service", watch, preferred, fresh)
            }
            function requestPairing(watch: bool) {
                account.s.accountCommand({op:"connect", host:modelData.device, key:modelData.public_key,
                                          pairAgain:modelData.binding, view:preferred, watch:watch})
            }
            visible: modelData.device !== account.dataView.device && modelData.state !== "revoked"
            Layout.fillWidth: true; spacing: 6
            DeviceRow {
                d: account.d; objectName: "accountDevice" + row.index
                interactive: !row.pending
                online: row.actionable && (!row.useLocal || !!row.lan.online)
                onActivated: row.toggleDetails()
                title: row.modelData.label || row.modelData.name
                nameTag: row.modelData.nameTag || ""
                subtitle: row.pending ? d.t("等待批准","等候核准","Pending approval")
                        : row.modelData.paused ? d.t("已暂停接入","已暫停接入","Paused")
                        : !row.actionable ? d.t("离线","離線","Offline")
                        : row.pairAgain ? d.t("在线 · 上次授权已失效","上線 · 上次授權已失效","Online · Previous access ended")
                        : row.useLocal ? (row.lan.online ? d.t("局域网在线","區域網路上線","LAN online") : d.t("局域网 · 上次地址","區域網路 · 上次位址","LAN · last address")) +
                            (row.canControl ? d.t(" · 已配对"," · 已配對"," · Paired") : d.t(" · 仅观看"," · 僅觀看"," · View only"))
                        : row.personal && row.canControl ? d.t("在线 · 我的设备","上線 · 我的裝置","Online · My device")
                        : !row.modelData.trusted ? d.t("在线 · 需双方确认","上線 · 需雙方確認","Online · Approval required")
                        : row.modelData.canInput ? d.t("在线 · 已配对","上線 · 已配對","Online · Paired")
                        : d.t("在线 · 仅观看","上線 · 僅觀看","Online · View only")
                ZButton {
                    d: account.d; small: true; visible: !row.pending
                    text: row.quickViews ? "" : row.expanded ? d.t("收起","收合","Less")
                        : row.pairAgain && row.actionable ? d.t("重新配对","重新配對","Pair again")
                        : d.t("详情","詳細資料","Details")
                    glyph: row.quickViews ? (row.expanded ? "down" : "info") : ""
                    hint: d.t("设备详情","裝置詳細資料","Device details")
                    onClicked: row.toggleDetails()
                }
                DeviceButton {
                    objectName: "accountWatch" + row.index
                    target: "watch/" + row.destination
                    visible: row.actionable && !row.pairAgain; small: true; primary: !row.canControl
                    enabled: account.available && row.actionable
                    text: d.t("仅观看","僅觀看","View only")
                    onChosen: row.request(true, false)
                }
                DeviceButton {
                    objectName: "accountAlternate" + row.index
                    target: "connect/" + row.identity + "/" + (row.useLocal ? row.lan.key : "service") + "/" + row.alternate
                    visible: row.quickViews && row.availableViews.indexOf(row.alternate) >= 0
                    small: true
                    enabled: account.available && visible
                    text: d.viewAction(row.alternate)
                    onChosen: account.s.connectHome(row.modelData.binding || "", row.lan.key || "",
                                                     row.path === "auto" ? "auto" : row.useLocal ? "lan" : "service", false, row.alternate, false)
                }
                DeviceButton {
                    objectName: "accountChoose" + row.index
                    target: (row.pending ? "review/" : "connect/") + row.destination
                    small: true; primary: row.actionable && row.canControl
                    visible: row.pending || (row.actionable && !row.pairAgain)
                    text: row.pending ? d.t("核对身份","核對身分","Verify")
                        : row.personal && !row.canControl ? d.t("申请本次控制","申請本次控制","Request control once")
                        : !row.canControl || row.hdRequested ? d.t("申请控制","申請控制","Request control")
                        : row.quickViews ? d.viewAction(row.preferred) : d.t("控制","控制","Control")
                    enabled: account.available && (row.pending || row.actionable)
                    onChosen: {
                        if (row.pending) account.candidate = row.identity
                        else row.request(false, false)
                    }
                }
            }
            ZText {
                d: account.d; muted: true; wrap: true; px: 12; Layout.fillWidth: true
                visible: row.actionable && row.personal && !row.canControl
                text: d.t("这台设备已限制为仅观看。本次控制需要在 Windows 确认，不会改变已保存的权限。",
                          "這部裝置已限制為僅觀看。本次控制需要在 Windows 確認，不會變更已儲存的權限。",
                          "This device is view-only. Control requires approval on Windows for this session. Saved access won’t change.")
            }
            ZText { d: account.d; visible: row.pending || (row.expanded && !row.personal); wrap: true; px: 11; font.family: "Menlo"; muted: true; Layout.fillWidth: true; text: row.modelData.public_key }
            ZText {
                d: account.d; muted: true; wrap: true; px: 12; Layout.fillWidth: true
                visible: row.expanded && !!row.modelData.trusted
                text: d.t("自建服务   ","自建服務   ","Server   ") + d.trustLabel(row.modelData.validUntil || 0) +
                      (row.modelData.extraAccess ? "  ·  " + d.savedExtras(row.modelData.extraAccess) : "")
            }
            ZText {
                d: account.d; visible: row.expanded && !!row.lan.key
                wrap: true; muted: true; px: 12; Layout.fillWidth: true
                text: d.t("局域网   ","區域網路   ","LAN   ") + d.trustLabel(row.lan.validUntil || 0) +
                      (row.lan.extraAccess ? "  ·  " + d.savedExtras(row.lan.extraAccess) : "") +
                      (row.lan.canInput ? "" : d.t("  ·  仅观看","  ·  僅觀看","  ·  View only"))
            }
            ZChoice {
                objectName: "accountRoute" + row.index
                visible: row.expanded && !!row.lan.key
                d: account.d; current: row.path
                options: [["auto",d.t("自动","自動","Auto")],
                          ["lan",d.t("局域网","區域網路","LAN")],
                          ["service",d.t("自建服务","自建服務","Server")]]
                onPicked: value => row.path = value
            }
            ZText {
                d: account.d; wrap: true; px: 12; muted: true; Layout.fillWidth: true
                visible: row.expanded && !!text
                text: (row.modelData.last ? d.t("上次连接 ","上次連線 ","Last connected ") +
                      Qt.formatDateTime(new Date(row.modelData.last), "yyyy/MM/dd hh:mm") : "") +
                      (!row.actionable && row.modelData.lastSeen ? (row.modelData.last ? "   ·   " : "") +
                        d.t("上次在线 ","上次上線 ","Last seen ") +
                        Qt.formatDateTime(new Date(row.modelData.lastSeen), "MM/dd hh:mm") : "")
            }
            RowLayout {
                visible: row.expanded && !!row.modelData.binding && account.d.pref.rememberDevices
                ZInput {
                    id: aliasField; d: account.d; maximumLength: 48; Layout.fillWidth: true
                    placeholderText: row.modelData.label || row.modelData.name
                    function rename() {
                        const name = text.trim()
                        if (!name) return
                        clear()
                        account.s.editDevice(row.modelData.binding, name, !!row.modelData.pinned)
                    }
                    onAccepted: rename()
                    Keys.onEscapePressed: clear()
                }
                ZButton {
                    d: account.d; small: true; enabled: !!aliasField.text.trim()
                    text: d.t("重命名","重新命名","Rename")
                    onClicked: aliasField.rename()
                }
                ZButton {
                    d: account.d; glyph: "pin"; small: true; selected: !!row.modelData.pinned; quiet: true
                    hint: selected ? d.t("取消固定","取消釘選","Unpin") : d.t("固定设备","釘選裝置","Pin")
                    onClicked: account.s.editDevice(row.modelData.binding, "", !row.modelData.pinned)
                }
            }
            RowLayout {
                visible: row.expanded && row.actionable && row.pairAgain
                ZText {
                    d: account.d; wrap: true; Layout.fillWidth: true; px: 12
                    text: d.t("请在两端核对代码。由 Windows 决定是否记住新授权。",
                              "請在兩端核對代碼。由 Windows 決定是否記住新授權。",
                              "Compare the codes on both devices. Choose on Windows whether to remember this pairing.")
                }
                DeviceButton {
                    objectName: "accountPairWatch" + row.index
                    target: "pair-watch/" + row.destination + "/" + row.modelData.binding
                    enabled: account.available && row.actionable && row.pairAgain
                    text: d.t("仅观看","僅觀看","View only")
                    onChosen: row.requestPairing(true)
                }
                DeviceButton {
                    objectName: "accountPairControl" + row.index; primary: true
                    target: "pair-control/" + row.destination + "/" + row.modelData.binding
                    enabled: account.available && row.actionable && row.pairAgain
                    text: d.t("申请控制","申請控制","Request control")
                    onChosen: row.requestPairing(false)
                }
            }
            RowLayout {
                visible: row.expanded && row.actionable && !row.pairAgain
                ZChoice {
                    objectName: "accountView" + row.index
                    d: account.d; current: row.preferred
                    options: d.viewChoices(row.availableViews)
                    onPicked: value => row.chosenView = value
                }
                Item { Layout.fillWidth: true }
                DeviceButton {
                    target: "fresh/" + row.destination; small: true
                    objectName: "accountFresh" + row.index
                    visible: !row.personal && (row.useLocal || !!account.dataView.extended) && !!row.modelData.trusted
                    text: d.t("申请本次扩展","申請本次擴充","Request more access")
                    enabled: account.available && row.actionable
                    onChosen: row.request(false, true)
                }
            }
            ZText {
                d: account.d; wrap: true; muted: true; px: 12; Layout.fillWidth: true
                visible: row.expanded && row.actionable && !row.personal &&
                         (row.preferred === "hd" || (row.preferred === "standard" && row.modelData.view === "hd"))
                text: row.preferred !== "hd" ? d.previousHd : row.hdUpgrade
                    ? d.t("旧版配对需要在 Windows 确认一次。设为「我的设备」后可直接使用高清融合和隐私屏。仅观看时使用标准融合。",
                          "舊版配對需要在 Windows 確認一次。設為「我的裝置」後可直接使用高畫質融合與隱私螢幕。僅檢視時使用標準融合。",
                          "Confirm once on Windows to use HD Fusion and the privacy screen with this older pairing. View only uses standard Fusion.")
                    : !row.useLocal && !account.dataView.extended
                    ? d.t("当前登录仅允许办公权限，将使用标准融合。需要高清融合时，请重新登录并允许申请扩展权限。",
                          "目前登入僅允許辦公權限，將使用標準融合。需要高畫質融合時，請重新登入並允許申請擴充權限。",
                          "This sign-in allows office access only. Sign in with extended access to request HD fusion.")
                    : d.t("移动至高清屏需在 Windows 单独确认，未授权时使用标准融合。",
                          "移至高畫質螢幕需在 Windows 另行確認，未授權時使用標準融合。",
                          "Moving to the HD display requires separate approval on Windows. Otherwise, standard fusion is used.")
            }
            RowLayout {
                visible: account.available && row.pending && account.candidate === row.identity
                ZButton { d: account.d; text: d.t("取消","取消","Cancel"); onClicked: account.candidate = "" }
                DeviceButton { target: row.identity; objectName: "accountApprove" + row.index
                    text: d.t("公钥一致，批准设备","公鑰一致，核准裝置","Keys match, approve"); onChosen: {
                    account.candidate = ""
                    account.s.accountCommand({op:"approve",device:row.modelData.device,key:row.modelData.public_key})
                } }
            }
        }
    }
    RowLayout {
        Layout.fillWidth: true; visible: account.online
        ZButton {
            objectName: "toggleAssistance"
            d: account.d; quiet: true; small: true
            glyph: account.assisting ? "down" : "chevron"
            text: d.t("临时协助","臨時協助","Temporary assistance")
            onClicked: {
                account.assisting = !account.assisting
                if (account.assisting) hostId.forceActiveFocus()
                else { hostId.clear(); code.clear() }
            }
        }
        Item { Layout.fillWidth: true }
        ZButton {
            d: account.d; small: true; quiet: true
            text: d.t("退出账号","登出帳號","Sign out")
            onClicked: account.s.signOut()
        }
    }
    RowLayout {
        id: invitation
        visible: account.online && account.assisting
        readonly property bool ready: account.available && !!account.dataView.device &&
                                      hostId.text.trim() !== account.dataView.device &&
                                      /^[A-Za-z0-9_-]{24}$/.test(hostId.text.trim()) &&
                                      /^[A-Za-z0-9_-]{16}$/.test(code.text.trim())
        // Cancel a held press on any edit without copying the code into a button.
        readonly property string destination: [account.dataView.device, account.dataView.extended,
                                               account.assistRevision, account.assistExtended].join("/")
        function submit(watch: bool) {
            if (!ready) return
            const request = {op:"connect", host:hostId.text.trim(), code:code.text.trim(),
                             watch:watch, assistExtended:!watch && account.assistExtended}
            code.text = ""
            account.s.accountCommand(request)
        }
        ZInput {
            id: hostId; objectName: "assistHost"; d: account.d; Layout.fillWidth: true
            maximumLength: 36; placeholderText: d.t("主机 ID","主機 ID","Host ID")
            enabled: account.available
            onTextChanged: account.resetAssistScope()
        }
        ZInput {
            id: code; objectName: "assistCode"; d: account.d; Layout.fillWidth: true
            maximumLength: 36; echoMode: TextInput.Password; placeholderText: d.t("单次协助码","單次協助碼","One-use code")
            inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoPredictiveText
            enabled: account.available
            onTextChanged: account.resetAssistScope()
            onEnabledChanged: if (!enabled) text = ""
            onVisibleChanged: if (!visible) text = ""
        }
        DeviceButton {
            objectName: "watchAssist"; target: "watch/" + invitation.destination
            text: d.t("仅观看","僅觀看","View only")
            hint: d.t("只请求画面，不申请控制或扩展权限。","只請求畫面，不申請控制或額外權限。","View the screen without requesting control or extra access.")
            enabled: invitation.ready
            onChosen: invitation.submit(true)
        }
        DeviceButton {
            objectName: "sendAssist"; target: "control/" + invitation.destination
            text: d.t("申请控制","申請控制","Request control")
            enabled: invitation.ready
            onChosen: invitation.submit(false)
        }
    }
    ZToggle {
        objectName: "assistExtended"; d: account.d; Layout.fillWidth: true
        visible: invitation.visible && !account.dataView.extended
        enabled: invitation.ready
        on: account.assistExtended
        text: d.t("本次申请扩展权限","本次申請額外權限","Request extra access this time")
        caption: d.t("仅在申请控制时生效。Windows 可逐项允许文件、剪贴板和声音等权限，断开后失效。",
                     "僅在申請控制時生效。Windows 可逐項允許檔案、剪貼簿和聲音等權限，中斷後失效。",
                     "Only when requesting control. Windows can approve files, clipboard and audio individually until disconnect.")
        onUpdateValue: value => account.assistExtended = value
    }
    ZButton {
        d: account.d; visible: account.s.busy && !account.online
        text: account.dataView.state === "offline" ? d.t("退出账号","登出帳號","Sign out") : d.t("取消","取消","Cancel")
        onClicked: account.dataView.state === "offline" ? account.s.signOut() : account.s.disconnectHost()
    }
}
