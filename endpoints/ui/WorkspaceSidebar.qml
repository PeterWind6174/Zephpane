pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Rectangle {
    id: bar
    objectName: "workspaceSidebar"
    required property Design d
    required property int section
    required property bool compact
    required property bool canExpand
    required property bool connected
    property string stopLabel: d.stopTitle
    property string sessionLabel: ""
    readonly property var service: d.hostSide ? d.session.server : d.session
    readonly property var account: (d.hostSide ? service.status : service.account) || ({})
    readonly property bool signedIn: !!account.state && !["form","failed","error"].includes(account.state)
    readonly property string username: d.accountProgress ? d.accountProgress
                                        : signedIn ? (account.login || (service.serviceProfile || {}).login || d.t("个人账号","個人帳號","My account"))
                                                : d.t("登录账号","登入帳號","Sign in")
    readonly property bool shortBar: height < (connected ? 690 : 615)
    signal navigate(int index)
    signal openAccount()
    signal stop()
    signal toggle()
    Layout.preferredWidth: compact ? 65 : d.lang === "en" ? 225 : 210
    Layout.fillHeight: true
    color: d.sidebar
    Rectangle { height: parent.height; width: 1; x: parent.width - 1; color: bar.d.line }

    component Nav: ZButton {
        required property int slot
        readonly property string name: bar.d.pages[slot].label
        objectName: "nav" + slot
        d: bar.d
        implicitHeight: bar.shortBar ? 36 : 43
        Layout.fillWidth: true
        Layout.leftMargin: bar.compact ? 11 : 14; Layout.rightMargin: Layout.leftMargin
        glyph: bar.d.pages[slot].icon
        text: bar.compact ? "" : name
        hint: name + (Qt.platform.os === "osx" ? "   ⌘" : "   Ctrl+") + (bar.d.primaryPages.indexOf(slot) + 1)
        showHint: bar.compact
        quiet: true; start: !bar.compact; selected: (bar.section === 5 ? 3 : bar.section) === slot
        navigation: true; labelSize: d.lang === "en" ? 13 : 14
        onClicked: bar.navigate(slot)
    }
    ColumnLayout {
        anchors.fill: parent; anchors.topMargin: bar.shortBar ? 8 : 14; anchors.bottomMargin: 12
        spacing: bar.shortBar ? 3 : 5
        RowLayout {
            objectName: "brandRow"
            Layout.alignment: Qt.AlignHCenter
            Layout.bottomMargin: bar.shortBar ? 5 : 14
            Layout.topMargin: !bar.shortBar && !bar.compact ? 11 : 0
            spacing: 8
            Image {
                visible: !bar.compact
                source: "marks/Ribbon.svg"; sourceSize.width: 82; sourceSize.height: 82
                Layout.preferredWidth: 36; Layout.preferredHeight: 36
            }
            ZText { d: bar.d; text: "Zephpane"; visible: !bar.compact; px: 19; strong: true; font.letterSpacing: -0.7 }
            ZButton {
                objectName: "sidebarToggle"; d: bar.d; glyph: "panel"; quiet: true
                enabled: bar.canExpand
                hint: d.t("折叠或展开侧栏","收合或展開側欄","Toggle sidebar")
                onClicked: bar.toggle()
            }
        }
        Nav { slot: 0 }
        Nav { slot: 6 }
        Nav { slot: 1 }
        Nav { slot: 4 }
        Nav { slot: 2 }
        Item { Layout.fillHeight: true }
        Rectangle {
            visible: bar.connected
            Layout.fillWidth: true; Layout.leftMargin: 12; Layout.rightMargin: 12
            implicitHeight: bar.compact ? 38 : bar.shortBar ? 65 : 80
            radius: 12; color: bar.d.panel; border.color: bar.d.line
            ColumnLayout {
                anchors.fill: parent; anchors.margins: bar.compact ? 2 : 7; spacing: 3
                RowLayout {
                    visible: !bar.compact
                    Layout.fillWidth: true; Layout.leftMargin: 6
                    Rectangle { implicitWidth: 7; implicitHeight: 7; radius: 4; color: bar.d.success }
                    ZText { d: bar.d; strong: true; text: bar.sessionLabel; Layout.fillWidth: true; px: 12 }
                }
                ZButton {
                    objectName: "stopSharing"
                    d: bar.d; glyph: "off"; danger: true; quiet: true; small: true
                    Layout.fillWidth: true
                    text: bar.compact ? "" : bar.stopLabel; hint: bar.stopLabel
                    onClicked: bar.stop()
                }
            }
        }
        Nav { slot: 7 }
        Nav {
            slot: 3
            Rectangle {
                readonly property var updateInfo: bar.d.session.updates.state
                visible: updateInfo.phase === "ready" || (updateInfo.phase === "available" && updateInfo.order >= 0)
                anchors.right: parent.right; anchors.rightMargin: bar.compact ? 4 : 14
                anchors.verticalCenter: parent.verticalCenter
                width: 7; height: 7; radius: 4; color: bar.d.focus
                Accessible.name: bar.d.updatesLabel(updateInfo)
            }
        }
        Rectangle {
            Layout.fillWidth: true; Layout.leftMargin: 18; Layout.rightMargin: 18
            Layout.topMargin: bar.shortBar ? 4 : 13; Layout.bottomMargin: 6
            color: bar.d.line; implicitHeight: 1
        }
        Button {
            id: profile
            objectName: "profileButton"
            Layout.fillWidth: true; Layout.leftMargin: 10; Layout.rightMargin: 10
            implicitHeight: 47; padding: 5; hoverEnabled: true
            Accessible.name: bar.username + " · " + bar.d.t("账号设置","帳號設定","Account settings")
            ToolTip.visible: hovered && bar.compact
            ToolTip.text: Accessible.name
            background: Rectangle {
                color: profile.hovered ? bar.d.hoverColor : "transparent"; radius: 10
                border.width: profile.visualFocus ? 2 : 0; border.color: bar.d.accent
            }
            contentItem: RowLayout {
                spacing: 10
                Rectangle {
                    Layout.alignment: Qt.AlignHCenter
                    implicitWidth: 34; implicitHeight: 34; radius: 17; color: bar.d.active
                    ZText { d: bar.d; anchors.centerIn: parent; visible: bar.signedIn; color: d.accent; strong: true; px: 15; text: Array.from(bar.username)[0] || "" }
                    Glyph { visible: !bar.signedIn; anchors.centerIn: parent; name: "user"; ink: bar.d.accent }
                    Rectangle {
                        anchors.bottom: parent.bottom; anchors.right: parent.right
                        width: 10; height: 10; radius: 5; border.width: 2; border.color: bar.d.sidebar
                        color: bar.account.state === "online" ? bar.d.success : bar.signedIn ? bar.d.warning : bar.d.dim
                    }
                }
                ColumnLayout {
                    visible: !bar.compact; spacing: 2; Layout.fillWidth: true
                    ZText { d: bar.d; strong: true; text: bar.username; Layout.fillWidth: true }
                    ZText {
                        d: bar.d; px: 11; muted: true; Layout.fillWidth: true
                        text: bar.signedIn || d.accountProgress ? d.t("自建服务账号","自建服務帳號","Self-hosted account")
                                          : d.t("账号设置","帳號設定","Account settings")
                    }
                }
                Glyph { visible: !bar.compact; name: "chevron"; size: 13; ink: bar.d.quiet }
            }
            onClicked: bar.openAccount()
        }
    }
}
