pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

// The controller supplies a local, expiring ticket. The answer is validated
// against the original offer on the host even if this form goes stale.
ZPopup {
    id: gate
    required property Design d
    readonly property var s: d.session
    readonly property var offer: s.request
    property string ticket: ""
    property int scope: 0
    property int extra: 0
    property int duration: 30
    property bool remember: false
    property bool details: false
    property bool documents: false
    property bool writeback: false
    property bool recycle: false
    property bool invalid: false
    readonly property int maximum: Number(offer.maximum || 0)
    readonly property bool watch: !!offer.watch
    readonly property bool nearby: !!offer.pin
    readonly property bool simple: nearby || !!offer.localOnly
    readonly property bool canRemember: !!offer.remember
    readonly property bool canOfferHandoff: canRemember && !watch && !offer.folder && !!(maximum & 256)
    readonly property int stored: remember && canRemember ? extra & scope : 0
    readonly property int persistentMask: 32768 | 512 | 1024 | (offer.folder ? 0 : 2048 | 4096 | 8192)
    readonly property int office: clean(15 & maximum)
    readonly property int full: clean((15 | 65536) & maximum)
    readonly property bool canOpen: (scope & 8206) === 8206
    readonly property bool canEdit: (scope & 12288) === 12288
    readonly property var codes: String(offer.codes || "").split(" / ")
    anchors.centerIn: Overlay.overlay
    width: Math.min(simple ? 458 : 598, Overlay.overlay.width - 40)
    height: Math.min(Overlay.overlay.height - 48, form.implicitHeight + 46)
    padding: 22; modal: true; focus: true
    closePolicy: Popup.NoAutoClose
    onOpened: reject.forceActiveFocus()
    popupDesign: gate.d
    function clean(bits: int): int {
        if (!(bits & 2) || !(bits & 4)) bits &= ~(8 | 65536)
        if (!(bits & 4)) bits &= ~64
        if (!(bits & 16)) bits &= ~(32 | 64 | 128)
        if (!canOfferHandoff || (bits & 146) !== 146 || !(remember || offer.returning)) bits &= ~256
        if ((bits & 12288) !== 12288) bits &= ~2048
        return bits
    }
    function selectionLabel(): string {
        const labels = []
        // The hidden grid stays alive when the user folds the details.
        // Use its actual toggle labels, including one-session privileges.
        for (const option of permissions.children) {
            if (option instanceof ZToggle && option.on)
                labels.push(option.text)
        }
        if (handoff.on) labels.push(handoff.text)
        return labels.join(" · ")
    }
    function select(bits: int) {
        scope = clean(bits & maximum)
        extra = clean(extra & scope)
        if (!canOpen) documents = false
        if (!canEdit) writeback = recycle = false
        if (!(scope & 16384)) ports.clear()
        invalid = false
    }
    property bool detailedRequest: false
    function sync() {
        if (!offer.ticket) {
            ticket = ""
            close()
            return
        }
        if (offer.ticket !== ticket) {
            ticket = offer.ticket
            remember = invalid = documents = writeback = recycle = false
            details = !!offer.oneUse
            extra = 0
            duration = 30
            ports.clear()
            scroll.contentY = 0
            select(office)
            open()
        } else if (scope & ~maximum || ((scope & 256) && !canOfferHandoff)) {
            select(scope)
        }
        if (offer.oneUse && !detailedRequest) details = true
        detailedRequest = !!offer.oneUse
        if (!canRemember) remember = false
    }
    function deny() {
        if (ticket) s.respond(ticket, {})
    }
    function allow() {
        if (!ticket || !offer.confirmed || !(scope & 3)) return
        if (simple) {
            invalid = !s.allowNearby(ticket)
            return
        }
        invalid = !s.respond(ticket, {
            scope: scope, days: remember && canRemember ? duration : 0,
            persist: stored, writeback: writeback && canEdit, recycle: recycle && canEdit,
            documents: documents && canOpen, ports: ports.text
        })
    }
    Connections {
        target: gate.s
        function onRequestChanged() { gate.sync() }
    }
    Shortcut { enabled: gate.visible; sequence: "Escape"; onActivated: gate.deny() }

    component Permission: ZToggle {
        required property int bit
        d: gate.d; objectName: "permission" + bit
        Layout.fillWidth: true
        on: !!(gate.scope & bit)
        visible: !gate.offer.oneUse || !!(gate.maximum & bit)
        enabled: !!(gate.clean((gate.scope | bit) & gate.maximum) & bit)
        onUpdateValue: value => gate.select(value ? gate.scope | bit : gate.scope & ~bit)
    }
    component Retain: ZToggle {
        required property int bit
        d: gate.d; objectName: "retain" + bit
        Layout.fillWidth: true
        visible: !!(gate.scope & gate.persistentMask & bit)
        on: !!(gate.extra & bit)
        enabled: !!(gate.clean(gate.extra | bit) & bit)
        onUpdateValue: value => gate.extra = gate.clean(value ? gate.extra | bit : gate.extra & ~bit)
    }
    contentItem: ColumnLayout {
        id: form
        spacing: 15
        RowLayout {
            spacing: 13
            EntryIcon { d: gate.d; glyph: "shield"; size: 41 }
            ColumnLayout {
                spacing: 4
                ZText {
                    d: gate.d; strong: true; px: 19; Layout.fillWidth: true
                    text: gate.offer.localOnly && gate.offer.known
                        ? (gate.watch ? d.t("允许这台 Mac 观看？","允許這部 Mac 檢視？","Allow this Mac to view?")
                                      : d.t("允许这台 Mac 连接？","允許這部 Mac 連線？","Allow this Mac to connect?"))
                        : gate.simple ? d.t("与附近的 Mac 配对","與附近的 Mac 配對","Pair with a nearby Mac")
                                     : gate.watch ? d.t("Mac 请求观看","Mac 要求檢視","Mac wants to view")
                                     : gate.offer.documentRequest ? d.t("Mac 请求发送并打开文档","Mac 要求傳送並開啟文件","Mac requests document access")
                                     : gate.offer.hd ? d.t("Mac 请求高清融合","Mac 要求高畫質融合","Mac requests HD fusion")
                                     : d.t("来自 Mac 的连接请求","來自 Mac 的連線要求","Connection request from Mac")
                }
                ZText {
                    d: gate.d; muted: true; Layout.fillWidth: true; wrap: true
                    text: gate.offer.localOnly
                        ? d.t("已开启每次确认。仅在你刚刚发起连接时允许。","已開啟每次確認。僅在你剛剛發起連線時允許。","Confirmation is on. Only allow a connection you just requested.")
                        : gate.nearby ? d.t("在 Mac 输入下方配对码，或直接点允许。","在 Mac 輸入下方配對碼，或直接點允許。","Enter this code on your Mac or choose Allow here.")
                        : d.t("请逐段比对两台设备的代码，均一致后再允许。","請逐段比對兩部裝置的代碼，均一致後再允許。","Match both groups with the Mac before allowing access.")
                }
            }
            ZText { d: gate.d; text: (gate.offer.seconds || 0) + " s"; muted: true }
        }
        Rectangle {
            visible: gate.nearby; Layout.fillWidth: true
            implicitHeight: 76; radius: 12; color: gate.d.faint
            ZText {
                objectName: "nearbyCode"; anchors.centerIn: parent
                d: gate.d; px: 34; strong: true; font.family: "Consolas"
                font.letterSpacing: 5
                text: gate.nearby ? gate.offer.pin.slice(0, 3) + " " + gate.offer.pin.slice(3) : ""
                Accessible.name: gate.d.t("配对码","配對碼","Pairing code")
            }
        }
        ZToggle {
            objectName: "rememberNearby"
            Layout.fillWidth: true; d: gate.d
            visible: gate.simple && gate.canRemember
            on: !!gate.offer.savePersonal
            text: d.t("记住这台 Mac","記住這台 Mac","Remember this Mac")
            caption: gate.watch ? d.t("仅允许观看。","僅允許檢視。","Allow viewing only.")
                : on ? d.t("以后免确认，允许控制、读写文件和转发端口。AI Agent 默认关闭。","以後免確認，允許控制、讀寫檔案和轉發連接埠。AI Agent 預設關閉。","Allow future control, file access and port forwarding. AI Agent stays off.")
                : d.t("仅本次控制，不保存设备授权。","僅本次控制，不儲存裝置授權。","Allow control once without saving access.")
            onUpdateValue: value => { gate.s.rememberNearby(gate.ticket, value) }
        }
        RowLayout {
            visible: !gate.simple
            Layout.fillWidth: true; spacing: 10
            Repeater {
                model: 2
                Rectangle {
                    required property int index
                    Layout.fillWidth: true; implicitHeight: 46; radius: 10; color: gate.d.faint
                    ZText {
                        d: gate.d; objectName: "consentCode" + parent.index
                        anchors.fill: parent; anchors.margins: 5; horizontalAlignment: Text.AlignHCenter
                        font.family: "Consolas"; px: 16; strong: true
                        fontSizeMode: Text.HorizontalFit; minimumPixelSize: 12
                        text: gate.codes[parent.index] || ""
                    }
                }
            }
        }
        Flickable {
            id: scroll; objectName: "consentScroll"
            visible: !gate.simple
            Layout.fillWidth: true; Layout.fillHeight: true
            Layout.minimumHeight: 90; implicitHeight: body.implicitHeight
            clip: true; contentHeight: body.implicitHeight
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar {
                objectName: "consentScrollBar"
                policy: scroll.contentHeight > scroll.height + 1 ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff
            }
            ColumnLayout {
                id: body
                width: scroll.width - (scroll.contentHeight > scroll.height ? 12 : 0)
                spacing: 10
                ZText {
                    d: gate.d; visible: !!gate.offer.oneUse
                    Layout.fillWidth: true; wrap: true; muted: true; px: 12
                    text: d.t("仅限这次连接，原有授权不变。","僅限這次連線，原有授權不變。","This session only. Saved access stays unchanged.") +
                          (d.savedExtras(gate.maximum) ? " " + d.t("对方还申请了","對方還申請了","Also requested") + " · " + d.savedExtras(gate.maximum) : "")
                }
                ZChoice {
                    d: gate.d; objectName: "consentPreset"; spread: true
                    Layout.fillWidth: true; visible: !gate.watch && !!(gate.maximum & 4)
                    current: gate.scope === (3 & gate.maximum) ? 0 : gate.scope === gate.office ? 1 : gate.scope === gate.full ? 2 : -1
                    options: {
                        const a = [[0, d.t("仅观看","僅檢視","View only")], [1, d.t("日常办公","日常辦公","Office")]]
                        if (gate.full !== gate.office) a.push([2, d.t("办公与高清融合","辦公與高畫質融合","Office + HD")])
                        return a
                    }
                    onPicked: value => {
                        gate.select(value === 0 ? 3 : value === 1 ? gate.office : gate.full)
                        gate.documents = gate.writeback = gate.recycle = false
                    }
                }
                ZText {
                    objectName: "consentScopeHint"
                    Layout.fillWidth: true; wrap: true; d: gate.d; muted: true
                    text: !(gate.scope & 3)
                        ? d.t("请至少选择一种画面。","請至少選擇一種畫面。","Choose at least one view.")
                        : !(gate.scope & ~3) ? d.t("只共享画面，无法操作键鼠、打开应用或访问数据。","只分享畫面，無法操作鍵鼠、開啟應用程式或存取資料。","Screen only. No input, launch or data access.")
                        : gate.offer.hd && gate.scope === gate.office
                            ? d.t("日常办公使用标准融合。选择「办公与高清融合」可允许本次将窗口移到虚拟显示器。",
                                  "日常辦公使用標準融合。選擇「辦公與高畫質融合」可允許本次將視窗移到虛擬顯示器。",
                                  "Office uses standard fusion. Choose Office + HD to allow moving windows to a virtual display for this session.")
                        : gate.scope === gate.office ? d.t("共享画面，允许键鼠操作及已授权的应用启动。","分享畫面，允許鍵鼠操作與已授權的程式啟動。","Share the screen and allow input and permitted app launches.")
                        : gate.scope === gate.full ? d.t("仅本次允许将窗口移至虚拟显示器。文件和 Agent 权限另选。","僅本次允許將視窗移至虛擬顯示器。檔案與 Agent 權限另選。","Move windows to a virtual display this session only. File and agent access are separate.")
                        : gate.details ? d.t("使用下方自定义权限。","使用下方自訂權限。","Using custom permissions below.")
                        : gate.selectionLabel()
                }
                ZButton {
                    d: gate.d; small: true; objectName: "documentPreset"
                    visible: !!gate.offer.documentRequest && !gate.watch && (gate.maximum & 8206) === 8206
                    text: gate.canOpen && gate.documents
                        ? d.t("已选择接收并打开文档","已選取接收並開啟文件","Receive and open selected")
                        : d.t("选择办公并仅本次接收、打开文档","選取辦公並僅本次接收、開啟文件","Select Office + receive and open this session")
                    enabled: !gate.canOpen || !gate.documents
                    onClicked: {
                        gate.extra = 0
                        gate.select(gate.office | 8192)
                        gate.documents = gate.canOpen
                        gate.details = true
                    }
                }
                ZButton {
                    d: gate.d; small: true; quiet: true; visible: !gate.watch
                    objectName: "consentDetails"; glyph: gate.details ? "back" : "prefs"
                    text: gate.details ? d.t("收起自定义权限","收合自訂權限","Hide custom permissions")
                                       : d.t("自定义权限","自訂權限","Customize permissions")
                    onClicked: gate.details = !gate.details
                }
                GridLayout {
                    id: permissions
                    columns: 2; uniformCellWidths: true; columnSpacing: 25; rowSpacing: 1
                    Layout.fillWidth: true; visible: gate.details && !gate.watch
                    Permission { bit: 1; text: d.t("整屏桌面","整個桌面","Entire desktop") }
                    Permission { bit: 2; text: d.t("窗口融合","視窗融合","Window fusion") }
                    Permission { bit: 4; text: d.t("键盘和鼠标","鍵盤和滑鼠","Keyboard and mouse") }
                    Permission { bit: 8; text: d.t("启动应用","啟動應用程式","Launch apps") }
                    Permission { bit: 65536; text: d.t("高清融合移动窗口","高畫質融合移動視窗","Move windows for HD") }
                    Permission { bit: 32768; text: d.t("声音（含系统）","聲音（含系統）","Audio incl. system") }
                    Permission { bit: 512; text: d.t("剪贴板文字","剪貼簿文字","Clipboard text") }
                    Permission { bit: 1024; text: d.t("剪贴板图片","剪貼簿圖片","Clipboard images") }
                    Permission { bit: 4096; text: d.t("从本机读取文件","從本機讀取檔案","Read files on this PC") }
                    Permission { bit: 8192; text: d.t("在本机新建文件","在本機新增檔案","Add files on this PC") }
                    Permission { bit: 2048; text: d.t("剪贴板文件","剪貼簿檔案","Clipboard files") }
                    ZToggle {
                        visible: !gate.offer.oneUse || !!(gate.maximum & 8192)
                        d: gate.d; enabled: gate.canOpen; on: gate.documents; Layout.fillWidth: true
                        text: d.t("打开收到的文档","開啟收到的文件","Open received documents")
                        onUpdateValue: value => gate.documents = value
                    }
                    ZToggle {
                        objectName: "permissionWriteback"
                        visible: !gate.offer.oneUse || (gate.maximum & 12288) === 12288
                        d: gate.d; enabled: gate.canEdit; on: gate.writeback; Layout.fillWidth: true
                        text: d.t("允许写回","允許寫回","Write back changes")
                        onUpdateValue: value => gate.writeback = value
                    }
                    ZToggle {
                        visible: !gate.offer.oneUse || (gate.maximum & 12288) === 12288
                        d: gate.d; enabled: gate.canEdit; on: gate.recycle; Layout.fillWidth: true
                        text: d.t("可恢复移除","可還原移除","Recoverable removal")
                        onUpdateValue: value => gate.recycle = value
                    }
                    Permission { bit: 16; text: d.t("Agent 查询","Agent 查詢","Agent queries") }
                    Permission { bit: 32; text: d.t("窗口截图","視窗截圖","Window screenshots") }
                    Permission { bit: 64; text: d.t("Agent 操作","Agent 操作","Agent actions") }
                    Permission { bit: 128; text: d.t("后台 Agent","背景 Agent","Background agent") }
                    Permission { bit: 16384; text: d.t("指定端口转发","指定連接埠轉送","Specific TCP ports") }
                    ZInput {
                        id: ports
                        d: gate.d; visible: !!(gate.scope & 16384); Layout.fillWidth: true
                        maximumLength: 96; placeholderText: d.t("本机端口，如 3000,4000","本機連接埠，如 3000,4000","Local ports, e.g. 3000,4000")
                    }
                }
                ZText {
                    d: gate.d; wrap: true; Layout.fillWidth: true; visible: !!(gate.scope & 12288)
                    text: d.t("本次文件范围  ","本次檔案範圍  ","Files this time  ") + (gate.offer.folder || "Exchange")
                }
                Rectangle { color: gate.d.line; implicitHeight: 1; Layout.fillWidth: true }
                ZText {
                    objectName: "oneTimeHint"; d: gate.d
                    visible: !!gate.offer.confirmed && !gate.canRemember
                    Layout.fillWidth: true; wrap: true; muted: true; px: 12
                    text: gate.offer.account || gate.offer.folder
                        ? d.t("此连接只能授权一次，断开后需要重新确认。","此連線僅能授權一次，中斷後需要重新確認。","This connection allows one-time access only.")
                        : d.t("Mac 未启用配对记忆。若要无人值守，请在 Mac 上打开「在这台 Mac 上记住配对」，然后重新配对。",
                              "Mac 未開啟配對記憶。若要無人值守，請在 Mac 上開啟「在這部 Mac 上記住配對」，然後重新配對。",
                              "For unattended access, turn on “Remember pairings on this Mac” on the Mac and pair again.")
                }
                ZToggle {
                    objectName: "consentRemember"
                    d: gate.d; Layout.fillWidth: true; visible: gate.canRemember
                    text: gate.offer.returning
                        ? d.t("更新此 Mac 的无人值守授权","更新此 Mac 的無人值守授權","Replace saved access for this Mac")
                        : d.t("允许此 Mac 无人值守连接","允許此 Mac 無人值守連線","Allow unattended access from this Mac")
                    caption: gate.remember
                        ? d.t("断开后自动待命。仅记住所选的画面和办公权限，额外项目需另选。","中斷後自動待命。僅記住所選畫面與辦公權限，額外項目需另選。","Stay available after disconnecting. Only selected viewing and office rights are saved by default.")
                        : gate.offer.returning
                        ? d.t("本次选择只对当前连接生效，原权限和到期日不变。","本次選擇僅限目前連線，原權限與到期日不變。","These changes apply once. Saved access and expiry stay the same.")
                        : d.t("关闭时仅允许本次连接。","關閉時僅允許本次連線。","Leave off for a one-time session.")
                    on: gate.remember
                    onUpdateValue: value => { gate.remember = value; gate.extra = 0; gate.select(gate.scope) }
                }
                ZChoice {
                    objectName: "consentDuration"
                    d: gate.d; visible: gate.remember; Layout.fillWidth: true; spread: true
                    current: gate.duration
                    options: [[7, d.t("7 天","7 天","7 days")], [30, d.t("30 天","30 天","30 days")],
                              [90, d.t("90 天","90 天","90 days")], [-1, d.t("长期","長期","Until revoked")]]
                    onPicked: value => gate.duration = value
                }
                ZText {
                    d: gate.d; muted: true; wrap: true; Layout.fillWidth: true
                    visible: gate.remember && !!(gate.scope & gate.persistentMask)
                    text: d.t("以后连接也允许（仅指定交换目录）","日後連線也允許（僅指定交換目錄）","Also allow on future visits (Exchange only for files)")
                }
                GridLayout {
                    columns: 2; uniformCellWidths: true; columnSpacing: 20
                    visible: gate.remember; Layout.fillWidth: true
                    Retain { bit: 32768; text: d.t("声音","聲音","Audio") }
                    Retain { bit: 512; text: d.t("剪贴板文字","剪貼簿文字","Clipboard text") }
                    Retain { bit: 1024; text: d.t("剪贴板图片","剪貼簿圖片","Clipboard images") }
                    Retain { bit: 4096; text: d.t("读取文件","讀取檔案","Read files") }
                    Retain { bit: 8192; text: d.t("新建文件","新增檔案","Add files") }
                    Retain { bit: 2048; text: d.t("剪贴板文件","剪貼簿檔案","Clipboard files") }
                }
            }
        }
        // Keep the separate, expiring handoff visible at decision time. The
        // background permission alone never enables a later connection.
        Permission {
            id: handoff
            bit: 256
            visible: !gate.simple && gate.canOfferHandoff && !!(gate.scope & 128)
            text: d.t("Agent 单次接入","Agent 單次接入","One agent connection")
            caption: !(gate.scope & 2)
                ? d.t("需先开启窗口融合。","需先開啟視窗融合。","Enable window fusion first.")
                : !(gate.remember || gate.offer.returning)
                ? d.t("需先允许此 Mac 无人值守连接。","需先允許此 Mac 無人值守連線。","First allow unattended access from this Mac.")
                : on ? d.t("交接后 15 分钟内，此 Mac 可后台接入一次。","交接後 15 分鐘內，此 Mac 可背景接入一次。","This Mac can connect once in the background within 15 minutes of handoff.")
                     : d.t("当前只允许本次会话。开启后，此 Mac 可在交接后 15 分钟内后台接入一次。",
                           "目前只允許本次連線。開啟後，此 Mac 可在交接後 15 分鐘內背景接入一次。",
                           "Background access ends with this session. Enable to allow one connection within 15 minutes of handoff.")
        }
        RowLayout {
            Layout.fillWidth: true; spacing: 10
            ZText {
                objectName: "consentDecisionHint"
                d: gate.d; Layout.fillWidth: true; wrap: true; px: 12
                color: gate.invalid ? d.danger : gate.writeback || gate.recycle ? d.warning : d.quiet
                text: gate.invalid ? d.t("请检查权限和端口。","請檢查權限和連接埠。","Check permissions and ports.")
                    : gate.simple ? d.t("只允许你认识的设备。","只允許你認識的裝置。","Only allow a Mac you recognize.")
                    : !gate.offer.confirmed ? d.t("等待 Mac 确认代码…","等候 Mac 確認代碼…","Waiting for Mac confirmation…")
                    : gate.writeback || gate.recycle
                       ? (gate.writeback && gate.recycle
                          ? d.t("本次允许写回和移除文件","本次允許寫回和移除檔案","File changes and removal allowed this session")
                          : gate.writeback
                          ? d.t("本次允许写回文件","本次允許寫回檔案","File changes allowed this session")
                          : d.t("本次允许移除文件","本次允許移除檔案","File removal allowed this session"))
                         + (gate.remember ? d.t(" · 保存所选授权"," · 儲存所選授權"," · Saving chosen access") : "")
                    : gate.remember ? d.t("可在设备页随时撤销。","可在裝置頁隨時撤銷。","Revoke at any time in Devices.")
                    : d.t("仅本次连接","僅本次連線","This session only")
            }
            ZButton {
                id: reject
                objectName: "consentDeny"; d: gate.d; danger: true
                text: d.t("拒绝","拒絕","Deny")
                onClicked: gate.deny()
            }
            ZButton {
                d: gate.d; objectName: "consentAllow"; primary: true
                enabled: !!gate.offer.confirmed && !!(gate.scope & 3)
                text: gate.simple ? d.t("允许","允許","Allow") : d.t("允许连接","允許連線","Allow")
                onClicked: gate.allow()
            }
        }
    }
}
