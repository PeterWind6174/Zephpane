pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

// One context menu for both a click on More and a secondary click on the
// device heading. Never apply a delayed choice to a new owner of this row.
ZButton {
    id: more
    required property string identity
    required property string deviceName
    required property bool pinned
    property bool editable: true
    property bool reviewable: true
    property bool removable: true
    property bool accountCard: false
    property string openedFor: ""
    readonly property bool current: visible && enabled && !!identity && openedFor === identity
    signal configure()
    signal inspect()
    signal rename(string value)
    signal pin()
    signal groupRequested()
    property bool groupable: editable
    signal check()
    signal remove()
    small: true; quiet: true; glyph: "more"; selected: menu.visible
    hint: d.t("更多操作","更多操作","More actions") + " · " + deviceName
    function showMenu() {
        if (menu.visible) { menu.close(); return }
        if (!visible || !enabled || !identity) return
        openedFor = identity
        menu.open()
    }
    onClicked: showMenu()
    onCurrentChanged: if (!current) {
        if (menu?.visible) menu.close()
        if (nameSheet?.visible) nameSheet.close()
    }
    component MenuAction: ZButton {
        d: more.d; Layout.fillWidth: true
        start: true; menuRow: true; quiet: true
        signal chosen()
        onClicked: {
            menu.close()
            if (more.current) chosen()
        }
    }
    AnchoredMenu {
        id: menu; trigger: more
        objectName: more.objectName + "Menu"
        width: more.d.lang === "en" ? 235 : 205
        contentItem: ColumnLayout {
            spacing: 2
            MenuAction {
                text: d.t("连接设置","連線設定","Connection settings"); glyph: "prefs"
                onChosen: more.configure()
            }
            MenuAction {
                text: d.t("权限与详情","權限與詳細資料","Permissions & details"); glyph: "shield"
                enabled: more.reviewable
                onChosen: more.inspect()
            }
            MenuAction {
                text: d.t("设备分组","裝置群組","Device groups"); glyph: "group"
                visible: more.groupable
                onChosen: more.groupRequested()
            }
            MenuAction {
                objectName: more.objectName + "Rename"
                text: d.t("重命名","重新命名","Rename"); glyph: "edit"
                visible: more.editable
                onChosen: {
                    field.text = more.deviceName
                    nameSheet.open()
                }
            }
            MenuAction {
                text: more.pinned ? d.t("取消固定","取消釘選","Unpin") : d.t("固定到顶部","釘選到頂端","Pin to top")
                glyph: "pin"; selected: more.pinned
                visible: more.editable
                onChosen: more.pin()
            }
            MenuAction {
                text: d.pages[7].label; glyph: "pulse"
                onChosen: more.check()
            }
            Rectangle { visible: more.removable; color: more.d.hairline; Layout.fillWidth: true; Layout.margins: 4; implicitHeight: 1 }
            MenuAction {
                visible: more.removable; danger: true; glyph: "trash"
                text: more.accountCard ? d.t("撤销账号设备…","撤銷帳號裝置…","Revoke device…")
                    : more.d.hostSide ? d.t("撤销信任…","撤銷信任…","Revoke trust…")
                    : d.t("移除设备…","移除裝置…","Remove device…")
                onChosen: more.remove()
            }
        }
    }
    ZSheet {
        id: nameSheet
        d: more.d; glyph: "edit"; preferredWidth: 420
        title: d.t("重命名设备","重新命名裝置","Rename device")
        onOpened: { field.forceActiveFocus(); field.selectAll() }
        onClosed: field.clear()
        function apply() {
            const value = field.text.trim()
            if (!more.current || !more.editable || !value || value === more.deviceName) return
            close()
            more.rename(value)
        }
        ZInput {
            id: field
            objectName: more.objectName + "Name"
            d: more.d; maximumLength: d.hostSide ? 42 : 48; Layout.fillWidth: true
            placeholderText: d.t("设备名称","裝置名稱","Device name")
            Accessible.name: placeholderText
            onAccepted: nameSheet.apply()
        }
        ZText {
            d: more.d; muted: true; wrap: true; Layout.fillWidth: true
            text: d.t("只更改本机显示的名称。","只變更本機顯示的名稱。","Changes the name on this device only.")
        }
        actions: [
            Item { Layout.fillWidth: true },
            ZButton { d: more.d; text: d.t("取消","取消","Cancel"); onClicked: nameSheet.close() },
            ZButton {
                d: more.d; primary: true; text: d.t("保存","儲存","Save")
                enabled: more.current && more.editable && !!field.text.trim() && field.text.trim() !== more.deviceName
                onClicked: nameSheet.apply()
            }
        ]
    }
}
