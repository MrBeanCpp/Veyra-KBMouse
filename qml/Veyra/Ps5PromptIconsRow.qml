import QtQuick

VRow {
    id: row
    required property var bridge
    label: qsTr("按键提示替换")
    hint: qsTr("将手柄按键提示替换为PC端键盘按键。支持全屏 SDR 预览。")
    hintBelow: true
    VSwitch {
        objectName: "ps5-prompt-icons-switch"
        checked: row.bridge.preferences.ps5PromptIcons ?? true
        onToggled: checked => row.bridge.setPreference("ps5PromptIcons", checked)
    }
}
