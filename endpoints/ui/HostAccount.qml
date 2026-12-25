pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ZPopup {
    id: panel
    required property Design d
    required property string guidance
    readonly property var server: d.session.server
    readonly property var info: server.status
    readonly property string phase: info.state || "form"
    readonly property bool incoming: !!info.incomingKey
    readonly property bool online: phase === "online"
    property bool leaving: false
    property bool staying: false
    readonly property bool canReturn: online && !info.code && !server.reviewing && !server.waiting
    signal backToDevices()
    function stayOnline() {
        if (!visible || !canReturn) return
        staying = true
        close()
        backToDevices()
    }
    anchors.centerIn: Overlay.overlay
    width: Math.min(548, parent.width - 48)
    height: Math.min(548, parent.height - 42, heading.implicitHeight + body.implicitHeight + footer.implicitHeight + 82)
    padding: 23; modal: true; focus: true
    closePolicy: phase === "form" ? Popup.CloseOnEscape : Popup.NoAutoClose
    Shortcut {
        sequence: "Escape"
        enabled: panel.visible && panel.canReturn
        onActivated: panel.stayOnline()
    }
    onAboutToShow: { leaving = false; staying = false }
    onOpened: {
        if (phase === "form") login.focusAddress()
        else if (canReturn) keepOnline.forceActiveFocus()
        else dismiss.forceActiveFocus()
    }
    onAboutToHide: {
        leaving = true
        if (!staying) server.cancel()
        login.clearFields()
        scroll.contentY = 0
    }
    Connections {
        target: panel.server
        function onChanged() {
            const s = panel.server
            if (!panel.visible) {
                // Trusted reconnects never need a foreground prompt. Requests
                // outside the grant still go through both confirmation steps.
                if (s.active && ((!s.waiting && s.status.incomingKey) ||
                                 (!s.status.state && s.issue))) panel.open()
                return
            }
            if (panel.leaving) return
            if (!s.active) panel.close()
            else if (panel.canReturn) keepOnline.forceActiveFocus()
            else if (panel.phase !== "form") dismiss.forceActiveFocus()
        }
    }
    onPhaseChanged: if (scroll) scroll.contentY = 0
    popupDesign: panel.d

    // The visible request may change between mouse-down and release.
    component Decision: ZButton {
        required property string operation
        property string identity: ""
        property string intent: ""
        d: panel.d
        enabled: visible && !panel.server.waiting
        onPressed: { identity = panel.server.ticket; intent = operation }
        onCanceled: identity = ""
        onClicked: {
            if (intent === operation && identity) panel.server.decide(intent, identity)
            identity = ""
        }
    }
    component Identity: ZText {
        d: panel.d; wrap: true; Layout.fillWidth: true; Layout.minimumWidth: 0
        font.family: "Consolas"; px: 14
    }
    contentItem: ColumnLayout {
        spacing: 15
        PanelTitle {
            framed: true
            id: heading
            d: panel.d; glyph: "link"
            text: panel.incoming ? d.t("核对来访设备","核對來訪裝置","Check the requesting device")
                : panel.server.reviewing ? d.t("批准设备加入账号？","核准裝置加入帳號？","Approve this device?")
                : d.t("自建服务与协助","自建服務與協助","Server & assistance")
        }
        Flickable {
            id: scroll
            clip: true; Layout.fillWidth: true; Layout.fillHeight: true
            contentHeight: body.implicitHeight; boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
            ColumnLayout {
                id: body
                width: scroll.width - 14; spacing: 11
                ServiceLogin {
                    id: login
                    d: panel.d; target: panel.server; visible: panel.phase === "form"
                }
                ServiceSummary {
                    d: panel.d; target: panel.server; info: panel.info
                    visible: panel.online && !panel.server.reviewing && !panel.info.pendingKey
                }
                ZText {
                    d: panel.d; visible: panel.phase !== "form"; wrap: true; Layout.fillWidth: true
                    color: panel.phase === "offline" ? d.warning : d.quiet
                    text: {
                        if (panel.info.trusted && panel.server.waiting)
                            return d.t("正在验证受信任的 Mac…","正在驗證受信任的 Mac…","Verifying the trusted Mac…")
                        if (panel.incoming && panel.info.hdUpgrade)
                            return d.t("这台已配对的 Mac 申请设为「我的设备」。允许后可使用高清融合和隐私屏，长期有效。原有文件和 Agent 权限不变。请核对下方设备公钥。",
                                       "這部已配對的 Mac 申請設為「我的裝置」。允許後可使用高畫質融合和隱私螢幕，長期有效。原有檔案和 Agent 權限不變。請核對下方裝置公鑰。",
                                       "Add this paired Mac to My Devices for ongoing access to HD Fusion and the privacy screen. File and Agent permissions stay unchanged. Check the device key below.")
                        if (panel.incoming && panel.info.watchOnly)
                            return d.t("对方仅申请观看本次画面。接受后仍需核对代码。对方不能操作键鼠、传输文件或使用 Agent。",
                                       "對方只申請觀看本次畫面。接受後仍需核對代碼。對方無法操作鍵盤滑鼠、傳輸檔案或使用 Agent。",
                                       "View-only request. Verify the codes after accepting. Remote input, file transfer and Agent access are unavailable.")
                        if (panel.incoming)
                            return panel.info.temporary
                                ? d.t("单次协助。接受后仍须核对代码并选择本次权限。协助者不能使用 Agent。",
                                      "單次協助。接受後仍須核對代碼與選擇本次權限。協助者不能使用 Agent。",
                                      "One-time assistance. Verify both codes and choose permissions after accepting. Agent access is unavailable.")
                                : d.t("同一账号的 Mac 请求连接。接受后仍须核对代码并选择本次权限。",
                                      "同一帳號的 Mac 要求連線。接受後仍須核對代碼並選擇本次權限。",
                                      "A Mac on your account is requesting access. Verify both codes and choose permissions after accepting.")
                        if (panel.server.reviewing)
                            return d.t("请逐字核对另一台设备显示的完整公钥。批准只允许设备加入本账号。",
                                       "請逐字核對另一部裝置顯示的完整公鑰。核准僅允許裝置加入本帳號。",
                                       "Compare the full key with the other device. Approval only adds it to your account.")
                        switch (panel.phase) {
                        case "online": return panel.guidance
                        case "pending": return d.t("请在受信任的设备上核对这台电脑的完整公钥并批准。","請在受信任的裝置上核對這部電腦的完整公鑰並核准。","Verify the full key of this PC on a trusted device and approve it.")
                        case "offline": return d.t("服务暂时不可用，正在重新连接。","服務暫時無法使用，正在重新連線。","Service unavailable. Reconnecting…")
                        case "signing": return d.t("正在验证服务…","正在驗證服務…","Verifying server…")
                        default: return d.t("正在核对连接…","正在核對連線…","Verifying connection…")
                        }
                    }
                }
                ColumnLayout {
                    Layout.fillWidth: true; visible: !!panel.info.key && !panel.incoming && !panel.server.reviewing &&
                                                     (!panel.online || !!panel.info.pendingKey || !!panel.info.code)
                    ZText {
                        d: panel.d; strong: true
                        text: panel.online && !panel.info.pendingKey ? d.t("本机 ID","本機 ID","This PC’s ID")
                            : d.t("本机 ID 与公钥","本機 ID 與公鑰","This PC’s ID and public key")
                    }
                    AssistanceValue { d: panel.d; objectName: "serverDevice"; text: panel.info.device || ""; px: 14 }
                    Identity { visible: !panel.online || !!panel.info.pendingKey; text: panel.info.key || ""; muted: true }
                }
                ColumnLayout {
                    Layout.fillWidth: true; visible: !!panel.info.pendingKey
                    ZText { d: panel.d; strong: true; text: d.t("待批准设备的公钥","待核准裝置的公鑰","Pending device key") }
                    Identity { objectName: "pendingKey"; text: panel.info.pendingKey || "" }
                    Decision {
                        objectName: "reviewAccountKey"; operation: "review"; visible: !panel.server.reviewing
                        text: d.t("核对身份","核對身分","Verify device")
                    }
                }
                Identity { objectName: "incomingKey"; visible: panel.incoming; text: panel.info.incomingKey || "" }
                ColumnLayout {
                    Layout.fillWidth: true; visible: panel.online && !panel.server.reviewing
                    ZToggle {
                        objectName: "accountAccessSwitch"; d: panel.d; Layout.fillWidth: true
                        text: d.t("允许本机被控","允許控制本機","Allow remote access")
                        on: !!panel.d.session.local.standby
                        enabled: !panel.d.session.busy || panel.d.session.idleStandby || panel.d.session.phase === "retrying"
                        onUpdateValue: value => panel.d.session.allowRemote(value)
                    }
                    ZText { d: panel.d; strong: true; text: d.t("单次协助","單次協助","One-time assistance") }
                    ZText {
                        d: panel.d; wrap: true; muted: true; Layout.fillWidth: true
                        text: d.t("仅向你信任的人提供本机 ID 和协助码。协助码生成后 5 分钟内有效。",
                                  "僅向你信任的人提供本機 ID 和協助碼。協助碼建立後 5 分鐘內有效。",
                                  "Share this PC’s ID and code only with someone you trust. Codes expire five minutes after generation.")
                    }
                    RowLayout {
                        AssistanceValue { d: panel.d; code: true; objectName: "helpCode"; visible: !!helpInvite.validCode; text: helpInvite.validCode }
                        Decision {
                            objectName: "manageCode"; visible: !!panel.info.code || !!panel.d.session.local.standby
                            operation: panel.info.code ? "cancel_assist" : "assist"
                            text: panel.info.code ? d.t("取消协助码","取消協助碼","Cancel code")
                                                  : d.t("生成协助码","建立協助碼","Get a code")
                        }
                    }
                    AssistanceInvite {
                        id: helpInvite
                        objectName: "helpInvite"; d: panel.d; info: panel.info
                    }
                }
                ZText {
                    d: panel.d; wrap: true; Layout.fillWidth: true; visible: !!panel.server.issue
                    objectName: "serverIssue"; color: d.warning
                    text: {
                        switch (panel.server.issue) {
                        case "storage": return d.t("无法更新本机加密配置，请检查当前 Windows 用户和磁盘空间。","無法更新本機加密設定，請檢查目前的 Windows 使用者及磁碟空間。","Cannot update encrypted settings. Check your Windows profile and disk space.")
                        case "expired": return d.t("保持登录已失效，请重新登录。","保持登入已失效，請重新登入。","Your saved sign-in expired or was revoked. Sign in again.")
                        case "unsupported": return d.t("请关闭保持登录，或升级服务器。","請關閉保持登入，或升級伺服器。","Turn off stay signed in, or update the server.")
                        case "fields": return d.t("请检查服务地址、签名公钥、账号和节点。","請檢查服務位址、簽章公鑰、帳號與節點。","Check the URL, signing key, account and node.")
                        case "pin": return d.t("服务签名公钥不匹配，请向管理员核实。","服務簽章公鑰不相符，請向管理員核實。","Signing key mismatch. Check with your administrator.")
                        case "clock": return d.t("请检查电脑和服务器的时间。","請檢查電腦和伺服器的時間。","Check the clock on this PC and the server.")
                        case "relay": return d.t("中继节点不可用或已达限额。请核对节点名称和服务端设置。","中繼節點無法使用或已達限額。請核對節點名稱和伺服器設定。","Relay unavailable or quota reached. Check the node name and server settings.")
                        case "network": return d.t("未能连接自建服务，请检查网络后重新登录。","未能連線至自建服務，請檢查網路後重新登入。","Server unreachable. Check your network and sign in again.")
                        case "login": return d.t("登录或设备授权失败。","登入或裝置授權失敗。","Sign-in or device authorization failed.")
                        case "denied": return d.t("请求未通过，请检查设备状态与权限。","請求未通過，請檢查裝置狀態與權限。","Request denied. Check the device and permissions.")
                        default: return d.t("无法连接，请核对账号、服务和网络。","無法連線，請核對帳號、服務與網路。","Could not connect. Check your account, server and network.")
                        }
                    }
                }
            }
        }
        RowLayout {
            id: footer
            Layout.fillWidth: true; spacing: 10
            ZButton {
                id: dismiss; d: panel.d; objectName: "leaveServer"
                text: panel.phase === "form" ? d.t("关闭","關閉","Close") : d.t("退出账号","登出帳號","Sign out")
                onClicked: {
                    if (panel.phase === "form") panel.close()
                    else panel.server.signOut()
                }
            }
            Item { Layout.fillWidth: true }
            ZButton {
                id: keepOnline; objectName: "keepOnline"
                visible: panel.canReturn
                d: panel.d; primary: true
                text: d.t("保持在线，返回设备","保持上線，返回裝置","Stay online and return")
                onClicked: panel.stayOnline()
            }
            Decision {
                visible: panel.incoming; operation: "reject"; objectName: "denyConnection"
                text: d.t("拒绝","拒絕","Deny")
            }
            Decision {
                visible: panel.incoming; operation: panel.info.hdUpgrade ? "allowHd" : "accept"
                objectName: "acceptConnection"; primary: true
                text: panel.info.hdUpgrade ? d.t("允许并设为我的设备","允許並設為我的裝置","Allow and add to My Devices")
                    : panel.info.watchOnly ? d.t("允许观看","允許觀看","Allow viewing")
                                           : d.t("接受连接","接受連線","Accept")
            }
            Decision {
                visible: panel.server.reviewing; operation: "back"; objectName: "cancelApproval"
                text: d.t("返回","返回","Back")
            }
            Decision {
                visible: panel.server.reviewing; operation: "approve"; objectName: "confirmAccountKey"; primary: true
                text: d.t("公钥一致，批准设备","公鑰一致，核准裝置","Keys match, approve")
            }
        }
    }
}
