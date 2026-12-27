pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

ColumnLayout {
    id: account
    objectName: "accountPane"
    required property Design d
    required property var choices
    required property var matches
    required property var groups
    required property bool hasLocal
    readonly property var s: d.session
    readonly property var dataView: s.account || ({})
    readonly property bool online: dataView.state === "online"
    readonly property bool available: online && !dataView.submitting
    required property var devices
    // Rebuild rows for an identity or consent change. An online/offline
    // update must keep the chosen path and view. DeviceButton cancels an
    // in-flight press when its route changes or becomes unavailable.
    readonly property string actions: JSON.stringify(devices.map(m => [
        dataView.device, dataView.extended, m.device, m.public_key, m.binding,
        m.state, m.trusted, m.canInput, m.canPersonal, m.canPairAgain, m.canUpgradeHd, m.view, m.validUntil, m.extraAccess, m.savedViews,
        m.lan ? [m.lan.key, m.lan.canInput, m.lan.personal, m.lan.validUntil, m.lan.extraAccess, m.lan.savedViews] : []
    ]))
    signal check()
    property string candidate: ""
    property string details: ""
    spacing: 11
    Layout.fillWidth: true
    onVisibleChanged: if (!visible) { candidate = ""; details = "" }
    onDataViewChanged: candidate = ""

    AccountRoster {
        id: roster
        d: account.d; info: account.dataView
    }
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
        d: account.d; visible: !!account.dataView.key && !!account.candidate; wrap: true; Layout.fillWidth: true; px: 12
        text: "Mac   ·   " + (account.dataView.key || ""); font.family: "Menlo"
    }
    ZText {
        objectName: "noAccountDevices"
        d: account.d; muted: true; wrap: true; Layout.fillWidth: true
        visible: account.online && !account.hasLocal && !account.devices.some(pc => pc.device !== account.dataView.device && pc.state !== "revoked")
        text: d.t("还没有 Windows 电脑。请在电脑上登录同一个账号。","還沒有 Windows 電腦。請在電腦上登入同一個帳號。","No PCs yet. Sign in with this account on your Windows PC.")
    }
    DeviceGrid {
        id: accountCards
        d: account.d
        visible: account.matches.length > 0
        model: JSON.parse(account.actions)
        card: Box {
            d: account.d; inset: d.pref.listMode && !d.pref.deviceGrid ? 12 : 18
            Layout.preferredWidth: 1
            Layout.minimumWidth: 0
            Layout.columnSpan: expanded || pending ? accountCards.columns : 1
            id: row
            required property int index
            readonly property var modelData: account.devices[index] || ({
                device: "", name: "", state: "revoked", public_key: "", online: false
            })
            readonly property bool pending: modelData.state === "pending"
            readonly property var lan: modelData.lan || ({})
            readonly property string savedKey: "account/" + account.dataView.device + "/" + identity
            readonly property string routeChoice: account.choices.get(savedKey, "route")
            readonly property string path: ["lan","service"].includes(routeChoice) ? routeChoice : "auto"
            property bool permissions: false
            onExpandedChanged: if (!expanded) permissions = false
            readonly property bool useLocal: !!lan.key && (path === "lan" ||
                (path === "auto" && lan.online && lan.direct &&
                 (lan.canInput || !modelData.online || !modelData.canInput)))
            readonly property bool actionable: (path !== "lan" || !!lan.key) && (useLocal ? !!lan.direct : !!modelData.online) &&
                                                !modelData.paused && modelData.state === "active"
            readonly property bool canControl: useLocal ? !!lan.canInput : !!modelData.canInput
            readonly property string destination: identity + "/" + (useLocal ? lan.key : "service") + "/" + preferred
            readonly property string identity: modelData.device + "/" + modelData.public_key
            readonly property bool expanded: account.details === identity
            readonly property string chosenView: account.choices.get(savedKey, "view")
            readonly property var availableViews: account.d.connectionViews(useLocal ? lan : modelData)
            readonly property string preferred: account.d.initialView(availableViews, chosenView, modelData, personal)
            readonly property bool quickViews: personal && canControl && actionable
            readonly property bool pairAgain: !useLocal && !!modelData.canPairAgain
            readonly property bool personal: useLocal ? !!lan.personal : !!modelData.canPersonal && !pairAgain
            readonly property bool hdUpgrade: !useLocal && !!modelData.canUpgradeHd && preferred === "hd"
            readonly property bool hdRequested: !personal && preferred === "hd" && (useLocal || hdUpgrade || !!account.dataView.extended)
            function toggleDetails() {
                account.details = expanded ? "" : identity
            }
            OneUseRequest {
                id: singleRequest
                objectName: "accountRequest" + row.index; d: account.d
                deviceName: row.modelData.label || row.modelData.name || ""
                target: row.destination + "/" + row.canControl + "/" + account.dataView.extended
                available: row.visible && account.available && row.actionable && !row.pairAgain && !row.pending
                extras: row.useLocal || !!account.dataView.extended
                hd: row.preferred === "hd" && extras
                onSend: limit => account.s.connectHome(row.modelData.binding || "", row.lan.key || "",
                    row.useLocal ? "lan" : "service", false, row.preferred, extras, limit)
            }
            function request(watch: bool, fresh: bool) {
                account.s.connectHome(modelData.binding || "", lan.key || "",
                                      path === "auto" && !fresh ? "auto" : useLocal ? "lan" : "service", watch, preferred, fresh)
            }
            function requestPairing(watch: bool) {
                account.s.accountCommand({op:"connect", host:modelData.device, key:modelData.public_key,
                                          pairAgain:modelData.binding, view:preferred, watch:watch})
            }
            visible: account.matches.some(m => m.device === modelData.device && m.public_key === modelData.public_key)
            Layout.fillWidth: true; gap: 12
            DeviceRow {
                d: account.d; objectName: "accountDevice" + row.index
                stacked: !!d.pref.deviceGrid && !row.expanded && !row.pending
                interactive: !row.pending
                online: row.actionable && (!row.useLocal || !!row.lan.online)
                onActivated: row.toggleDetails()
                onOptionsRequested: accountMenu.showMenu()
                title: row.modelData.label || row.modelData.name
                nameTag: [row.modelData.nameTag, account.groups.groupOf(row.modelData)].filter(Boolean).join(" · ")
                subtitle: row.pending ? d.t("等待批准","等候核准","Pending approval")
                        : row.path === "lan" && !row.lan.key ? d.t("未找到已配对的局域网设备","找不到區網配對","No LAN pairing")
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
                    id: accountToggle; objectName: "accountSettingsToggle" + row.index
                    text: d.t("连接设置","連線設定","Connection settings")
                    trailingGlyph: row.expanded ? "caretUp" : "down"; selected: row.expanded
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
                OfflineHelp {
                    d: account.d; objectName: "accountOffline" + row.index
                    visible: !row.pending && !row.actionable && row.modelData.state === "active"
                    enabled: account.available; paused: !!row.modelData.paused
                    identity: row.identity; deviceName: row.modelData.label || row.modelData.name || ""
                    localOnly: row.path === "lan"; needsPairing: localOnly && !row.lan.key
                    lastSeen: row.modelData.lastSeen || 0
                    onConfigure: account.details = row.identity
                    onRefresh: account.s.refreshDeviceList()
                    onCheck: account.check()
                }
                DeviceButton {
                    objectName: "accountRenew" + row.index
                    target: "renew/" + row.destination
                    small: true; enabled: account.available
                    visible: row.actionable && row.pairAgain && !row.expanded
                    text: d.t("重新配对","重新配對","Pair again")
                    onChosen: account.details = row.identity
                }
                RowLayout {
                    spacing: 1
                    visible: row.pending || (row.actionable && !row.pairAgain)
                    DeviceButton {
                        objectName: "accountChoose" + row.index
                        target: (row.pending ? "review/" : "connect/") + row.destination
                        small: true; primary: row.actionable && row.canControl
                        joinedRight: accountModes.visible
                        text: row.pending ? d.t("核对身份","核對身分","Verify")
                            : row.personal && !row.canControl ? d.t("申请本次控制","申請本次控制","Request control once")
                            : !row.canControl || row.hdRequested ? d.t("申请控制","申請控制","Request control")
                            : d.t("控制","控制","Control")
                        hint: joinedRight ? d.viewAction(row.preferred) : ""
                        enabled: account.available && (row.pending || row.actionable)
                        onChosen: {
                            if (row.pending) account.candidate = row.identity
                            else if (!row.canControl) singleRequest.present(true)
                            else row.request(false, false)
                        }
                    }
                    ConnectionModes {
                        id: accountModes
                        objectName: "accountAlternate" + row.index; d: account.d
                        target: row.destination + "/" + row.path + "/" + row.modelData.binding
                        available: row.availableViews; current: row.preferred
                        small: true; visible: row.quickViews && available.length > 1
                        enabled: account.available && row.actionable
                        onChosen: view => account.s.connectHome(row.modelData.binding || "", row.lan.key || "",
                            row.path === "auto" ? "auto" : row.useLocal ? "lan" : "service", false, view, false)
                    }
                }
                DeviceActions {
                    id: accountMenu
                    objectName: "accountMore" + row.index; d: account.d
                    visible: !row.pending; enabled: account.available
                    identity: row.identity; deviceName: row.modelData.label || row.modelData.name || ""
                    pinned: !!row.modelData.pinned
                    editable: !!row.modelData.binding && account.d.pref.rememberDevices
                    accountCard: true
                    onGroupRequested: account.groups.manage(row.modelData, deviceName)
                    onConfigure: {
                        account.details = identity
                        Qt.callLater(() => { if (accountToggle.visible) accountToggle.forceActiveFocus(Qt.TabFocusReason) })
                    }
                    onInspect: {
                        account.details = identity
                        row.permissions = true
                        Qt.callLater(() => { if (accountPermissions.visible) accountPermissions.forceActiveFocus(Qt.TabFocusReason) })
                    }
                    onRename: value => account.s.editDevice(row.modelData.binding, value, pinned)
                    onPin: account.s.editDevice(row.modelData.binding, "", !pinned)
                    onCheck: account.check()
                    onRemove: {
                        const match = roster.rows.find(r => r.device === row.modelData.device && r.public_key === row.modelData.public_key)
                        if (match) {
                            roster.choose(roster.signature(match), true)
                            roster.open()
                        }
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
            ColumnLayout {
                visible: row.expanded; Layout.fillWidth: true; spacing: 12
                Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: account.d.hairline }
                DeviceHistory { d: account.d; cardKeys: account.groups.keys(row.modelData) }
                ConnectionChoices {
                    objectName: "accountRoute" + row.index
                    d: account.d; current: row.path; routes: true
                    available: row.lan.key ? ["auto", "lan", "service"] : ["auto", "service"]
                    onPicked: value => { if (available.includes(value)) account.choices.set(row.savedKey, "route", value) }
                }
                ConnectionChoices {
                    objectName: "accountView" + row.index; d: account.d; current: row.preferred
                    routes: false; available: row.availableViews
                    onPicked: value => {
                        if (available.includes(value) && !account.s.selectDeviceView(row.modelData.binding || "", value))
                            account.choices.set(row.savedKey, "view", value)
                    }
                }
                ZButton {
                    id: accountPermissions; objectName: "accountPermissions" + row.index
                    d: account.d; quiet: true; small: true; glyph: "shield"; trailingGlyph: row.permissions ? "caretUp" : "down"
                    text: d.t("权限与详情","權限與詳細資料","Permissions & details")
                    onClicked: row.permissions = !row.permissions
                }
            }
            ZText { d: account.d; visible: row.pending || (row.expanded && row.permissions); wrap: true; px: 11; font.family: "Menlo"; muted: true; Layout.fillWidth: true; text: row.modelData.public_key }
            ZText {
                d: account.d; muted: true; wrap: true; px: 12; Layout.fillWidth: true
                visible: row.expanded && row.permissions && !!row.modelData.trusted
                text: d.t("自建服务   ","自建服務   ","Server   ") + d.trustLabel(row.modelData.validUntil || 0) +
                      (row.modelData.extraAccess ? "  ·  " + d.savedExtras(row.modelData.extraAccess) : "")
            }
            ZText {
                d: account.d; visible: row.expanded && row.permissions && !!row.lan.key
                wrap: true; muted: true; px: 12; Layout.fillWidth: true
                text: d.t("局域网   ","區域網路   ","LAN   ") + d.trustLabel(row.lan.validUntil || 0) +
                      (row.lan.extraAccess ? "  ·  " + d.savedExtras(row.lan.extraAccess) : "") +
                      (row.lan.canInput ? "" : d.t("  ·  仅观看","  ·  僅觀看","  ·  View only"))
            }
            ZText {
                d: account.d; wrap: true; px: 12; muted: true; Layout.fillWidth: true
                visible: row.expanded && row.permissions && !!text
                text: (row.modelData.last ? d.t("上次连接 ","上次連線 ","Last connected ") +
                      Qt.formatDateTime(new Date(row.modelData.last), "yyyy/MM/dd hh:mm") : "") +
                      (!row.actionable && row.modelData.lastSeen ? (row.modelData.last ? "   ·   " : "") +
                        d.t("上次在线 ","上次上線 ","Last seen ") +
                        Qt.formatDateTime(new Date(row.modelData.lastSeen), "MM/dd hh:mm") : "")
            }
            RowLayout {
                visible: row.expanded && row.permissions && !!row.modelData.binding && account.d.pref.rememberDevices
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
                visible: row.expanded && row.actionable && !row.pairAgain && !row.personal && (row.useLocal || !!account.dataView.extended) && !!row.modelData.trusted
                Item { Layout.fillWidth: true }
                DeviceButton {
                    target: "fresh/" + row.destination; small: true
                    objectName: "accountFresh" + row.index
                    visible: !row.personal && (row.useLocal || !!account.dataView.extended) && !!row.modelData.trusted
                    text: d.t("申请本次扩展","申請本次擴充","Request more access")
                    enabled: account.available && row.actionable
                    onChosen: singleRequest.present(false)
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
}
