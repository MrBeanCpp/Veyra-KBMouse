import QtQuick

DialogGroup {
    id: group
    required property var bridge
    property bool gamepadEnabled: true
    readonly property bool mappingEnabled: bridge.preferences.xboxKeyboardMouseEnabled === true
    VRow {
        label: qsTr("GTA6 键鼠模拟手柄（实验）")
        hint: group.gamepadEnabled ? qsTr("Xbox 控制连接后点击画面接管。中键切换徒步和驾驶，F1 查看键位，F10 释放。")
                                   : qsTr("先开启 Xbox 手柄输入并重新连接。")
        hintBelow: true
        VSwitch {
            objectName: "xbox-keyboard-mouse-switch"
            checked: group.mappingEnabled
            enabled: group.gamepadEnabled
            onToggled: checked => group.bridge.setPreference("xboxKeyboardMouseEnabled", checked)
        }
    }
    VRow {
        label: qsTr("按键提示替换")
        hint: qsTr("Xbox 按键提示暂不支持替换。")
        hintBelow: true
        VSwitch { objectName: "xbox-prompt-icons-switch"; enabled: false; checked: false; opacity: 0.4 }
    }
    Repeater {
        model: group.mappingEnabled ? [
            { key: "xboxMouseLookSpeed", label: qsTr("鼠标环顾速度"), initial: 300 },
            { key: "xboxMouseAimSpeed", label: qsTr("鼠标瞄准速度"), initial: 145 }
        ] : []
        VRow {
            id: speedRow
            required property var modelData
            label: modelData.label
            value: Math.round(slider.displayedValue) + "%"
            VSlider {
                id: slider
                implicitWidth: 190
                from: 50; to: 300; stepSize: 5
                live: false; valueFromModel: true; resettable: true
                defaultValue: speedRow.modelData.initial
                value: group.bridge.preferences[speedRow.modelData.key] ?? defaultValue
                onMoved: value => group.bridge.setPreference(speedRow.modelData.key, Math.round(value))
            }
        }
    }
    InputGuideSettings { visible: group.mappingEnabled; bridge: group.bridge }
}
