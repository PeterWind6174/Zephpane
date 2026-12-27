pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

// File types allow free entry. Applications must be picked from this PC's
// live catalog. Typing a search never selects an application implicitly.
ColumnLayout {
    id: picker
    required property Design d
    required property var options
    required property string selected
    property bool suffix: false
    property string machine: d.session.deviceName
    property string query: ""
    property bool editing: false
    property alias input: field
    readonly property int count: options.length
    readonly property string currentValue: selected
    readonly property var chosen: options.find(o => o.id === selected)
    readonly property var visibleRows: matches()
    readonly property string label: suffix ? d.t("文件类型","檔案類型","File type")
                                           : d.t("Windows 应用","Windows 應用程式","Windows app")
    signal picked(string id)
    signal typed(string value)
    spacing: 7
    Layout.fillWidth: true

    function matches() {
        const q = query.trim().toLowerCase().replace(/^\./, "")
        if (!q) return options
        const result = options.filter(item => ((item.label ?? "") + " " + (item.hint ?? "") +
                                     " " + (item.search ?? "")).toLowerCase().includes(q))
        if (suffix && q && q === selected && !result.some(o => o.id === q))
            result.unshift({id:q, label:"." + q, hint:d.t("使用自定义后缀","使用自訂副檔名","Use custom extension")})
        return result
    }
    function title(row: var): string {
        if (suffix) return selected ? "." + selected : ""
        return row ? row.label + (row.app ? " · " + machine : "") : ""
    }
    function reset() {
        popup.close()
        query = ""
        editing = false
        field.text = title(chosen)
        field.cursorPosition = 0
    }
    function openOptions(filtered: bool) {
        query = filtered ? field.text : ""
        if (!popup.opened) popup.open()
        list.currentIndex = filtered ? 0 : visibleRows.findIndex(o => o.id === selected)
        if (list.currentIndex >= 0) list.positionViewAtIndex(list.currentIndex, ListView.Contain)
    }
    function selectRow(index: int) {
        const row = visibleRows[index]
        if (!row) return
        picked(row.id)
        reset()
        field.forceActiveFocus()
    }
    function step(delta: int) {
        if (!popup.visible) openOptions(editing)
        const n = visibleRows.length
        if (!n) return
        list.currentIndex = list.currentIndex < 0 ? (delta > 0 ? 0 : n - 1)
                                                 : (list.currentIndex + n + delta) % n
        list.positionViewAtIndex(list.currentIndex, ListView.Contain)
    }
    onChosenChanged: if (!editing && field) field.text = title(chosen)
    onVisibleChanged: if (!visible) popup.close()
    ZText { d: picker.d; strong: true; text: picker.label }
    ZInput {
        id: field
        objectName: picker.objectName + "Input"
        d: picker.d
        implicitHeight: 42
        Layout.fillWidth: true
        Accessible.name: picker.label
        leftPadding: 42; rightPadding: 46
        maximumLength: picker.suffix ? 100 : 256
        placeholderText: picker.suffix
            ? d.t("选择或输入后缀，例如 .md、.log","選擇或輸入副檔名，例如 .md、.log","Choose or type an extension, such as .md")
            : d.t("搜索「%1」上的应用","搜尋「%1」上的應用程式","Search apps on %1").arg(picker.machine)
        glyph: picker.suffix ? "doc" : !picker.editing && picker.chosen?.app ? "" : "search"
        EntryIcon {
            visible: !picker.suffix && !picker.editing && !!picker.chosen?.app
            anchors.verticalCenter: parent.verticalCenter
            x: 12; size: 21; d: picker.d
            sourceUrl: visible ? d.session.appIcon(picker.chosen.app) : ""
        }
        onTextEdited: {
            picker.editing = true
            picker.typed(text)
            picker.openOptions(true)
        }
        onActiveFocusChanged: {
            if (!activeFocus && !popup.hoveredByMouse) popup.close()
        }
        TapHandler {
            onTapped: point => {
                if (point.position.x >= arrow.x) return
                if (!picker.editing) field.selectAll()
                picker.openOptions(picker.editing)
            }
        }
        Keys.priority: Keys.BeforeItem
        Keys.onDownPressed: e => { if (inputMethodComposing) e.accepted = false; else picker.step(1) }
        Keys.onUpPressed: e => { if (inputMethodComposing) e.accepted = false; else picker.step(-1) }
        Keys.onEscapePressed: e => {
            if (popup.visible && !inputMethodComposing) popup.close()
            else e.accepted = false
        }
        onAccepted: if (popup.visible) picker.selectRow(Math.max(0, list.currentIndex))
        ZButton {
            id: arrow
            anchors.verticalCenter: parent.verticalCenter; anchors.right: parent.right; anchors.rightMargin: 5
            objectName: picker.objectName + "Arrow"
            d: picker.d; quiet: true; small: true; glyph: "down"; rotation: popup.visible ? 180 : 0
            focusPolicy: Qt.NoFocus
            hint: picker.label
            onClicked: {
                field.forceActiveFocus()
                if (popup.visible) popup.close()
                else { field.selectAll(); picker.openOptions(false) }
            }
        }
        ZPopup {
            id: popup
            objectName: picker.objectName + "List"
            popupDesign: picker.d; menuSurface: true
            width: field.width; padding: 6; margins: 8
            y: field.height + 5
            readonly property bool hoveredByMouse: overList.hovered
            height: Math.min(240, Math.max(46, picker.visibleRows.length * 39) + 12)
            closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent
            contentItem: ListView {
                id: list
                clip: true
                model: popup.visible ? picker.visibleRows : []
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar {}
                HoverHandler { id: overList }
                ZText {
                    d: picker.d; anchors.centerIn: parent
                    width: parent.width - 20; horizontalAlignment: Text.AlignHCenter
                    visible: !list.count; muted: true; wrap: true
                    text: picker.suffix ? d.t("请输入文件后缀，例如 .md。","請輸入副檔名，例如 .md。","Type a file extension, such as .md.")
                        : d.t("这台电脑上没有匹配的应用，试试其他名称。","這台電腦上沒有符合的應用程式。","No matching app. Try another name.")
                }
                delegate: ItemDelegate {
                    id: row
                    required property var modelData
                    required property int index
                    objectName: picker.objectName + "Option" + index
                    width: list.width - 7; height: 39
                    hoverEnabled: true; leftPadding: 10; rightPadding: 8; focusPolicy: Qt.NoFocus
                    Accessible.name: modelData.label
                    Accessible.onPressAction: if (enabled && visible && !down) click()
                    onHoveredChanged: if (hovered) list.currentIndex = index
                    onClicked: picker.selectRow(index)
                    background: Rectangle {
                        radius: 8; color: row.ListView.isCurrentItem ? picker.d.tint : "transparent"
                    }
                    contentItem: RowLayout {
                        spacing: 9
                        EntryIcon {
                            d: picker.d; visible: !picker.suffix; size: 22; glyph: "doc"
                            sourceUrl: row.modelData.app ? d.session.appIcon(row.modelData.app) : ""
                        }
                        ZText {
                            d: picker.d; text: row.modelData.label; strong: picker.suffix
                            elide: Text.ElideMiddle
                            Layout.maximumWidth: picker.suffix ? list.width * .5 : list.width * .65
                            color: picker.suffix || row.ListView.isCurrentItem ? d.accent : d.ink
                        }
                        ZText {
                            d: picker.d; muted: true; px: 12; Layout.fillWidth: true; elide: Text.ElideRight
                            text: picker.suffix ? row.modelData.hint : row.modelData.app ? "· " + picker.machine : ""
                        }
                        Glyph {
                            name: "tick"; size: 15; ink: picker.d.accent
                            visible: row.modelData.id === picker.selected && !picker.editing
                        }
                    }
                }
            }
        }
    }
}
