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
    readonly property var devices: online ? dataView.devices || [] : []
    // A status update can arrive between down and up. Keep focus, the
    // selected view and the press on a label-only refresh. A change to
    // identity, consent or availability must invalidate the old action.
    readonly property string actions: JSON.stringify(devices.map(m => [
        dataView.device, dataView.extended, m.device, m.public_key, m.binding,
        m.state, m.online, m.paused, m.trusted, m.canInput, m.view,
        m.validUntil, m.extraAccess
    ]))
    property string candidate: ""
    property string details: ""
    spacing: 11
    Layout.fillWidth: true
    onVisibleChanged: if (!visible) { code.text = ""; candidate = ""; details = "" }
    onDataViewChanged: candidate = ""

    component DeviceButton: ZButton {
        required property string target
        property string pressedTarget: ""
        signal chosen()
        d: account.d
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
        d: account.d; visible: !!account.dataView.key; wrap: true; Layout.fillWidth: true; px: 12
        text: "Mac   ·   " + (account.dataView.key || ""); font.family: "Menlo"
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
            readonly property bool actionable: modelData.online && !modelData.paused && modelData.state === "active"
            readonly property string identity: modelData.device + "/" + modelData.public_key
            readonly property bool expanded: account.details === identity
            property string preferred: modelData.view === "desktop" ? "desktop" : "standard"
            readonly property bool hdRequested: preferred === "hd" && !!account.dataView.extended
            function toggleDetails() {
                account.details = expanded ? "" : identity
            }
            function request(watch: bool, fresh: bool) {
                account.s.accountCommand({op:"connect", host:modelData.device, key:modelData.public_key,
                                          watch:watch, fresh:fresh, view:preferred,
                                          requestControl:!watch && !modelData.canInput})
            }
            visible: modelData.device !== account.dataView.device && modelData.state !== "revoked"
            Layout.fillWidth: true; spacing: 6
            DeviceRow {
                d: account.d; objectName: "accountDevice" + row.index
                interactive: !row.pending
                onActivated: row.toggleDetails()
                title: row.modelData.name
                subtitle: row.pending ? d.t("等待批准","等候核准","Pending approval")
                        : row.modelData.paused ? d.t("已暂停接入","已暫停接入","Paused")
                        : !row.actionable ? d.t("离线","離線","Offline")
                        : !row.modelData.trusted ? d.t("在线 · 需双方确认","上線 · 需雙方確認","Online · Approval required")
                        : row.modelData.canInput ? d.t("在线 · 已配对","上線 · 已配對","Online · Paired")
                        : d.t("在线 · 仅观看","上線 · 僅觀看","Online · View only")
                ZButton {
                    d: account.d; small: true; visible: !row.pending
                    text: row.expanded ? d.t("收起","收合","Less") : d.t("详情","詳細資料","Details")
                    onClicked: row.toggleDetails()
                }
                DeviceButton {
                    objectName: "accountWatch" + row.index
                    target: "watch/" + row.identity + "/" + row.preferred
                    visible: row.actionable; small: true; primary: !row.modelData.canInput
                    enabled: account.available && row.actionable
                    text: d.t("仅观看","僅觀看","View only")
                    onChosen: row.request(true, false)
                }
                DeviceButton {
                    objectName: "accountChoose" + row.index
                    target: (row.pending ? "review/" : "connect/") + row.identity + "/" + row.preferred
                    small: true; primary: row.actionable && !!row.modelData.canInput
                    visible: row.pending || row.actionable
                    text: row.pending ? d.t("核对身份","核對身分","Verify")
                        : !row.modelData.canInput || row.hdRequested ? d.t("申请控制","申請控制","Request control")
                        : d.t("控制","控制","Control")
                    enabled: account.available && (row.pending || row.actionable)
                    onChosen: {
                        if (row.pending) account.candidate = row.identity
                        else row.request(false, false)
                    }
                }
            }
            ZText { d: account.d; visible: row.expanded || row.pending; wrap: true; px: 11; font.family: "Menlo"; muted: true; Layout.fillWidth: true; text: row.modelData.public_key }
            ZText {
                d: account.d; muted: true; wrap: true; px: 12; Layout.fillWidth: true
                visible: row.expanded && !!row.modelData.trusted
                text: d.trustLabel(row.modelData.validUntil || 0) +
                      (row.modelData.extraAccess ? "  ·  " + d.savedExtras(row.modelData.extraAccess) : "")
            }
            RowLayout {
                visible: row.expanded && row.actionable
                ZChoice {
                    objectName: "accountView" + row.index
                    d: account.d; current: row.preferred
                    options: [["standard",d.t("标准融合","標準融合","Fusion")],
                              ["desktop",d.t("整屏","整個桌面","Desktop")],
                              ["hd",d.t("高清融合","高畫質融合","HD fusion")]]
                    onPicked: value => row.preferred = value
                }
                Item { Layout.fillWidth: true }
                DeviceButton {
                    target: "fresh/" + row.identity + "/" + row.preferred; small: true
                    objectName: "accountFresh" + row.index
                    visible: !!account.dataView.extended && !!row.modelData.trusted
                    text: d.t("申请本次扩展","申請本次擴充","Request more access")
                    enabled: account.available && row.actionable
                    onChosen: row.request(false, true)
                }
            }
            ZText {
                d: account.d; wrap: true; muted: true; px: 12; Layout.fillWidth: true
                visible: row.expanded && row.actionable &&
                         (row.preferred === "hd" || (row.preferred === "standard" && row.modelData.view === "hd"))
                text: row.preferred !== "hd" ? d.previousHd : !account.dataView.extended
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
    ZText { d: account.d; visible: account.online; strong: true; text: d.t("临时协助","臨時協助","Temporary assistance") }
    RowLayout {
        visible: account.online
        ZInput { id: hostId; objectName: "assistHost"; d: account.d; Layout.fillWidth: true; maximumLength: 36; placeholderText: d.t("主机 ID","主機 ID","Host ID") }
        ZInput {
            id: code; objectName: "assistCode"; d: account.d; Layout.fillWidth: true
            maximumLength: 36; echoMode: TextInput.Password; placeholderText: d.t("单次协助码","單次協助碼","One-use code")
            inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoPredictiveText
            onVisibleChanged: if (!visible) text = ""
        }
        DeviceButton {
            objectName: "sendAssist"; target: hostId.text.trim()
            text: d.t("协助","協助","Assist")
            enabled: account.available && /^[A-Za-z0-9_-]{24}$/.test(hostId.text.trim()) && /^[A-Za-z0-9_-]{16}$/.test(code.text.trim())
            onChosen: {
                const value = code.text.trim()
                code.text = ""
                account.s.accountCommand({op:"connect",host:hostId.text.trim(),code:value})
            }
        }
    }
    ZButton { d: account.d; visible: account.s.busy; danger: true; text: account.online ? d.t("退出账号","登出帳號","Sign out") : d.stopTitle; onClicked: account.online || account.dataView.state === "offline" ? account.s.signOut() : account.s.disconnectHost() }
}
