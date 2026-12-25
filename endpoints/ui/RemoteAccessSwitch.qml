pragma ComponentBehavior: Bound
import QtQuick

ZToggle {
    readonly property var s: d.session
    on: d.hostSide && (s.busy || !!s.local.standby) && s.phase !== "stopping"
    text: d.t("允许本机被控","允許控制本機","Allow remote access")
    enabled: !d.hostSide || (s.phase !== "stopping" && (!s.local.trustFailed || on))
    onUpdateValue: value => {
        if (d.hostSide) s.allowRemote(value)
        else d.unavailable(d.t("远程控制 Mac","遠端控制 Mac","Control this Mac"))
    }
}
