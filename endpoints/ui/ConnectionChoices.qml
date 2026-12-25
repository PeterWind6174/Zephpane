pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ColumnLayout {
    id: group
    required property Design d
    required property string current
    required property bool routes
    required property var available
    property bool remember: !!d.pref.rememberDevices
    signal picked(var value)
    Layout.fillWidth: true; spacing: 8
    readonly property var cards: routes ? [
        ["auto","link",d.t("自动","自動","Automatic"),d.t("同网优先直连，跨网自动选路","同網優先直連，跨網自動選路","Prefer LAN, choose a route elsewhere")],
        ["lan","devices",d.t("局域网","區域網路","LAN"),d.t("只在同一网络内连接","只在相同網路內連線","Only on the same network")],
        ["service","shield",d.t("自建服务","自建服務","Self-hosted"),d.t("通过账号连接，可使用中继","透過帳號連線，可使用中繼","Use your account and relay if needed")]
    ] : [
        ["standard","fusion",d.t("标准融合","標準融合","Fusion"),d.t("应用窗口与本机并排","應用程式視窗與本機並排","Work in individual app windows")],
        ["desktop","pc",d.t("整屏","整個桌面","Desktop"),d.t("查看完整远程桌面","檢視完整遠端桌面","See the whole desktop")],
        ["hd","expand",d.t("高清融合","高畫質融合","HD Fusion"),d.t("使用虚拟副屏提高清晰度","使用虛擬副螢幕提高清晰度","Use a virtual display for sharper text")]
    ]
    RowLayout {
        ZText {
            d: group.d; strong: true; Layout.fillWidth: true
            text: group.routes ? d.t("连接方式","連線方式","Connection") : d.t("默认视图","預設檢視","Default view")
        }
        ZText {
            d: group.d; visible: group.routes; muted: true; px: 12
            text: group.remember ? d.t("更改自动保存","變更自動儲存","Saved automatically") : d.t("不保存此偏好","不儲存此偏好","Not saved")
        }
    }
    RowLayout {
        uniformCellSizes: true; spacing: 8; Layout.fillWidth: true
        Repeater {
            model: group.cards
            Button {
                id: pick
                required property var modelData
                readonly property string key: modelData[0]
                readonly property bool chosen: group.current === key
                objectName: group.objectName + "_" + key
                Layout.fillWidth: true; Layout.fillHeight: true; Layout.preferredWidth: 1
                padding: 12; hoverEnabled: true
                enabled: group.available.includes(key)
                Accessible.name: modelData[2]; Accessible.description: description.text
                Accessible.checkable: true; Accessible.checked: chosen
                onClicked: group.picked(key)
                background: Rectangle {
                    color: pick.chosen ? group.d.active : pick.hovered && pick.enabled ? group.d.hoverColor : group.d.panel
                    radius: 10; border.width: pick.visualFocus ? 2 : 1
                    border.color: pick.chosen || pick.visualFocus ? group.d.accent : group.d.line
                }
                contentItem: ColumnLayout {
                    spacing: 5; opacity: pick.enabled ? 1 : .64
                    RowLayout {
                        spacing: 7
                        Glyph { size: 16; name: pick.modelData[1]; ink: pick.chosen ? group.d.accent : group.d.quiet }
                        ZText {
                            d: group.d; strong: true; text: pick.modelData[2]; Layout.fillWidth: true
                            color: pick.chosen ? d.accent : d.ink
                        }
                        Glyph { name: "tick"; size: 14; visible: pick.chosen; ink: group.d.accent }
                    }
                    ZText {
                        id: description; d: group.d; muted: true; px: 12; wrap: true; Layout.fillWidth: true
                        text: pick.enabled ? pick.modelData[3] : !group.routes ? d.t("当前授权不可用","目前授權不可用","Unavailable with this grant")
                            : pick.key === "lan" ? d.t("尚未完成局域网配对","尚未完成區網配對","Not paired on this LAN")
                            : d.t("未关联账号设备","未關聯帳號裝置","No linked account device")
                    }
                }
            }
        }
    }
}
