pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

ColumnLayout {
    id: controls
    required property Design d
    readonly property var engine: d.session.sound
    signal toast(string message)
    Layout.fillWidth: true
    visible: engine.personal
    spacing: 12
    ZToggle {
        d: controls.d; Layout.fillWidth: true
        text: d.t("在 Mac 播放系统声音","在 Mac 播放系統音訊","Play system audio on Mac")
        on: controls.engine.listening
        onUpdateValue: value => {
            if (!controls.engine.setListening(value))
                controls.toast(d.t("声音未切换，请检查连接与播放权限。","音訊未切換，請檢查連線與播放權限。","Check the connection and audio permissions."))
        }
    }
    ZToggle {
        d: controls.d; Layout.fillWidth: true
        text: d.t("静音 Windows 本机扬声器","靜音 Windows 本機揚聲器","Mute Windows speakers")
        enabled: controls.engine.listening
        on: enabled && controls.engine.muteWindows
        caption: !controls.engine.listening
            ? d.t("播放系统声音时可切换。","播放系統音訊時可以切換。","Available while playing system audio.")
            : controls.engine.muteError
            ? d.t("未能更改静音状态，请检查 Windows 输出设备。","未能變更靜音狀態，請檢查 Windows 輸出裝置。","Check the Windows audio output.")
            : controls.engine.outputMuted
            ? d.t("本机已静音，停止收听后恢复。","本機已靜音，停止收聽後還原。","Muted until playback stops.")
            : d.t("停止收听后恢复原状态。","停止收聽後還原原狀態。","The prior setting is restored when listening stops.")
        onUpdateValue: value => {
            if (!controls.engine.setWindowsMute(value))
                controls.toast(d.t("未能切换 Windows 扬声器静音。","未能切換 Windows 喇叭靜音。","Could not change Windows speaker mute."))
        }
    }
}
