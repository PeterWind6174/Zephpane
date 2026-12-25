pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

// The list conveys identity only. Session permissions and LAN pairings are separate.
ZPopup {
    id: dialog
    objectName: "accountRoster"
    required property Design d
    required property var info
    readonly property var server: d.hostSide ? d.session.server : null
    readonly property var rows: info.state === "online" ? Array.from(info.devices || []).filter(r =>
        r.device && r.public_key && r.device !== info.device && r.public_key !== info.key &&
        (r.state === "active" || r.state === "pending")).sort((a,b) =>
            Number(b.state === "pending") - Number(a.state === "pending")) : []
    readonly property int pendingCount: rows.filter(r => r.state === "pending").length
    readonly property bool waiting: d.hostSide ? server.waiting : !!info.submitting
    readonly property bool occupied: d.hostSide ? server.reviewing || (d.session.busy && !d.session.idleStandby)
                                               : d.session.connected || d.session.opening
    property string selected: ""
    property string revision: ""
    property string message: ""
    readonly property var row: selected ? rows.find(r => signature(r) === selected) : null
    readonly property bool pending: row?.state === "pending"
    readonly property bool changed: !!selected && (!row || (d.hostSide && revision !== server.ticket))
    readonly property bool allowed: !!row && !waiting && !occupied && !changed && visible
    property bool revoking: false
    modal: true; focus: true; padding: 22
    closePolicy: Popup.CloseOnEscape
    parent: Overlay.overlay; anchors.centerIn: Overlay.overlay
    width: Math.min(570, (Overlay.overlay?.width || 610) - 40)
    height: Math.min(452, (Overlay.overlay?.height || 492) - 40)
    popupDesign: dialog.d

    function signature(r): string {
        return JSON.stringify([info.device, info.key, r.device, r.public_key, r.state, r.name, r.paused])
    }
    function displayName(r): string {
        return (r?.name || "").trim() || d.t("设备","裝置","Device") + " · " + (r?.device || "").slice(-6)
    }
    function overview() {
        selected = ""; revoking = false; message = ""
        body.cancelFlick(); body.contentY = 0
    }
    function choose(identity: string, remove: bool) {
        if (!rows.some(r => signature(r) === identity)) return
        message = ""
        revision = d.hostSide ? server.ticket : ""
        selected = identity; revoking = remove
        body.cancelFlick(); body.contentY = 0
    }
    function decide() {
        if (!allowed || (!pending && !revoking)) return
        const operation = revoking ? "revoke" : "approve"
        const key = row.public_key, device = row.device
        if (d.hostSide) {
            if (!server.reviewDevice(operation, device, key, revision)) {
                message = d.t("提交失败，请核对设备状态后重试。","提交失敗，請確認裝置狀態後重試。","Could not submit. Review the device and try again.")
                return
            }
        } else {
            d.session.accountCommand({op:operation, device:device, key:key})
        }
        overview()
    }
    onInfoChanged: if (visible && info.state !== "online") close()
    onClosed: overview()
    contentItem: ColumnLayout {
        spacing: 15
        PanelTitle {
            framed: true
            d: dialog.d; glyph: "shield"
            text: !dialog.selected ? d.t("设备授权","裝置授權","Device access") :
                  dialog.revoking ? (dialog.pending ? d.t("拒绝设备加入？","拒絕裝置加入？","Decline this device?") : d.t("撤销设备授权？","撤銷裝置授權？","Revoke device access?")) :
                  dialog.pending ? d.t("核对新设备","核對新裝置","Review new device") : d.t("设备详情","裝置詳細資訊","Device details")
            ZButton { d: dialog.d; quiet: true; small: true; glyph: "close"; hint: d.t("关闭","關閉","Close"); onClicked: dialog.close() }
        }
        PageFlow {
            id: body
            d: dialog.d; inset: 1
            Layout.fillWidth: true; Layout.fillHeight: true
            ColumnLayout {
                visible: !dialog.selected
                Layout.fillWidth: true; spacing: 10
                ZText {
                    d: dialog.d; wrap: true; muted: true; Layout.fillWidth: true
                    text: !dialog.rows.length ? d.t("账号内暂无其他设备。","帳號內暫無其他裝置。","There are no other devices on this account.") :
                        dialog.pendingCount ? d.t("请核对新设备上显示的完整公钥。","請核對新裝置上顯示的完整公鑰。","Compare the complete public key shown on the new device.") :
                        d.t("已登记设备","已登記裝置","Registered devices")
                }
                Repeater {
                    model: dialog.visible && !dialog.selected ? dialog.rows : []
                    delegate: RowLayout {
                        id: entry
                        required property var modelData
                        required property int index
                        readonly property bool pending: modelData.state === "pending"
                        Layout.fillWidth: true; spacing: 9
                        Glyph { name: "devices"; size: 18; ink: dialog.d.accent }
                        ColumnLayout {
                            spacing: 3; Layout.fillWidth: true; Layout.minimumWidth: 0
                            ZText { d: dialog.d; strong: true; text: dialog.displayName(entry.modelData); Layout.fillWidth: true; Layout.minimumWidth: 0 }
                            ZText {
                                d: dialog.d; muted: true; px: 12; Layout.fillWidth: true
                                text: (entry.pending ? d.t("待核对","待核對","Pending") : entry.modelData.paused ? d.t("已暂停","已暫停","Paused") :
                                    entry.modelData.online ? d.t("在线","上線","Online") : d.t("离线","離線","Offline")) + "   ·   " + entry.modelData.device.slice(-6)
                            }
                        }
                        ZButton {
                            objectName: "reviewMember" + entry.index
                            d: dialog.d; small: true; primary: entry.pending
                            property string target
                            text: entry.pending ? d.t("核对身份","核對身分","Review") : d.t("查看","檢視","View")
                            onPressed: target = dialog.signature(entry.modelData)
                            onClicked: if (target === dialog.signature(entry.modelData)) dialog.choose(target, false)
                        }
                        ZButton {
                            objectName: "removeMember" + entry.index
                            d: dialog.d; small: true; danger: true; quiet: true
                            property string target
                            enabled: !dialog.occupied && !dialog.waiting
                            text: entry.pending ? d.t("拒绝","拒絕","Decline") : d.t("撤销","撤銷","Revoke")
                            onPressed: target = dialog.signature(entry.modelData)
                            onClicked: if (target === dialog.signature(entry.modelData)) dialog.choose(target, true)
                        }
                    }
                }
            }
            ColumnLayout {
                visible: !!dialog.selected && !dialog.changed
                Layout.fillWidth: true; spacing: 10
                ZText { d: dialog.d; px: 16; strong: true; Layout.fillWidth: true; text: dialog.displayName(dialog.row) }
                ZText { d: dialog.d; muted: true; text: d.t("设备 ID","裝置 ID","Device ID") }
                AssistanceValue { d: dialog.d; objectName: "memberDevice"; px: 13; text: dialog.row?.device || "" }
                ZText { d: dialog.d; muted: true; text: d.t("设备公钥","裝置公鑰","Device public key") }
                AssistanceValue {
                    d: dialog.d; objectName: "memberPublicKey"; px: 13; text: dialog.row?.public_key || ""
                    label: d.t("设备公钥","裝置公鑰","Device public key")
                    copyHint: d.t("复制公钥","複製公鑰","Copy public key")
                }
                ZText {
                    d: dialog.d; Layout.fillWidth: true; wrap: true
                    text: dialog.revoking ? (dialog.pending ?
                        d.t("拒绝后，这台设备无法加入当前账号。","拒絕後，這部裝置無法加入目前帳號。","This device will not join your account.") :
                        d.t("这台设备将失去账号访问权限。独立的局域网配对可在「权限管理」中移除。","此裝置將失去帳號權限。區網配對可在「權限管理」中移除。","This removes account access. Manage separate LAN pairings in Permissions.")) :
                        dialog.pending ? d.t("请在新设备上逐字核对完整公钥，只批准你认识且公钥一致的设备。","請逐字核對完整公鑰，只核准你認識的裝置。","Only approve a device you recognize if the entire public key matches.") :
                        d.t("已登记到当前账号。远程控制仍受本机接入设置和已授权范围限制。","已登記到目前帳號。遠端控制仍受本機授權範圍限制。","Registered on this account. Local remote-access rules still apply.")
                }
            }
            ZText {
                d: dialog.d; objectName: "rosterNotice"
                Layout.fillWidth: true; wrap: true; color: dialog.d.warning; visible: !!text
                text: dialog.changed ? d.t("设备信息已变更，请返回列表重新核对。","裝置資訊已變更，請重新核對。","Device information changed. Go back and check again.") :
                      dialog.message || (dialog.waiting ? d.t("正在等待服务确认…","正在等候服務確認…","Waiting for server confirmation…") :
                      dialog.occupied ? d.t("当前会话结束后可更改授权。","目前連線結束後可變更授權。","You can change device access after this session.") :
                      (dialog.d.hostSide ? dialog.server.issue === "denied" : dialog.info.actionDenied) ?
                      d.t("服务拒绝了请求，请刷新设备信息后再试。","服務拒絕了要求，請重新確認裝置資訊。","The server declined the request. Review the device and try again.") : "")
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Item { Layout.fillWidth: true }
            ZButton {
                d: dialog.d; objectName: "rosterBack"
                text: dialog.selected ? d.t("返回列表","回到清單","Back to list") : d.t("完成","完成","Done")
                onClicked: dialog.selected ? dialog.overview() : dialog.close()
            }
            ZButton {
                d: dialog.d; objectName: "confirmMember"
                primary: !dialog.revoking; danger: dialog.revoking
                visible: !!dialog.selected && !dialog.changed && (dialog.pending || dialog.revoking)
                enabled: dialog.allowed
                text: dialog.revoking ? (dialog.pending ? d.t("拒绝加入","拒絕加入","Decline") : d.t("确认撤销","確認撤銷","Revoke access")) :
                                       d.t("公钥一致，批准设备","公鑰一致，核准裝置","Keys match, approve")
                onClicked: dialog.decide()
            }
        }
    }
}
