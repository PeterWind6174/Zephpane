pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

// Keep the invitation in a selectable native text control. Only an explicit
// copy action touches the clipboard. Never include either value in a toast.
RowLayout {
    id: value
    required property Design d
    required property string text
    property bool code: false
    property bool masked: false
    onMaskedChanged: content.deselect()
    property int px: 17
    property string label: code ? d.t("临时验证码","臨時驗證碼","One-time code") : d.t("设备 ID","裝置 ID","Device ID")
    property string copyHint: code ? d.t("复制临时验证码","複製臨時驗證碼","Copy one-time code") : d.t("复制设备 ID","複製裝置 ID","Copy device ID")
    spacing: 6
    Layout.fillWidth: true
    Layout.minimumWidth: 0
    onTextChanged: { feedback.stop(); content.deselect() }
    TextEdit {
        id: content
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        text: !value.text ? "—" : value.masked ? "••••••" : value.text
        readOnly: true
        selectByMouse: !!value.text && !value.masked
        textFormat: TextEdit.PlainText
        wrapMode: TextEdit.WrapAnywhere
        font.family: Qt.platform.os === "windows" ? "Consolas" : "Menlo"
        font.pixelSize: value.px
        font.weight: Font.DemiBold
        color: value.text ? value.d.ink : value.d.dim
        selectionColor: value.d.focus
        selectedTextColor: "white"
        Accessible.name: value.label
    }
    ZButton {
        d: value.d; small: true; quiet: true
        objectName: value.objectName + "Reveal"
        visible: value.code && !!value.text
        glyph: value.masked ? "view" : "eyeOff"
        hint: value.masked ? d.t("显示验证码","顯示驗證碼","Show code")
                           : d.t("隐藏验证码","隱藏驗證碼","Hide code")
        onClicked: value.masked = !value.masked
    }
    TextEdit { id: copyText; visible: false; readOnly: true; textFormat: TextEdit.PlainText; Accessible.ignored: true }
    ZButton {
        d: value.d; small: true; quiet: true
        objectName: value.objectName + "Copy"
        visible: !!value.text
        glyph: feedback.running ? "tick" : "copy"
        hint: feedback.running ? d.t("已复制","已複製","Copied")
              : value.copyHint
        onClicked: {
            if (!value.text || !visible) return
            copyText.text = value.text
            copyText.selectAll()
            copyText.copy()
            copyText.clear()
            feedback.restart()
        }
    }
    Timer { id: feedback; interval: 1500 }
}
