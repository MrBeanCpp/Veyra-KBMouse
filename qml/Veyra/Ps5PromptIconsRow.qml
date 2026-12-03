import QtQuick

VRow {
    id: row
    required property var bridge
    label: qsTr("游戏内键帽")
    hint: qsTr("全屏键鼠模式下，在识别到的 GTA VI 按钮上显示键位。支持 SDR 预览。")
    hintBelow: true
    VSwitch {
        objectName: "ps5-prompt-icons-switch"
        checked: row.bridge.preferences.ps5PromptIcons ?? true
        onToggled: checked => row.bridge.setPreference("ps5PromptIcons", checked)
    }
}
