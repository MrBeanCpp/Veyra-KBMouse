import QtQuick
import QtQuick.Layouts

ColumnLayout {
    id: settings
    required property var bridge
    Layout.fillWidth: true
    spacing: 0

    VRow {
        label: qsTr("键鼠模式提示")
        hint: qsTr("接管、切换模式或换挡时显示约 2 秒。F1 随时查看键位。")
        hintBelow: true
        VSeg {
            options: [{ id: "changes", label: qsTr("仅在切换时显示") }, { id: "always", label: qsTr("始终显示") }]
            current: (settings.bridge.preferences.inputGuideAutoHide ?? true) ? "changes" : "always"
            onPicked: id => settings.bridge.setPreference("inputGuideAutoHide", id === "changes")
        }
    }
    VRow {
        label: qsTr("键鼠提示位置")
        hint: qsTr("按 F10 释放鼠标，拖动提示条即可保存位置。")
        VButton {
            text: qsTr("恢复默认位置")
            ghost: true
            onClicked: settings.bridge.setPreference("inputGuidePosition", [1, 0])
        }
    }
}
