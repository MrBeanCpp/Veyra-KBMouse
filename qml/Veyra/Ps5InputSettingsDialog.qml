import QtQuick

DialogLayer {
    id: mouseSettings
    objectName: "ps5-input-settings-dialog"
    key: "ps5-input"
    title: qsTr("PS5 鼠标设置")
    sub: qsTr("PS5 串流和采集卡共用，修改即时保存。")
    glyph: "gamepad"
    dialogWidth: 680
    actions: [{ label: qsTr("返回"), primary: true }]
    onActionTriggered: dialogHost.close()
    readonly property var defaults: veyra.ps5MouseDefaults

    DialogGroup {
        VRow {
            label: qsTr("游戏内键帽")
            hint: qsTr("全屏键鼠模式下，在识别到的 GTA VI 按钮上显示键位。支持 SDR 预览。")
            VSwitch {
                checked: veyra.preferences.ps5PromptIcons ?? true
                onToggled: checked => veyra.setPreference("ps5PromptIcons", checked)
            }
        }
    }
    Shortcut {
        sequence: "Esc"
        enabled: mouseSettings.shown
        onActivated: mouseSettings.dialogHost.close()
    }
    DialogGroup {
        VRow {
            label: qsTr("鼠标环顾速度")
            hint: qsTr("徒步和驾驶共用。全屏徒步时 F2 校准转速，F3 校准低速，F10 取消。")
            value: Math.round(ps5LookSpeed.displayedValue) + "%"
            VSlider {
                id: ps5LookSpeed
                objectName: "ps5-mouse-look-speed"
                implicitWidth: 190
                from: 50
                to: 300
                stepSize: 5
                value: veyra.preferences.ps5MouseLookSpeed ?? mouseSettings.defaults.lookSpeed ?? 100
                valueFromModel: true
                resettable: true
                defaultValue: mouseSettings.defaults.lookSpeed ?? 100
                live: false
                onMoved: value => veyra.setPreference("ps5MouseLookSpeed", Math.round(value))
            }
        }
        VRow {
            label: qsTr("鼠标瞄准速度")
            hint: qsTr("徒步按住右键时生效，水平和垂直共用。")
            value: Math.round(ps5AimSpeed.displayedValue) + "%"
            VSlider {
                id: ps5AimSpeed
                objectName: "ps5-mouse-aim-speed"
                implicitWidth: 190
                from: 50
                to: 300
                stepSize: 5
                value: veyra.preferences.ps5MouseAimSpeed ?? mouseSettings.defaults.aimSpeed ?? 100
                valueFromModel: true
                resettable: true
                defaultValue: mouseSettings.defaults.aimSpeed ?? 100
                live: false
                onMoved: value => veyra.setPreference("ps5MouseAimSpeed", Math.round(value))
            }
        }
        VRow {
            label: qsTr("鼠标起步补偿")
            hint: qsTr("0% 使用环顾曲线本身的起步推量。全屏徒步时按 F3，用同一对左右地标测量轻移速度。")
            value: Math.round(ps5MouseStart.displayedValue) + "%"
            VSlider {
                id: ps5MouseStart
                objectName: "ps5-mouse-start-percent"
                implicitWidth: 190
                from: 0
                to: 30
                stepSize: 1
                value: veyra.preferences.ps5MouseStartPercent ?? mouseSettings.defaults.startPercent ?? 0
                valueFromModel: true
                resettable: true
                defaultValue: mouseSettings.defaults.startPercent ?? 0
                live: false
                onMoved: value => veyra.setPreference("ps5MouseStartPercent", Math.round(value))
            }
        }
        VRow {
            label: qsTr("精准慢移平滑")
            hint: qsTr("0% 补偿时，举枪按鼠标报告的时间估算手速，轻移更稳。环顾沿用 F2/F3 曲线。关闭可对比举枪手感。")
            hintBelow: true
            VSwitch {
                objectName: "ps5-precision-smoothing"
                checked: veyra.preferences.ps5PrecisionSmoothing ?? mouseSettings.defaults.precisionSmoothing ?? true
                enabled: ps5MouseStart.value === 0
                onToggled: checked => veyra.setPreference("ps5PrecisionSmoothing", checked)
            }
        }
    }
    DialogSection { text: qsTr("环顾曲线") }
    DialogGroup {
        Ps5LookCurvePlot {
            preview: mouseSettings.shown ? veyra.ps5LookCurvePreview : null
        }
        VRow {
            visible: (veyra.preferences.ps5LookRates || []).length >= 3
            label: qsTr("校准")
            VButton { text: qsTr("恢复默认曲线"); ghost: true; onClicked: veyra.setPreference("ps5LookRates", []) }
        }
    }
}
