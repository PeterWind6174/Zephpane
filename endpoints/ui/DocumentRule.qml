pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

ZSheet {
    id: rule
    required property var api
    signal saved(string suffix)
    property var original: ({})
    property var choices: []
    property var selection: ({})
    property string suffix: ""
    property string chosen: ""
    property string mode: "copy"
    property bool pending: false
    property string error: ""
    readonly property bool solution: suffix === "sln" || suffix === "slnx"
    readonly property bool duplicate: !!selection.saved && original.extension !== suffix
    readonly property bool valid: !!suffix && selection.extension === suffix
    objectName: "documentRule"
    title: d.t("设置打开方式", "設定打開方式", "Set Open With")
    preferredWidth: 572
    glyph: "doc"

    function edit(ext: string): bool {
        const row = api.associationChoice(ext)
        if (!row.device || (ext && !row.saved)) return false
        const registered = api.associations().map(item => item.extension)
        const names = {
            txt:d.t("纯文本","純文字","Plain text"), md:"Markdown", pdf:"PDF",
            docx:"Word", xlsx:"Excel", pptx:"PowerPoint", csv:"CSV", rtf:"RTF",
            json:"JSON", xml:"XML", html:"HTML", png:"PNG", jpg:"JPEG",
            log:d.t("日志","日誌","Log"), sln:"Visual Studio", slnx:"Visual Studio"
        }
        choices = api.suggestedTypes().map(key => ({
            id:key, label:"." + key,
            hint:[names[key], key !== ext && registered.includes(key) ?
                  d.t("已设置","已設定","Already set") : ""].filter(Boolean).join(" · ")
        }))
        original = ext ? row : ({})
        suffix = ext
        selection = row
        chosen = row.apps.some(item => item.handler === row.handler) ? row.handler : ""
        mode = row.mode === "temporary" || (row.canEdit && row.mode === "edit") ? row.mode : "copy"
        pending = false
        error = ""
        types.reset()
        apps.reset()
        open()
        return true
    }
    function selectType(value: string) {
        const ext = value.trim().toLowerCase().replace(/^\./, "")
        suffix = ext
        const row = api.associationChoice(value)
        selection = row
        if (!(row.apps ?? []).some(o => o.handler === chosen)) chosen = ""
        if (mode === "edit" && !row.canEdit) mode = "copy"
        error = ""
        apps.reset()
    }
    function complete(ok: bool) {
        pending = false
        if (!ok) {
            error = d.t("偏好未保存。请检查连接、应用权限或同名快捷应用后重试。",
                        "偏好未儲存。請檢查連線、應用程式權限或同名捷徑後重試。",
                        "Not saved. Check the connection, app access and shortcut names.")
            return
        }
        saved(suffix)
        close()
    }
    function submit() {
        if (!valid || !chosen || pending || duplicate) return
        const accepted = api.saveRule(selection, chosen, mode, original)
        pending = accepted && d.session.creatingShortcut
        if (!pending) complete(accepted)
    }
    onClosed: { choices = []; original = ({}); selection = ({}); chosen = ""; suffix = "" }
    Connections {
        target: rule.d.session
        function onChanged() { if (!rule.d.session.connected && rule.visible) rule.close() }
        function onShortcutFinished(ok: bool) { if (rule.pending && rule.visible) rule.complete(ok) }
    }

    DocumentPicker {
        id: types
        objectName: "documentSuffix"
        d: rule.d; suffix: true
        options: rule.choices; selected: rule.valid ? rule.suffix : ""
        enabled: !rule.pending
        onTyped: value => rule.selectType(value)
        onPicked: value => rule.selectType(value)
    }
    DocumentPicker {
        id: apps
        objectName: "documentHandler"
        d: rule.d; selected: rule.chosen
        options: (rule.selection.apps ?? []).map(item => ({id:item.handler, app:item.app, label:item.name}))
        enabled: !rule.pending
        onTyped: value => { rule.chosen = ""; rule.error = "" }
        onPicked: value => { rule.chosen = value; rule.error = "" }
    }
    DocumentModes {
        d: rule.d; mode: rule.mode; canEdit: !!rule.selection.canEdit
        automatic: !!rule.api.managed && !rule.solution
        enabled: !rule.pending
        onPicked: value => rule.mode = value
    }
    ZText {
        d: rule.d; Layout.fillWidth: true; wrap: true; px: 12
        readonly property bool invalid: !!rule.suffix && !rule.valid
        color: invalid || rule.duplicate || rule.error ? d.danger : rule.solution ? d.warning : d.quiet
        text: rule.error || (invalid ?
            d.t("只填写文档后缀，例如 .md。不能使用完整文件名、路径或可执行文件类型。",
                "請只填寫文件副檔名，例如 .md。不能使用完整檔名、路徑或可執行檔類型。",
                "Use a document extension like .md, not a filename, path or executable type.")
            : rule.duplicate ? d.t("已有 .%1 的偏好，请回到列表点「更改」。","已有 .%1 的偏好，請回到列表點「更改」。","A preference for .%1 already exists. Use Change in the list.").arg(rule.suffix)
            : rule.solution ? d.t("只发送解决方案文件，不含项目和源码。每次都会确认。",
                                  "只傳送方案檔，不含專案和原始碼。每次都會確認。",
                                  "Confirm each time. Only the solution file is sent, without project or source files.")
            : rule.original.shortcut ? d.t("保存后，访达中对应的「打开方式」也会更新。","儲存後，Finder 中對應的「打開方式」也會更新。","Saving also updates the Finder entry.")
            : d.t("保存后可在偏好列表中添加到访达的「打开方式」。","儲存後可在偏好列表中加入 Finder 的「打開方式」。","After saving, add the entry to Open With from the preference list."))
    }
    actions: [
        Item { Layout.fillWidth: true },
        ZButton { d: rule.d; text: d.t("取消","取消","Cancel"); enabled: !rule.pending; onClicked: rule.close() },
        ZButton {
            objectName: "saveDocumentRule"; d: rule.d; primary: true
            text: rule.pending ? d.t("保存中…","儲存中…","Saving…") : d.t("保存","儲存","Save")
            enabled: !rule.d.session.creatingShortcut && !!rule.chosen && rule.valid && !rule.duplicate
            onClicked: rule.submit()
        }
    ]
}
