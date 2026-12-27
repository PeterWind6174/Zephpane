pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

ZSheet {
    id: routes
    readonly property var session: d.session
    title: d.t("屏幕排列","螢幕排列","Display layout")
    preferredWidth: 575
    glyph: "devices"
    property string failure: ""
    property bool saving: false
    property bool saved: false
    onOpened: { failure = ""; saving = false; saved = false }
    function finished(ok) {
        saving = false
        saved = ok
        failure = ok ? "" : d.t("请让每个桌面窗口都显示出来，退出全屏或最小化后再试。",
                                 "請讓所有桌面視窗都顯示出來，離開全螢幕或最小化後再試。",
                                 "Show all desktop windows and exit full screen before trying again.")
    }
    Connections {
        target: routes.session
        function onDesktopLayoutResult(ok) { if (routes.visible) routes.finished(ok) }
        function onChanged() {
            if (!routes.session.connected || !routes.session.personalControl || routes.session.secureDesktop)
                routes.close()
        }
    }
    ZText {
        d: routes.d; Layout.fillWidth: true; wrap: true; muted: true
        text: d.t("按两端接入的屏幕组合自动保存。选择「自动」会优先使用空闲的 Mac 显示器，同一屏上的窗口会平铺。",
                  "依兩端連接的螢幕組合自動儲存。選「自動」會優先使用空閒的 Mac 顯示器，同一螢幕上的視窗會並排。",
                  "Saved for each combination of displays. Automatic uses free Mac displays first, then tiles windows sharing a display.")
    }
    Repeater {
        model: routes.session.monitors
        Box {
            id: card
            enabled: !routes.saving
            d: routes.d; inset: 13
            required property var modelData
            required property int index
            readonly property string selected: modelData.output || ""
            readonly property bool missing: !!selected && !routes.session.macScreens.some(s => s.key === selected)
            function assign(key: string) {
                if (key === selected) return
                routes.saved = false
                routes.failure = routes.session.routeScreen(modelData.display, modelData.displayKey || "", key)
                    ? "" : d.t("显示器已改变，请重新选择。","顯示器已變更，請重新選擇。","Displays changed. Please choose again.")
            }
            ZText { d: card.d; strong: true; text: d.screen(card.modelData, card.index); Layout.fillWidth: true; wrap: true }
            ZText {
                d: card.d; muted: true; px: 12; Layout.fillWidth: true; wrap: true
                text: !card.modelData.canRoute
                      ? d.t("无法识别这块屏幕，将自动排列。","無法識別此螢幕，將自動排列。","No stable ID. This display will be placed automatically.")
                      : card.missing ? d.t("上次的显示器未接入，暂用自动排列。","上次的顯示器未連接，暫時自動排列。","Saved display disconnected. Using automatic placement for now.")
                      : d.screenStats(card.modelData, false)
            }
            Flow {
                visible: !!card.modelData.canRoute; spacing: 6
                Layout.fillWidth: true; Layout.preferredHeight: childrenRect.height
                ZButton {
                    d: card.d; small: true; selected: !card.selected
                    text: d.t("自动","自動","Automatic"); onClicked: card.assign("")
                }
                Repeater {
                    model: routes.session.macScreens
                    ZButton {
                        required property var modelData
                        required property int index
                        d: card.d; small: true; glyph: "pc"
                        selected: modelData.key === card.selected
                        text: (index + 1) + " · " + modelData.name
                        hint: modelData.width + " × " + modelData.height
                        onClicked: card.assign(modelData.key)
                    }
                }
            }
        }
    }
    RowLayout {
        Layout.fillWidth: true; spacing: 8
        visible: routes.session.allScreens && !routes.session.fusion && routes.session.monitors.length > 1
        ZText {
            d: routes.d; Layout.fillWidth: true; wrap: true; muted: true; px: 12
            text: routes.session.desktopLayoutSaved
                ? d.t("已记住窗口大小和位置。重新分配屏幕会恢复平铺。",
                      "已記住視窗大小和位置。重新分配螢幕會恢復並排。",
                      "Window positions and sizes saved. Reassigning displays restores tiling.")
                : d.t("先在 Mac 上摆好窗口，再保存排列。","先在 Mac 上排好視窗，再儲存佈局。","Arrange your windows on this Mac, then save their layout.")
        }
        ZButton {
            d: routes.d; small: true; enabled: !routes.saving
            visible: routes.session.desktopLayoutSaved
            text: d.t("恢复平铺","恢復並排","Tile windows")
            onClicked: { routes.saved = false; routes.failure = ""; routes.session.tileDesktops() }
        }
        ZButton {
            d: routes.d; small: true; enabled: !routes.saving
            visible: routes.session.canRestoreTiledLayout
            text: d.t("撤销平铺","復原並排","Undo tiling")
            hint: d.t("恢复上次保存的位置和屏幕分配","復原上次儲存的位置和螢幕分配","Restore the last saved positions and display assignments")
            onClicked: {
                routes.saved = false
                routes.failure = routes.session.restoreTiledLayout()
                    ? "" : d.t("显示器已改变，请重新选择。","顯示器已變更，請重新選擇。","Displays changed. Please choose again.")
            }
        }
        ZButton {
            d: routes.d; small: true; glyph: routes.saved ? "tick" : "devices"
            enabled: !routes.saving
            text: routes.saving ? d.t("保存中…","儲存中…","Saving…")
                  : d.t("保存当前排列","儲存目前佈局","Save layout")
            onClicked: {
                routes.failure = ""; routes.saved = false; routes.saving = true
                if (!routes.session.saveDesktopLayout()) routes.finished(false)
            }
        }
    }
    ZToggle {
        d: routes.d; Layout.fillWidth: true
        visible: routes.session.monitors.length > 1 || on
        text: d.t("下次整屏连接时显示全部屏幕","下次連線到整個桌面時顯示所有螢幕","Open all displays next time I connect to the desktop")
        on: routes.session.reopenAllScreens
        onUpdateValue: value => routes.session.setReopenAllScreens(value)
    }
    ZText {
        d: routes.d; visible: !!text; text: routes.failure; color: d.warning
        Layout.fillWidth: true; wrap: true
    }
    actions: [
        Item { Layout.fillWidth: true },
        ZButton {
            d: routes.d; primary: true; text: d.t("完成","完成","Done")
            onClicked: routes.close()
        }
    ]
}
