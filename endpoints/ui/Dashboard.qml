pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

PageFlow {
    id: home
    objectName: "dashboard"
    readonly property Design ui: d
    readonly property var s: ui.session
    property bool listen: true
    property bool accountMode: false
    readonly property bool useService: s.selfHosted || (accountMode && !s.busy)
    property bool editing: false
    property string removeKey: ""
    property string groupFilter: ""
    property string search: ""
    readonly property var filtered: s.devices.filter(m => ui.match(search, m.name + " " + m.group) && (!groupFilter || m.group === groupFilter))
    signal page(int section)
    signal toast(string message)
    function pair() {
        if (!s.busy && address.text.trim())
            s.connectHost((listen ? "listen@" : "") + address.text.trim())
    }
    function copyAddress() {
        ui.shell.copyText(address.text)
        toast(ui.t("已复制地址","已複製位址","Address copied"))
    }
    function focusAddress() { if (!s.busy) { accountMode = false; address.forceActiveFocus(); address.selectAll() } }
    Connections {
        target: home.s
        function onChanged() {
            if (!home.s.connected) home.editing = false
        }
    }

    Rectangle {
        Layout.fillWidth: true
        implicitHeight: Math.max(149, hero.implicitHeight + 42)
        radius: 17
        gradient: Gradient {
            orientation: Gradient.Horizontal
            GradientStop { position: 0; color: home.ui.lead }
            GradientStop { position: 1; color: home.ui.end }
        }
        border.width: home.ui.contrast ? 1 : 0
        border.color: home.ui.line
        ColumnLayout {
            id: hero
            x: 23; anchors.verticalCenter: parent.verticalCenter
            width: parent.width - (art.visible ? 228 : 46)
            spacing: 9
            RowLayout {
                spacing: 6
                Glyph { name: home.s.connected ? "link" : "devices"; ink: home.ui.accent; size: 16 }
                ZText {
                    d: home.ui; strong: true; px: 12; color: d.accent
                    text: home.s.connected ? d.state() : home.useService ? d.t("自建服务  /  账号","自建服務  /  帳號","SELF-HOSTED  /  ACCOUNT") : d.t("附近设备  /  局域网","附近裝置  /  區域網路","NEARBY  /  LOCAL NETWORK")
                }
            }
            ZText {
                d: home.ui; px: 24; strong: true; Layout.fillWidth: true
                text: home.s.connected ? home.s.deviceName : home.s.busy ? d.t("建立安全连接","建立安全連線","Pair your devices")
                    : d.t("在 Mac 上使用 Windows","在 Mac 上使用 Windows","Use Windows on your Mac")
            }
            ZText {
                d: home.ui; muted: true; wrap: true; Layout.fillWidth: true
                text: home.s.connected ?
                    (home.s.transfersOnly ? d.t("画面已收起。仅保留获准的文件传输和端口转发。","畫面已收起。僅保留獲准的檔案傳輸和連接埠轉送。","The desktop is hidden. Only authorized file transfers and ports remain available.")
                    : home.s.inBackground ? d.t("画面已收起。获得授权的 Agent 仍可工作。","畫面已收起。已授權的 Agent 仍能工作。","Video is off. Authorized agents can still work.")
                    : (d.allowed(4) ? d.t("共享当前桌面，本机键鼠优先","共享目前桌面，本機鍵盤和滑鼠優先","Shared session · Local input takes priority")
                                   : d.t("仅查看 · Windows 未授权输入","僅檢視 · Windows 未授權輸入","View only · Input is disabled")))
                    : home.useService ? d.t("选择信任的服务，连接自己的 Windows，或用一次性协助码临时访问。","選擇信任的服務，連接自己的 Windows，或以單次協助碼暫時存取。","Choose your own server to connect to your devices or offer one-time assistance.")
                    : d.t("两台设备接入同一网络。查看整个桌面，或让两个系统的应用并排工作。","兩部裝置連上同一網路。檢視整個桌面，或讓兩個系統的應用程式並排工作。","Join the same network. Use the full desktop or work with individual windows side by side.")
            }
            RowLayout {
                visible: home.s.connected
                spacing: 8; Layout.topMargin: 4
                ZButton { d: home.ui; visible: home.s.inBackground; text: home.s.transfersOnly ? d.t("重新显示桌面","重新顯示桌面","Show desktop") : d.t("接管并显示","接管並顯示","Take over"); primary: true; glyph: "play"; onClicked: home.s.setBackground(false) }
                ZButton { d: home.ui; visible: d.allowed(3) && !home.s.inBackground; text: d.modeTitle; glyph: home.s.fusion ? "pc" : "fusion"; primary: true; onClicked: home.s.switchMode() }
                ZButton { d: home.ui; visible: home.s.fusion && !home.s.inBackground; text: d.t("应用","應用程式","Apps"); glyph: "grid"; onClicked: home.page(1) }
                ZButton { d: home.ui; text: d.stopTitle; danger: true; glyph: "off"; onClicked: home.s.disconnectHost() }
            }
        }
        ScreenArt {
            id: art
            d: home.ui
            visible: parent.width >= (home.s.connected && home.ui.lang === "en" ? 640 : 525)
            anchors.right: parent.right; anchors.rightMargin: 22
            anchors.verticalCenter: parent.verticalCenter
        }
    }

    Box {
        d: home.ui
        visible: !home.s.connected
        RowLayout {
            PanelTitle { d: home.ui; text: d.t("连接设备","連接裝置","Connect a device") }
            ZChoice {
                d: home.ui
                enabled: !home.s.busy
                current: home.useService ? "service" : home.listen
                options: [[true, d.t("由 Windows 发起","由 Windows 發起","From Windows")], [false, d.t("由 Mac 发起","由 Mac 發起","From Mac")], ["service", d.t("自建服务","自建服務","Server")]]
                onPicked: value => {
                    home.accountMode = value === "service"
                    if (home.accountMode) {
                        home.s.findHosts(false)
                        return
                    }
                    if (home.listen !== value) {
                        home.s.findHosts(false)
                        home.listen = value
                        address.text = value ? home.s.localAddress : ""
                        home.focusAddress()
                    }
                }
            }
        }
        AccountPane { d: home.ui; visible: home.useService }
        RowLayout {
            visible: !home.useService
            spacing: 8
            ZInput {
                id: address
                objectName: "pairAddress"
                d: home.ui; glyph: "link"; code: true
                Layout.fillWidth: true
                enabled: !home.s.busy
                text: home.s.localAddress
                maximumLength: 80
                placeholderText: home.listen ? "Mac IPv4:48730" : "Windows IPv4:48730"
                onAccepted: home.pair()
            }
            ZButton { d: home.ui; visible: !home.listen && !home.s.busy; glyph: "search"
                text: home.s.finding ? d.t("停止查找","停止尋找","Stop") : d.t("查找附近设备","尋找附近裝置","Find nearby")
                onClicked: home.s.findHosts(!home.s.finding) }
            ZButton { d: home.ui; glyph: "copy"; hint: d.t("复制本机地址","複製本機位址","Copy Mac address"); visible: home.listen; enabled: !!address.text; onClicked: home.copyAddress() }
            ZButton {
                d: home.ui
                objectName: "connect"
                enabled: home.s.busy || !!address.text.trim()
                text: home.s.busy ? d.stopTitle : home.listen ? d.t("等待连接","等候連線","Listen") : d.t("连接","連線","Connect")
                glyph: home.s.busy ? "off" : "arrow"
                primary: !home.s.busy; danger: home.s.busy
                onClicked: home.s.busy ? home.s.disconnectHost() : home.pair()
            }
        }
        ZText {
            d: home.ui; muted: true; px: 12; wrap: true; Layout.fillWidth: true
            visible: !home.s.busy && !home.useService
            text: home.listen
                ? d.t("点「等待连接」，在 Windows 端输入上方地址。核对两组代码后在两端确认。","點「等候連線」，在 Windows 端輸入上方位址。核對兩組代碼後在兩端確認。","Select Listen, then enter this address on Windows. Check both codes and approve on both devices.")
                : home.s.finding ? d.t("正在查找附近的 Windows，最多 12 秒。选中地址后仍需核对身份。","正在尋找附近的 Windows，最多 12 秒。選取位址後仍需核對身分。","Looking for nearby PCs for 12 seconds. Always verify both codes.")
                : d.t("在 Windows 点「等待连接」。输入地址，或在 Windows 勾选允许发现后查找。","在 Windows 點「等候連線」。輸入位址或在 Windows 允許探索後尋找。","Select Listen on Windows. Enter its address or allow discovery there and select Find nearby.")
        }
        Repeater {
            model: home.s.nearby
            delegate: ZButton {
                required property string modelData
                d: home.ui; visible: !home.listen && !home.s.busy
                glyph: "pc"; text: modelData + d.t("  ·  填入地址","  ·  填入位址","  ·  Use address")
                onClicked: {
                    address.text = modelData
                    home.s.findHosts(false)
                    home.focusAddress()
                }
            }
        }
        ZText {
            d: home.ui; strong: true; color: home.s.busy ? d.accent : d.danger
            visible: !!text; wrap: true; Layout.fillWidth: true; text: d.notice
        }
        ZToggle {
            d: home.ui; Layout.fillWidth: true; visible: !home.s.busy && !home.useService
            text: d.t("使用钥匙串保存本机配对密钥","使用鑰匙圈儲存本機配對金鑰","Use Keychain for a persistent Mac identity")
            caption: d.t("默认仅本次。常用设备需在 Windows 同时选择信任，30 天内可快速连接。","預設僅限本次。Windows 同時選擇信任後，30 天內可快速連線。","Off by default. Trust this Mac on Windows as well to reconnect for 30 days.")
            on: !!d.pref.lanKey
            onUpdateValue: value => home.s.setPreference("lanKey", value)
        }
        Rectangle {
            Layout.fillWidth: true
            color: home.ui.faint; radius: 9; implicitHeight: codes.implicitHeight + 18
            visible: !!home.ui.codes
            ZText {
                id: codes
                d: home.ui; font.family: "Menlo"; px: 17; strong: true
                width: parent.width - 24
                anchors.centerIn: parent; horizontalAlignment: Text.AlignHCenter
                text: d.codes; wrap: true
            }
        }
        RowLayout {
            visible: home.s.checkCodes
            Layout.fillWidth: true
            ZText {
                d: home.ui; Layout.fillWidth: true; muted: true; wrap: true; px: 12
                text: (home.useService || d.pref.lanKey) ? "Mac  ·  " + home.s.localKey : d.t("仅本次授权","僅本次授權","One-time approval")
            }
            ZButton { d: home.ui; danger: true; text: d.t("不一致","不一致","Mismatch"); onClicked: home.s.disconnectHost() }
            ZButton { d: home.ui; primary: true; glyph: "tick"; text: d.t("两组代码一致","兩組代碼一致","Both codes match")
                objectName: "pairConfirm"; onClicked: home.s.confirmPeer() }
        }
    }

    Box {
        d: home.ui
        visible: home.s.connected
        RowLayout {
            PanelTitle { d: home.ui; text: d.t("会话详情","工作階段詳細資訊","Session details"); glyph: "link" }
            ZButton {
                d: home.ui; glyph: "pin"; small: true
                visible: !home.s.selfHosted
                text: d.t("设备名称与分组","裝置名稱和群組","Name & group")
                onClicked: {
                    home.editing = !home.editing
                    if (home.editing) {
                        deviceName.text = home.s.deviceName
                        group.text = home.s.deviceGroup
                        deviceName.forceActiveFocus()
                        deviceName.selectAll()
                    }
                }
            }
        }
        RowLayout {
            visible: home.editing
            ZInput { id: deviceName; d: home.ui; maximumLength: 48; placeholderText: d.t("设备名称","裝置名稱","Device name"); Layout.fillWidth: true }
            ZInput { id: group; d: home.ui; maximumLength: 42; placeholderText: d.t("分组","群組","Group"); Layout.fillWidth: true }
            ZButton { d: home.ui; primary: true; text: d.t("保存","儲存","Save"); enabled: !!deviceName.text.trim(); onClicked: { home.s.saveDevice(deviceName.text, group.text); home.editing = false } }
        }
        ZText {
            d: home.ui; text: home.s.route + (home.s.video.controlMs >= 0 ? "    ·    RTT " + home.s.video.controlMs + " ms   ·    " + home.s.video.mbps.toFixed(2) + " Mbps" : ""); visible: !!text; wrap: true; muted: true; px: 12; Layout.fillWidth: true
        }
        ZText {
            d: home.ui; text: d.notice; visible: !!text; wrap: true; color: d.warning; Layout.fillWidth: true
        }
        Repeater {
            model: home.s.monitors
            RowLayout {
                required property var modelData
                required property int index
                id: screenRow
                spacing: 10
                EntryIcon { d: home.ui; glyph: "pc"; size: 35 }
                ColumnLayout {
                    spacing: 3
                    ZText { d: home.ui; text: d.screen(screenRow.modelData, screenRow.index); strong: true }
                    ZText {
                        d: home.ui; text: screenRow.modelData.width + " × " + screenRow.modelData.height + "   ·   " + Math.round(screenRow.modelData.dpi / 96 * 100) + "%"
                        px: 12; muted: true; Layout.fillWidth: true
                    }
                }
                Item { Layout.fillWidth: true }
                ZButton {
                    d: home.ui; visible: home.s.fusion && d.allowed(1) && !home.s.inBackground
                    text: d.t("临时查看","暫時檢視","Preview"); small: true
                    onClicked: home.s.showDesktop(screenRow.modelData.display, true, false)
                }
                ZButton {
                    d: home.ui; visible: d.allowed(1) && !home.s.inBackground
                    selected: !home.s.allScreens && screenRow.modelData.display === home.s.selectedScreen && (!home.s.fusion || home.s.preview)
                    text: d.t("整屏","整個桌面","Desktop"); small: true; glyph: selected ? "tick" : "expand"
                    onClicked: home.s.showDesktop(screenRow.modelData.display, false, false)
                }
            }
        }
        Flow {
            Layout.fillWidth: true; Layout.preferredHeight: childrenRect.height; spacing: 7
            ZButton {
                d: home.ui; text: d.t("全部显示器","所有顯示器","All displays"); small: true; glyph: "devices"; selected: home.s.allScreens
                visible: home.s.monitors.length > 1 && d.allowed(1) && !home.s.inBackground
                onClicked: home.s.showDesktop("", home.s.fusion, true)
            }
            ZButton { d: home.ui; small: true; visible: home.s.preview; text: d.previewTitle; onClicked: home.s.hidePreview() }
            ZButton {
                d: home.ui; visible: !!home.s.layoutDisplay && d.allowed(65536); small: true; glyph: "back"
                text: d.t("还原高清窗口","還原高畫質視窗","Restore HD windows"); onClicked: home.s.restoreLayout()
            }
        }
    }
    RowLayout {
        PanelTitle {
            d: home.ui
            text: d.t("我的设备","我的裝置","My devices")
            hint: home.s.devices.length + ""
        }
        ZInput {
            d: home.ui; visible: home.s.devices.length > 2; glyph: "search"
            placeholderText: d.t("搜索名称或分组","搜尋名稱或群組","Name or group")
            Layout.preferredWidth: 190; implicitHeight: 31; onTextEdited: home.search = text
        }
        ZButton {
            d: home.ui; small: true; glyph: d.pref.listMode ? "grid" : "panel"
            hint: d.t("切换列表密度","切換清單密度","Switch list density")
            onClicked: home.s.setPreference("listMode", !d.pref.listMode)
        }
    }
    Box {
        d: home.ui; visible: !home.filtered.length
        RowLayout {
            spacing: 14
            EntryIcon { d: home.ui; size: 39; glyph: "pc" }
            ZText {
                d: home.ui; wrap: true; muted: true; Layout.fillWidth: true
                text: home.s.devices.length ? d.t("没有匹配的设备","沒有相符的裝置","No matching devices")
                    : d.t("首次配对后可保存设备。未建立信任时，每次连接都要确认。","首次配對後可儲存裝置。未建立信任時，每次連線都要確認。","Your paired devices appear here. Each session needs confirmation unless both devices agree to trust.")
            }
        }
    }
    Repeater {
        model: home.filtered
        Box {
            id: device
            required property var modelData
            d: home.ui
            inset: d.pref.listMode ? 10 : 16
            RowLayout {
                spacing: 10
                EntryIcon { d: home.ui; glyph: "pc"; size: d.pref.listMode ? 29 : 39 }
                ColumnLayout {
                    Layout.fillWidth: true; spacing: 4
                    ZText { d: home.ui; text: device.modelData.name + (device.modelData.trusted ? d.t(" · 已配对"," · 已配對"," · Paired") : ""); strong: true; Layout.fillWidth: true }
                    ZText {
                        d: home.ui; text: (device.modelData.group ? device.modelData.group + "   ·   " : "") + Qt.formatDateTime(new Date(device.modelData.last), "MM/dd hh:mm")
                        muted: true; px: 12; Layout.fillWidth: true
                    }
                }
                ZButton {
                    d: home.ui; glyph: "pin"; small: true; selected: !!device.modelData.pinned; quiet: true
                    hint: selected ? d.t("取消固定","取消釘選","Unpin") : d.t("固定设备","釘選裝置","Pin device")
                    onClicked: home.s.pinDevice(device.modelData.key)
                }
                ZButton {
                    d: home.ui; glyph: "trash"; small: true; quiet: true
                    hint: d.t("忘记设备","忘記裝置","Forget device")
                    onClicked: home.removeKey = device.modelData.key
                }
                ZButton {
                    d: home.ui; small: d.pref.listMode; enabled: !home.s.busy && !home.s.connected
                    text: device.modelData.listen ? d.t("等候设备","等候裝置","Listen") : d.t("重新连接","重新連線","Reconnect")
                    onClicked: home.s.reconnect(device.modelData.key)
                }
            }
            RowLayout {
                visible: home.removeKey === device.modelData.key
                ZText {
                    d: home.ui; wrap: true; Layout.fillWidth: true; text: d.t("移除本机记录和应用偏好？","移除本機記錄與應用程式偏好？","Remove this local record and its app preferences?")
                }
                ZButton { d: home.ui; small: true; text: d.t("取消","取消","Cancel"); onClicked: home.removeKey = "" }
                ZButton { d: home.ui; small: true; danger: true; text: d.t("移除","移除","Remove"); onClicked: { home.s.forget(home.removeKey); home.removeKey = "" } }
            }
        }
    }
}
