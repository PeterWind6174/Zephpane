pragma ComponentBehavior: Bound
import QtQuick

LineTabs {
    id: tabs
    current: "session"
    prefix: "agentTab_"
    options: [["session", d.t("会话与客户端","連線與用戶端","Session & clients")],
              ["access", d.t("访问权限","存取權限","Permissions")],
              ["history", d.t("活动记录","活動記錄","Activity")]]
    onPicked: value => current = value
}

