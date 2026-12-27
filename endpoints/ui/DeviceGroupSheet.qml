pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

ZSheet {
    id: sheet
    objectName: "deviceGroupSheet"
    readonly property var book: d.session.deviceGroups
    required property var roster
    property var targetKeys: []
    property string deviceName: ""
    property string editName: ""
    property string removing: ""
    property string memberGroup: ""
    readonly property bool managing: !!memberGroup
    property string filter: ""
    property bool ungrouped: false
    property bool failed: false
    readonly property bool assigning: targetKeys.length > 0
    readonly property bool filtered: !!filter || ungrouped
    readonly property string filterTitle: ungrouped ? d.t("未分组","未分組","Ungrouped") : filter
    title: managing ? memberGroup : assigning ? d.t("移动到分组","移至群組","Move to group") : d.t("设备分组","裝置群組","Device groups")
    glyph: "group"
    preferredWidth: 520
    function keys(row) {
        if (row.groupKey) return [row.groupKey]
        const ret = []
        if (row.binding) {
            const account = book.accountKey(row.binding)
            if (account) ret.push(account)
        }
        if (row.lan?.key || (!row.device && row.key)) ret.push("lan-" + (row.lan?.key || row.key))
        return ret
    }
    function label(ids) {
        const data = book.membership
        for (const key of ids) if (data[key]) return data[key]
        return ""
    }
    function groupOf(row) { return label(keys(row)) }
    function displayName(row) {
        const local = row.groupKey ? book.localCards[row.groupKey] : null
        return local?.label || row.label || row.name || row.lan?.name ||
               d.t("设备","裝置","Device") + " · " + (row.nameTag || row.device || "").slice(-6)
    }
    function members(group) {
        resetEditor()
        memberGroup = group
        search.clear()
    }
    function toggleMember(ids) {
        if (!managing || !ids.length || !book.names.includes(memberGroup) ||
                !roster.some(row => keys(row).join("/") === ids.join("/"))) {
            failed = true
            return
        }
        failed = !book.assign(ids, label(ids) === memberGroup ? "" : memberGroup)
    }
    function accepts(row) { return !filtered || groupOf(row) === filter }
    function resetFilter() { filter = ""; ungrouped = false }
    function count(name) { return roster.filter(row => groupOf(row) === name).length }
    function manage(row = null, name = "") {
        memberGroup = ""
        targetKeys = row ? keys(row) : []
        if (row && !assigning) return
        deviceName = name
        resetEditor()
        open()
    }
    function resetEditor() {
        removing = editName = ""
        input.clear()
        failed = false
    }
    function choose(name) {
        if (assigning) {
            // The target may have been revoked or re-paired while the sheet was open.
            if (!roster.some(r => targetKeys.every(k => keys(r).includes(k)))) { close(); return }
            failed = !book.assign(targetKeys, name)
            if (failed) return
        } else {
            filter = name
            ungrouped = !name
        }
        close()
    }
    function save() {
        const name = input.text.trim().replace(/\s+/g, " ").normalize("NFC")
        if (!name || !book.save(name, editName)) { failed = true; return }
        if (editName && filter === editName) filter = name
        const selectNew = assigning && !editName
        resetEditor()
        if (selectNew) choose(name)
    }
    function drop(name) {
        if (!book.remove(name)) { failed = true; return }
        if (filter === name) resetFilter()
        resetEditor()
    }
    RowLayout {
        visible: sheet.managing; Layout.fillWidth: true
        ZButton {
            d: sheet.d; small: true; quiet: true
            text: d.t("返回分组","返回群組","Back to groups")
            onClicked: sheet.members("")
        }
        Item { Layout.fillWidth: true }
        ZText {
            d: sheet.d; muted: true
            text: d.t("%1 台设备","%1 部裝置","Devices · %1").arg(sheet.count(sheet.memberGroup))
        }
    }
    ZText {
        d: sheet.d; Layout.fillWidth: true; muted: true; wrap: true
        text: sheet.managing ? d.t("移入或移出后自动保存。移出后设备会回到未分组。","移入或移出後自動儲存。移出後裝置會回到未分組。","Changes save immediately. Removed devices become ungrouped.")
              : sheet.assigning ? sheet.deviceName
              : d.t("点组名筛选设备，点右侧的设备图标管理组内成员。","點選群組名稱篩選裝置，使用右側的裝置圖示管理成員。","Select a group to filter, or use its devices icon to manage members.")
    }
    ZInput {
        id: search; d: sheet.d; Layout.fillWidth: true
        visible: sheet.managing && sheet.roster.length > 5
        glyph: "search"; placeholderText: d.t("搜索设备","搜尋裝置","Find devices")
    }
    Repeater {
        id: memberList
        model: sheet.managing ? sheet.roster.filter(row => sheet.keys(row).length &&
            (!search.visible || !search.text.trim() ||
             sheet.displayName(row).toLocaleLowerCase().includes(search.text.trim().toLocaleLowerCase()))) : []
        RowLayout {
            required property var modelData
            id: device
            readonly property string group: sheet.groupOf(modelData)
            readonly property bool included: group === sheet.memberGroup
            Layout.fillWidth: true; spacing: 10
            ColumnLayout {
                Layout.fillWidth: true; Layout.minimumWidth: 0; spacing: 2
                ZText { d: sheet.d; strong: true; Layout.fillWidth: true; text: sheet.displayName(device.modelData) }
                ZText {
                    d: sheet.d; px: 12; muted: true; Layout.fillWidth: true
                    text: device.group || d.t("未分组","未分組","Ungrouped")
                }
            }
            ZButton {
                d: sheet.d; small: true
                text: device.included ? d.t("移出","移出","Remove") : d.t("移入","移入","Move here")
                hint: sheet.displayName(device.modelData)
                onClicked: sheet.toggleMember(sheet.keys(device.modelData))
            }
        }
    }
    ZText {
        d: sheet.d; visible: sheet.managing && !memberList.count; Layout.fillWidth: true; muted: true
        text: d.t("没有匹配的设备","沒有符合的裝置","No matching devices")
    }
    RowLayout {
        visible: !sheet.managing
        ZInput {
            id: input; objectName: "deviceGroupName"
            d: sheet.d; Layout.fillWidth: true; maximumLength: 42
            placeholderText: d.t("输入分组名称","輸入群組名稱","Group name")
            onAccepted: sheet.save()
            onTextEdited: sheet.failed = false
        }
        ZButton {
            d: sheet.d; small: true; quiet: true; visible: !!sheet.editName
            text: d.t("取消","取消","Cancel"); onClicked: sheet.resetEditor()
        }
        ZButton {
            objectName: "saveDeviceGroup"; d: sheet.d; small: true; primary: true; enabled: !!input.text.trim()
            text: sheet.editName ? d.t("保存","儲存","Save") : sheet.assigning ? d.t("新建并移入","新增並移入","Create & move") : d.t("新建","新增","Create")
            onClicked: sheet.save()
        }
    }
    ZText {
        visible: sheet.failed; d: sheet.d; Layout.fillWidth: true; wrap: true; color: d.warning
        text: sheet.managing || sheet.assigning && !input.text.trim()
            ? d.t("未能移动设备，请重新选择。","無法移動裝置，請重新選取。","Could not move the device. Select it again.")
            : d.t("未能保存。请检查名称是否重复，最多创建 64 个分组。","未能儲存。請確認名稱是否重複，最多建立 64 個群組。","Could not save. Use a unique name. You can create up to 64 groups.")
    }
    ZButton {
        visible: !sheet.assigning && !sheet.managing; d: sheet.d; start: true; quiet: true; small: true
        glyph: "devices"; text: d.t("全部设备","全部裝置","All devices") + "  ·  " + sheet.roster.length
        selected: !sheet.filtered; Layout.fillWidth: true
        onClicked: { sheet.resetFilter(); sheet.close() }
    }
    Repeater {
        model: sheet.managing ? [] : sheet.book.names
        ColumnLayout {
            id: item
            required property int index
            required property string modelData
            Layout.fillWidth: true
            RowLayout {
                Layout.fillWidth: true; spacing: 3
                ZButton {
                    d: sheet.d; start: true; quiet: true; small: true; glyph: "folder"
                    Layout.minimumWidth: 0; Layout.fillWidth: true
                    text: item.modelData + "  ·  " + sheet.count(item.modelData)
                    hint: item.modelData
                    selected: item.modelData === (sheet.assigning ? sheet.label(sheet.targetKeys) : sheet.filter)
                    onClicked: sheet.choose(item.modelData)
                }
                ZButton {
                    d: sheet.d; quiet: true; small: true; glyph: "devices"; visible: !sheet.assigning
                    hint: d.t("管理组内设备","管理群組裝置","Manage devices") + " · " + item.modelData
                    onClicked: sheet.members(item.modelData)
                }
                ZButton {
                    d: sheet.d; quiet: true; small: true; glyph: "up"; visible: !sheet.assigning
                    enabled: item.index > 0; hint: d.t("上移","上移","Move up")
                    onClicked: sheet.book.move(item.modelData,-1)
                }
                ZButton {
                    d: sheet.d; quiet: true; small: true; glyph: "down"; visible: !sheet.assigning
                    enabled: item.index+1 < sheet.book.names.length; hint: d.t("下移","下移","Move down")
                    onClicked: sheet.book.move(item.modelData,1)
                }
                ZButton {
                    d: sheet.d; quiet: true; small: true; glyph: "edit"; visible: !sheet.assigning
                    hint: d.t("重命名","重新命名","Rename")
                    onClicked: {
                        sheet.resetEditor()
                        input.text = sheet.editName = item.modelData
                        input.forceActiveFocus(); input.selectAll()
                    }
                }
                ZButton {
                    d: sheet.d; quiet: true; small: true; glyph: "trash"; visible: !sheet.assigning
                    hint: d.t("删除分组","刪除群組","Delete group")
                    onClicked: { sheet.resetEditor(); sheet.removing = item.modelData }
                }
            }
            RowLayout {
                visible: sheet.removing === item.modelData
                ZText {
                    d: sheet.d; wrap: true; Layout.fillWidth: true; muted: true
                    text: d.t("删除分组会保留设备与配对。","刪除群組會保留裝置與配對。","Devices and pairings will be kept.")
                }
                ZButton { d: sheet.d; small: true; text: d.t("取消","取消","Cancel"); onClicked: sheet.resetEditor() }
                ZButton { d: sheet.d; small: true; danger: true; text: d.t("删除","刪除","Delete"); onClicked: sheet.drop(item.modelData) }
            }
        }
    }
    ZButton {
        visible: !sheet.managing
        d: sheet.d; start: true; quiet: true; small: true; Layout.fillWidth: true
        text: d.t("未分组","未分組","Ungrouped") + "  ·  " + sheet.count("")
        selected: sheet.assigning ? !sheet.label(sheet.targetKeys) : sheet.ungrouped
        onClicked: sheet.choose("")
    }
}
