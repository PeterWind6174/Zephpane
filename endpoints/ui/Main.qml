pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ApplicationWindow {
    id: root
    required property var session
    required property var shell
    width: 1036; height: 706; minimumWidth: 812; minimumHeight: 555
    visible: true
    title: "Zephpane"
    color: design.canvas
    property int section: 0
    property bool autoTucked: false
    readonly property bool overlayActive: commands.visible || shelf.visible || chooser.visible ||
                                          review.visible || clipboard.visible ||
                                          incomingFiles.containsDrag || root.session.drops.hovering
    onVisibilityChanged: {
        if (root.visibility !== Window.Hidden && root.visibility !== Window.Minimized)
            autoTucked = false
    }
    Connections {
        target: root.session
        function onFirstPicture() {
            if (!root.session.connected || !design.pref.hideOnShare || !root.visible
                || root.visibility !== Window.Windowed || root.section !== 0
                || root.overlayActive) return
            root.autoTucked = true
            if (design.pref.keepMenu && root.shell.available) root.hide()
            else root.showMinimized()
        }
        function onChanged() {
            if (!root.autoTucked || root.session.connected) return
            root.autoTucked = false
            root.showNormal()
        }
    }
    readonly property bool compact: design.pref.compact || width < 920
    readonly property var pages: design.pages
    Design { id: design; session: root.session; shell: root.shell }
    DesktopReturnWindow { d: design }
    function navigate(page: int) {
        if (page === 10) { commands.open(); return }
        if (page < 0 || page >= pages.length) return
        if (page === 4) dataPage.tab = 0
        section = page
        if (page === 1 && session.fusion) apps.focusQuery()
    }
    function toast(message: string) {
        notification.showMessage(message)
    }
    Connections {
        target: root.shell
        function onNavigate(section: int) { root.navigate(section) }
    }
    Shortcut {
        sequences: ["Escape", "Ctrl+."]
        enabled: dashboard.visible && !root.overlayActive && root.session.opening &&
                 root.session.busy && !root.session.connected
        autoRepeat: false
        onActivated: root.session.cancelOpening()
    }
    Shortcut { sequence: "Ctrl+K"; onActivated: commands.open() }
    Shortcut { sequence: "Ctrl+Q"; onActivated: root.shell.exitApp() }
    Shortcut { sequence: "Ctrl+W"; onActivated: root.close() }
    Shortcut { sequence: "Ctrl+,"; onActivated: root.navigate(3) }
    Shortcut { sequence: "Ctrl+1"; onActivated: root.navigate(0) }
    Shortcut { sequence: "Ctrl+2"; onActivated: root.navigate(1) }
    Shortcut { sequence: "Ctrl+3"; onActivated: root.navigate(4) }
    Shortcut { sequence: "Ctrl+4"; onActivated: root.navigate(2) }
    Shortcut { sequence: "Ctrl+L"; onActivated: { root.navigate(0); dashboard.focusAddress() } }
    Shortcut { sequence: "Ctrl+F"; onActivated: root.navigate(root.session.fusion ? 1 : 10) }
    Shortcut { sequence: "Ctrl+5"; onActivated: root.navigate(3) }
    RowLayout {
        anchors.fill: parent; spacing: 0
        WorkspaceSidebar {
            d: design; section: root.section; compact: root.compact; canExpand: root.width >= 920
            connected: root.session.connected
            onNavigate: index => root.navigate(index)
            onStop: root.session.endSession()
            onToggle: root.session.setPreference("compact", !design.pref.compact)
        }
        ColumnLayout {
            Layout.fillWidth: true; Layout.fillHeight: true; spacing: 0
            WorkspaceHeader {
                d: design; section: root.section
                status: design.state()
                statusColor: root.session.paused ? design.warning : root.session.connected ? design.success : design.dim
                showShortcuts: root.session.shortcuts.length > 0
                onShowAccess: root.navigate(5)
                onManageShortcuts: shelf.openFor("")
                onBack: root.navigate(0)
                onSearch: commands.open()
            }
            StackLayout {
                currentIndex: root.section
                Layout.fillWidth: true; Layout.fillHeight: true
                Dashboard { id: dashboard; d: design; onPage: value => root.navigate(value); onToast: message => root.toast(message) }
                AppLibrary { id: apps; d: design; onPage: value => root.navigate(value); onToast: message => root.toast(message) }
                AgentCenter { d: design; onToast: message => root.toast(message) }
                Preferences {
                    d: design
                    onAccountSettings: {
                        root.navigate(0)
                        if (!root.session.connected) dashboard.showAccount()
                    }
                }
                DataCenter { id: dataPage; d: design; onDevices: root.navigate(0); onToast: message => root.toast(message) }
                PageFlow {
                    d: design
                    DeviceBanner {
                        d: design; glyph: "shield"; eyebrow: "macOS"
                        title: d.t("共享这台 Mac","共享這部 Mac","Share this Mac")
                        summary: d.t("当前版本可以从 Mac 控制 Windows。允许其他设备控制这台 Mac 的功能正在开发中。",
                                     "目前可從 Mac 控制 Windows。允許其他裝置控制這部 Mac 的功能開發中。",
                                     "You can control Windows from this Mac. Remote access to this Mac is in development.")
                        ZButton {
                            objectName: "hostPreview"; d: design; glyph: "shield"; primary: true
                            text: d.t("允许访问","允許存取","Allow access")
                            onClicked: root.toast(design.comingSoon)
                        }
                    }
                }
            }
        }
    }
    FusionChoice { id: chooser; d: design }
    DocumentReview { id: review; d: design }
    ClipboardDrop { id: clipboard; d: design; onToast: message => root.toast(message) }
    DropArea {
        id: incomingFiles
        anchors.fill: parent
        onEntered: drag => { drag.accepted = drag.hasUrls && !!(drag.supportedActions & Qt.CopyAction) }
        onDropped: drop => {
            if (drop.hasUrls && (drop.supportedActions & Qt.CopyAction) && root.session.documents.preview(drop.urls))
                drop.accept(Qt.CopyAction)
            else drop.accepted = false
        }
        Rectangle {
            visible: incomingFiles.containsDrag || !!root.session.drops.hovering; anchors.fill: parent; anchors.margins: 7
            radius: 13; color: "transparent"; border.color: design.focus; border.width: 3
        }
    }
    ShortcutShelf { id: shelf; d: design }
    CommandPalette {
        id: commands; objectName: "viewerCommands"; d: design; pages: root.pages
        onGo: value => root.navigate(value)
        onShowDevice: token => dashboard.showDevice(token)
    }
    WorkspaceNotice { id: notification; objectName: "workspaceNotice"; d: design }
}
