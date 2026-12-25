pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

ColumnLayout {
    id: page
    required property Design d
    property string category: "all"
    function showCategory(value, query) {
        header.field.text = query || ""
        category = value
    }
    signal edit(string label)
    signal devices()
    spacing: 14
    Item {
        Layout.fillHeight: true; Layout.fillWidth: true
        ColumnLayout {
            anchors.fill: parent
            anchors.leftMargin: page.d.gutter(page.width)
            anchors.rightMargin: anchors.leftMargin
            anchors.bottomMargin: 18; spacing: 14
            AppToolbar {
                id: header; d: page.d; category: page.category
                windows: page.d.session.scope.library.filter(x => x.live).length
                device: page.d.session.server.status.name || d.t("我的 Windows 电脑","我的 Windows 電腦","My Windows PC")
                context: d.t("本机","本機","This device"); ready: true
                onDevices: page.devices()
                onStep: by => browser.step(by)
                onSubmit: browser.submit()
                onPick: value => {
                    if (value === "recent" || value === "open") d.session.scope.browse()
                    page.category = value
                }
                onStart: d.unavailable(d.t("Windows 远程控制","Windows 遠端控制","Remote control from Windows"))
            }
            ApplicationScope {
                id: browser; objectName: "hostAppBrowser"
                searching: header.field.activeFocus
                d: page.d; query: header.field.text; group: page.category
                onEdit: label => page.edit(label)
            }
        }
    }
}

