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
    property string candidate: ""
    spacing: 11
    Layout.fillWidth: true
    onVisibleChanged: if (!visible) { code.text = ""; candidate = "" }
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

    ServiceLogin { d: account.d; target: account.s; visible: !account.s.busy }
    ZText {
        d: account.d; visible: !!account.dataView.key; wrap: true; Layout.fillWidth: true; px: 12
        text: "Mac   ·   " + (account.dataView.key || ""); font.family: "Menlo"
    }
    Repeater {
        model: account.online ? account.dataView.devices || [] : []
        delegate: ColumnLayout {
            id: row
            required property var modelData
            required property int index
            readonly property bool pending: modelData.state === "pending"
            readonly property bool actionable: modelData.online && !modelData.paused && modelData.state === "active"
            readonly property string identity: modelData.device + "/" + modelData.public_key
            visible: modelData.device !== account.dataView.device && modelData.state !== "revoked"
            Layout.fillWidth: true; spacing: 6
            RowLayout {
                ZText { d: account.d; Layout.fillWidth: true; strong: true; text: row.modelData.name }
                DeviceButton {
                    objectName: "accountChoose" + row.index
                    target: (row.pending ? "review/" : "connect/") + row.identity
                    small: true; primary: row.actionable
                    text: row.pending ? d.t("核对身份","核對身分","Verify") : row.actionable ? d.t("连接","連線","Connect") : d.t("不可用","無法使用","Unavailable")
                    enabled: account.available && (row.pending || row.actionable)
                    onChosen: {
                        if (row.pending) account.candidate = row.identity
                        else account.s.accountCommand({op:"connect",host:row.modelData.device,key:row.modelData.public_key})
                    }
                }
            }
            ZText { d: account.d; wrap: true; px: 11; font.family: "Menlo"; muted: true; Layout.fillWidth: true; text: row.modelData.public_key }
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
    ZButton { d: account.d; visible: account.s.busy; danger: true; text: d.stopTitle; onClicked: account.s.disconnectHost() }
}
