pragma ComponentBehavior: Bound
import QtQuick
import QtCore

QtObject {
    id: store
    required property bool remember
    // Only opaque per-device keys and the selected UI enums belong here.
    // Credentials, trust and the final capability check stay in the session.
    readonly property Settings preferences: Settings {
        location: StandardPaths.writableLocation(StandardPaths.AppConfigLocation) + "/connection-views.ini"
        category: "ui"
    }
    readonly property bool persist: Qt.platform.pluginName !== "offscreen"
    property var choices: ({})
    property bool loaded: false
    function slot(identity: string): string { return "d" + Qt.md5(identity) }
    function get(identity: string, key: string): string {
        const item = identity && choices[slot(identity)]
        return (item && item[key]) || ""
    }
    function save(): void {
        if (!loaded || !persist) return
        preferences.setValue("choices", remember ? JSON.stringify(choices) : "{}")
        preferences.sync()
    }
    function set(identity: string, key: string, value: string): void {
        if (!identity || (key !== "route" && key !== "view")) return
        const id = slot(identity)
        const item = choices[id] || {}
        choices[id] = Object.assign({}, item, { [key]: value })
        choicesChanged()
        if (remember) save()
    }
    function forget(identity: string): void {
        delete choices[slot(identity)]
        choicesChanged()
        save()
    }
    onRememberChanged: if (loaded && !remember) { choices = ({}); save() }
    Component.onCompleted: {
        if (persist && remember) {
            try {
                const parsed = JSON.parse(preferences.value("choices", "{}"))
                if (parsed && typeof parsed === "object" && !Array.isArray(parsed)) choices = parsed
            } catch (e) { choices = ({}) }
        }
        loaded = true
        if (!remember) save()
    }
}
