pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

Rectangle {
    id: guide
    objectName: "ps5-input-mode-badge"
    readonly property bool videoCover: true
    readonly property bool passiveVideoCover: !armed && connectionHint.length > 0 && !captured
    readonly property real coverRadius: radius
    property bool fullscreen: false
    property bool xbox: false
    property bool armed: false
    property string connectionHint: ""
    property bool captured: false
    property bool driving: false
    property bool mapMenu: false
    property int throttleGear: 3
    property string calibrationHint: ""
    property bool expanded: false
    property bool trackingMode: false
    property rect viewport: Qt.rect(0, 0, parent ? parent.width : 0, parent ? parent.height : 0)
    property var position: [1, 0]
    property bool autoHide: true
    signal positionSaved(real horizontal, real vertical)
    signal captureRequested()
    readonly property bool eligible: captured && availableWidth > 0 && viewport.height > 0
    readonly property string modeLabel: mapMenu ? qsTr("地图") : driving ? qsTr("驾驶") : qsTr("徒步")
    readonly property color modeColor: driving && !mapMenu ? Theme.accent : Theme.ok
    readonly property int paddingY: expanded ? 10 : 7
    readonly property real availableWidth: Math.max(0, viewport.width - 32)
    readonly property real travelX: Math.max(0, availableWidth - width * scale)
    readonly property real travelY: Math.max(0, viewport.height - 32 - height * scale)
    readonly property real leftEdge: viewport.x + 16
    readonly property real topEdge: viewport.y + 16
    readonly property bool waiting: !captured && (armed || connectionHint.length > 0)

    visible: (waiting || eligible) && availableWidth > 0 && viewport.height > 32 && opacity > 0
    opacity: waiting || (eligible && (!autoHide || expanded || reveal.running)) ? 1 : 0
    Behavior on opacity { NumberAnimation { duration: Theme.d(140) } }
    x: leftEdge + (drag.moved ? drag.offsetX : position[0] * travelX)
    y: topEdge + (drag.moved ? drag.offsetY : position[1] * travelY)
    width: Math.min(availableWidth, expanded ? (fullscreen && driving && !mapMenu ? 474 : 320) : Math.max(96, header.implicitWidth + 24))
    height: content.implicitHeight + paddingY * 2
    transformOrigin: Item.TopLeft
    scale: expanded ? Math.min(1, Math.max(1, viewport.height - 32) / Math.max(1, height)) : 1
    radius: expanded ? 11 : height / 2
    color: Theme.card
    border.width: 1
    border.color: Theme.stroke2

    function toggleHelp() {
        if (!eligible) return
        entryHint.stop()
        expanded = !expanded
        if (!expanded) reveal.restart()
    }
    function beginModeTracking() {
        // Capture and its restored mode can arrive in either binding order.
        trackingMode = eligible
    }
    function syncEligibility() {
        if (eligible) {
            entryHint.restart()
            reveal.restart()
            Qt.callLater(beginModeTracking)
        } else {
            trackingMode = false
            entryHint.stop()
            reveal.stop()
            switchHint.stop()
            expanded = false
        }
    }
    onDrivingChanged: if (eligible && trackingMode) {
        reveal.restart()
        if (!autoHide) switchHint.restart()
    }
    onMapMenuChanged: if (eligible && trackingMode) reveal.restart()
    onThrottleGearChanged: if (eligible && trackingMode && driving && !mapMenu) reveal.restart()
    onEligibleChanged: syncEligibility()
    Component.onCompleted: syncEligibility()

    Timer {
        id: reveal
        interval: 2000
    }
    Timer {
        id: entryHint
        interval: 3000
    }
    Timer {
        id: switchHint
        interval: 1400
    }

    Rectangle {
        objectName: "ps5-input-mode-toast"
        readonly property bool videoCover: true
        readonly property real coverRadius: radius
        visible: switchHint.running && !guide.autoHide && !guide.expanded && !guide.mapMenu
        x: Math.max(guide.leftEdge - guide.x, guide.width - width)
        y: guide.y + guide.height + 6 + height <= guide.viewport.y + guide.viewport.height
           ? guide.height + 6 : -height - 6
        width: Math.min(guide.availableWidth, switchText.implicitWidth + 22)
        height: switchText.implicitHeight + 12
        radius: height / 2
        color: Theme.card
        border.width: 1
        border.color: Theme.stroke2

        Text {
            id: switchText
            objectName: "ps5-input-mode-toast-text"
            anchors.centerIn: parent
            width: Math.min(implicitWidth, Math.max(0, parent.width - 16))
            elide: Text.ElideRight
            text: guide.driving ? qsTr("已切换到驾驶") : qsTr("已切换到徒步")
            color: guide.modeColor
            font.family: Theme.fontUi
            font.pixelSize: 12
            font.weight: Font.DemiBold
        }
    }

    MouseArea {
        id: drag
        anchors.fill: parent
        z: 1
        enabled: guide.armed && !guide.captured
        preventStealing: true
        cursorShape: pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor
        property point startPointer
        property point startOffset
        property real offsetX: 0
        property real offsetY: 0
        property bool moved: false
        onPressed: mouse => {
            startPointer = mapToItem(guide.parent, mouse.x, mouse.y)
            startOffset = Qt.point(guide.x - guide.leftEdge, guide.y - guide.topEdge)
            moved = false
        }
        onPositionChanged: mouse => {
            if (!pressed) return
            const pointer = mapToItem(guide.parent, mouse.x, mouse.y)
            const dx = pointer.x - startPointer.x, dy = pointer.y - startPointer.y
            if (!moved && Math.hypot(dx, dy) < Qt.styleHints.startDragDistance) return
            offsetX = Math.max(0, Math.min(guide.travelX, startOffset.x + dx))
            offsetY = Math.max(0, Math.min(guide.travelY, startOffset.y + dy))
            moved = true
        }
        onReleased: {
            if (moved) {
                guide.positionSaved(guide.travelX > 0 ? offsetX / guide.travelX : guide.position[0],
                                    guide.travelY > 0 ? offsetY / guide.travelY : guide.position[1])
                moved = false
            } else if (containsMouse) {
                guide.captureRequested()
            }
        }
        onCanceled: moved = false
    }

    component KeyGroup: Column {
        id: group
        property string heading: ""
        required property var entries
        Layout.preferredWidth: 160
        spacing: 6

        Text {
            visible: group.heading.length > 0
            text: group.heading
            color: Theme.accent
            font.family: Theme.fontUi
            font.pixelSize: 12
            font.weight: Font.DemiBold
        }
        Repeater {
            model: group.entries
            delegate: Item {
                id: entry
                required property var modelData
                width: group.width
                height: Math.max(action.height, keys.height)
                Text {
                    id: action
                    width: Math.max(0, entry.width - keys.width - 10)
                    text: entry.modelData[0]
                    wrapMode: Text.WrapAtWordBoundaryOrAnywhere
                    color: Theme.t2
                    font.family: Theme.fontUi
                    font.pixelSize: 12
                }
                Text {
                    id: keys
                    anchors.right: parent.right
                    width: Math.min(implicitWidth, entry.width * 0.65)
                    text: entry.modelData[1]
                    horizontalAlignment: Text.AlignRight
                    wrapMode: Text.WrapAtWordBoundaryOrAnywhere
                    color: Theme.t1
                    font.family: Theme.fontMono
                    font.pixelSize: 12
                }
            }
        }
    }

    ColumnLayout {
        id: content
        x: 12
        y: guide.paddingY
        width: guide.width - 24
        spacing: 10

        RowLayout {
            id: header
            Layout.fillWidth: true
            spacing: 8

            Rectangle {
                Layout.preferredWidth: 6
                Layout.preferredHeight: 6
                radius: 3
                color: guide.calibrationHint || guide.connectionHint ? Theme.warn : guide.modeColor
            }
            Text {
                id: mode
                objectName: "ps5-input-guide-mode"
                Layout.fillWidth: true
                text: guide.connectionHint || (guide.armed ? qsTr("点击画面接管键鼠") : guide.calibrationHint || guide.modeLabel)
                color: Theme.t1
                font.family: Theme.fontUi
                font.pixelSize: 13
                font.weight: Font.DemiBold
                wrapMode: Text.WrapAtWordBoundaryOrAnywhere
            }
            Rectangle {
                visible: guide.captured && guide.driving && !guide.mapMenu
                implicitWidth: gearText.implicitWidth + 12
                implicitHeight: gearText.implicitHeight + 6
                radius: 4
                color: Theme.accentSoft
                Text {
                    id: gearText
                    objectName: "ps5-input-throttle-gear"
                    anchors.centerIn: parent
                    text: qsTr("%1 挡").arg(guide.throttleGear)
                    color: Theme.t1
                    font.family: Theme.fontUi
                    font.pixelSize: 11
                    font.weight: Font.DemiBold
                }
            }
            Rectangle {
                visible: guide.captured
                implicitWidth: f1.implicitWidth + 12
                implicitHeight: f1.implicitHeight + 6
                radius: 4
                color: guide.expanded ? Theme.accentSoft : Theme.card3
                Text {
                    id: f1
                    anchors.centerIn: parent
                    text: "F1"
                    color: Theme.t1
                    font.family: Theme.fontMono
                    font.pixelSize: 11
                }
            }
            Text {
                visible: guide.captured && (guide.expanded || entryHint.running)
                text: guide.expanded ? qsTr("收起") : qsTr("键位")
                color: Theme.t2
                font.family: Theme.fontUi
                font.pixelSize: 11
            }
        }

        Rectangle {
            visible: guide.expanded
            Layout.fillWidth: true
            Layout.preferredHeight: 1
            color: Theme.stroke2
        }
        KeyGroup {
            visible: guide.expanded && !guide.driving && !guide.mapMenu
            Layout.fillWidth: true
            entries: [
                [qsTr("移动 / 奔跑 / 蹲下"), "WASD / Shift / Ctrl"],
                [qsTr("瞄准 / 开火"), qsTr("鼠标右键 / 左键")],
                [qsTr("掩护 / 互动"), qsTr("Q / F 或 E")],
                [qsTr("换弹 / 近战"), "R / G"],
                [qsTr("武器轮盘"), qsTr("按住 Tab 划向武器，松开选中")]
            ].concat(guide.fullscreen ? [
                [qsTr("瞄准时调倍率 / 换肩"), "滚轮 / ←"]
            ] : []).concat(guide.fullscreen && !guide.xbox ? [[qsTr("转速 / 低速校准"), "F2 / F3"]] : [])
        }
        GridLayout {
            visible: guide.expanded && guide.driving && !guide.mapMenu
            Layout.fillWidth: true
            columns: guide.width >= 390 ? 2 : 1
            columnSpacing: 16
            rowSpacing: 10

            KeyGroup {
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignTop
                heading: guide.fullscreen ? qsTr("地面与水上") : ""
                entries: [
                    [qsTr("油门 / 刹车"), "W / S"],
                    [qsTr("油门换挡"), "B"],
                    [qsTr("转向 / 手刹"), qsTr("A/D / 空格")],
                    [qsTr("离开载具"), "F"]
                ].concat(guide.fullscreen ? [
                    [qsTr("前倾 / 后仰"), qsTr("左 Shift / 左 Ctrl")],
                    [qsTr("喇叭 / 车灯"), "E / X"],
                    [qsTr("左灯 / 右灯"), "1 / 3"],
                    [qsTr("电台 / 载具菜单"), qsTr("长按 Q · 滚轮切台")],
                    [qsTr("拔／收枪 · 开火"), qsTr("点按 Tab · 左键")],
                    [qsTr("车内互动"), qsTr("长按鼠标右键")]
                ] : [])
            }
            KeyGroup {
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignTop
                heading: qsTr("飞行")
                entries: [
                    [qsTr("横滚"), qsTr("小键盘 4/6 · A/D · J/L")],
                    [qsTr("偏航"), qsTr("小键盘 7/9 · U/O")]
                ].concat(guide.fullscreen ? [
                    [qsTr("俯仰"), qsTr("小键盘 8/5 · I/K")],
                    [qsTr("起落架"), "G"]
                ] : [])
            }
        }
        KeyGroup {
            visible: guide.expanded && guide.mapMenu
            Layout.fillWidth: true
            entries: [
                [qsTr("平移 / 缩放"), qsTr("移动鼠标 / 滚轮")],
                [qsTr("十字键上 / 下"), "W / S"],
                [qsTr("设目的地 / 放标记"), qsTr("左键或 Enter / 空格")],
                [guide.xbox ? qsTr("地图互动（Y）") : qsTr("地图互动（△）"), "F / E"],
                [qsTr("切换页签"), "Tab / Q"]
            ]
        }
        KeyGroup {
            visible: guide.expanded && guide.fullscreen && !guide.mapMenu
            Layout.fillWidth: true
            heading: qsTr("通用")
            entries: [
                [guide.xbox ? qsTr("确认（A）") : qsTr("确认（×）"), "T / Enter"],
                [qsTr("十字键"), qsTr("方向键 · 滚轮上下")],
                [qsTr("十字键下 / 右"), qsTr("Z / 长按左 Alt")],
                [qsTr("暂停 / 地图快捷键"), "Esc / M"],
                [guide.xbox ? qsTr("视图（View）") : qsTr("触摸板"), "V"],
                [qsTr("双摇杆按下"), "Caps Lock"],
                [qsTr("接线"), qsTr("长按 H")]
            ]
        }
        Rectangle {
            visible: guide.expanded
            Layout.fillWidth: true
            Layout.preferredHeight: 1
            color: Theme.stroke
        }
        Text {
            visible: guide.expanded
            Layout.fillWidth: true
            text: guide.mapMenu ? qsTr("M / Esc 退出地图  ·  F10 释放键鼠")
                                : qsTr("中键 / F6 切换模式  ·  F10 释放键鼠")
            wrapMode: Text.WrapAtWordBoundaryOrAnywhere
            color: Theme.t2
            font.family: Theme.fontUi
            font.pixelSize: 11
        }
    }
}
