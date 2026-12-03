import QtQuick
import QtQuick.Window
import QtQuick.Controls
import QtQuick.Layouts

Window {
    id: panel
    objectName: "controller-panel-window"
    required property Window owner
    required property var bridge
    readonly property bool ps5Available: bridge.ps5Control?.available === true
    readonly property bool xboxAvailable: bridge.xboxControl?.available === true
    readonly property bool ownerVisible: owner.visible && owner.visibility !== Window.Minimized
    readonly property bool overlay: owner.width < 960
    readonly property int preferredWidth: Math.max(380, Math.min(520, Number(bridge.preferences?.controllerPanelWidth) || 420))
    readonly property int expandedWidth: Math.min(owner.width, preferredWidth)
    readonly property int dockWidth: overlay && folded ? Math.min(40, owner.width) : expandedWidth
    readonly property rect dockGeometry: Qt.rect(owner.x + owner.width - dockWidth, owner.y, dockWidth, owner.height)
    readonly property int rightInset: visible && !overlay ? expandedWidth : 0
    readonly property bool inlinePin: visible && opened && !folded && !xbox
    property bool opened: false
    property bool initialized: false
    property bool folded: false
    property bool xbox: false
    property bool captureOnly: true
    property int pendingWidth: preferredWidth

    signal captureSettingsRequested()
    signal streamStarted()

    transientParent: owner
    flags: Qt.Tool | Qt.FramelessWindowHint
    color: Theme.card
    title: qsTr("手柄控制")
    visible: ownerVisible && opened

    readonly property string platformKey: xbox ? "xbox" : "ps5"
    readonly property var content: panelLoader.item
    readonly property bool connected: content?.connectionView?.connected === true
    readonly property bool busy: content?.connectionView?.connecting === true
    readonly property bool pinRequested: !xbox && (bridge.ps5LoginPrompt?.requestId || "").length > 0
        && bridge.ps5LoginPrompt?.controlOnly === captureOnly

    // Resize and move the owned HWND together. Separate width and x updates
    // can expose the old backing-store contents at the new window edge.
    function syncDockGeometry() {
        const target = dockGeometry
        if (x !== target.x || y !== target.y || width !== target.width || height !== target.height)
            setGeometry(target.x, target.y, target.width, target.height)
    }
    function setPlatform(next) {
        if (next === xbox) return
        xbox = next
        content?.connectionView?.prepare()
    }
    function open(options) {
        options = options || ({})
        const before = platformKey
        const previouslyCaptureOnly = captureOnly
        if (options.platform === "xbox" && xboxAvailable) xbox = true
        else if (options.platform === "ps5" && ps5Available) xbox = false
        else if (!ps5Available && xboxAvailable) xbox = true
        if (options.captureOnly !== undefined) captureOnly = options.captureOnly
        if (!ps5Available && !xboxAvailable) return
        folded = false
        const prepare = !initialized || !opened || before !== platformKey || previouslyCaptureOnly !== captureOnly
        initialized = true
        if (prepare) content?.connectionView?.prepare()
        syncDockGeometry()
        opened = true
        raise()
        requestActivate()
    }
    function dismiss() {
        if (!opened) return
        opened = false
    }
    function toggle(options) {
        if (opened && !folded) dismiss()
        else open(options)
    }
    function collapse() {
        folded = true
        syncDockGeometry()
        owner.requestActivate()
    }
    onPinRequestedChanged: if (opened && pinRequested) {
        folded = false
    }
    onOverlayChanged: if (!overlay) folded = false
    onDockGeometryChanged: if (opened) Qt.callLater(syncDockGeometry)
    Timer {
        id: idleUnloadTimer
        interval: 15000
        onTriggered: if (!panel.opened && !panel.pinRequested) panel.initialized = false
    }
    onVisibleChanged: {
        if (visible) {
            idleUnloadTimer.stop()
            syncDockGeometry()
        } else if (initialized) {
            idleUnloadTimer.restart()
        }
    }
    onClosing: event => { event.accepted = false; dismiss() }

    Shortcut {
        sequence: "Ctrl+Alt+F1"
        context: Qt.WindowShortcut
        enabled: panel.visible
        onActivated: panel.toggle()
    }

    Loader {
        id: panelLoader
        anchors.fill: parent
        focus: true
        active: panel.initialized
        sourceComponent: FocusScope {
            id: scene
            focus: true
            clip: true
            readonly property alias connectionView: connection
            function resetScroll() { body.contentY = 0 }
            function cancelOrClose() {
                panel.dismiss()
            }
            Keys.onShortcutOverride: event => {
                if (event.key === Qt.Key_Escape) event.accepted = true
            }
            Keys.onEscapePressed: scene.cancelOrClose()

            Rectangle {
                anchors.fill: parent
                radius: Theme.rWindow
                color: Theme.card
                border.color: Theme.stroke2
                border.width: 1
                visible: panel.folded
                ControllerPanelButton {
                    anchors.top: parent.top
                    anchors.topMargin: 8
                    anchors.horizontalCenter: parent.horizontalCenter
                    objectName: "controller-panel-expand"
                    icon: true
                    iconName: "gamepad"
                    tip: qsTr("展开手柄面板")
                    onClicked: panel.open({platform: panel.platformKey})
                }
                Rectangle {
                    anchors.horizontalCenter: parent.horizontalCenter
                    y: 53
                    width: 7; height: 7; radius: 4
                    color: panel.connected ? Theme.ok : panel.busy || panel.pinRequested ? Theme.warn : Theme.t3
                }
            }

            Rectangle {
                id: surface
                anchors.fill: parent
                visible: !panel.folded
                radius: Theme.rWindow
                color: Theme.card
                border.color: Theme.stroke2
                border.width: 1

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 16
                    spacing: 12
                    enabled: panel.opened

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 6
                        VIcon { name: "gamepad"; size: 19; color: Theme.accent }
                        Text {
                            Layout.fillWidth: true
                            text: qsTr("手柄控制")
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.fsH3
                            font.weight: Font.DemiBold
                            color: Theme.t1
                            elide: Text.ElideRight
                        }
                        ControllerPanelButton {
                            objectName: "controller-panel-platform-ps5"
                            visible: panel.ps5Available
                            text: "PS5"
                            primary: !panel.xbox
                            fontSize: Theme.fsSmall
                            onClicked: panel.setPlatform(false)
                        }
                        ControllerPanelButton {
                            objectName: "controller-panel-platform-xbox"
                            visible: panel.xboxAvailable
                            text: "Xbox"
                            primary: panel.xbox
                            fontSize: Theme.fsSmall
                            onClicked: panel.setPlatform(true)
                        }
                        ControllerPanelButton {
                            objectName: "controller-panel-close"
                            icon: true
                            iconName: "x"
                            ghost: true
                            tip: qsTr("关闭窗口")
                            onClicked: panel.dismiss()
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        visible: panel.overlay
                        VTag { text: qsTr("覆盖画面中") }
                        Item { Layout.fillWidth: true }
                        ControllerPanelButton {
                            objectName: "controller-panel-collapse"
                            text: qsTr("收起")
                            ghost: true
                            onClicked: panel.collapse()
                        }
                    }

                    StatusCard {
                        objectName: "controller-panel-status"
                        Layout.fillWidth: true
                        level: connection.level
                        title: connection.title
                        detail: connection.detail
                        action: connection.actionLabel
                        onActionRequested: connection.performStatusAction()
                    }


                    Flickable {
                        id: body
                        objectName: "controller-panel-body"
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        boundsBehavior: Flickable.StopAtBounds
                        contentWidth: width
                        contentHeight: pages.implicitHeight
                        ScrollBar.vertical: VScrollBar { policy: ScrollBar.AsNeeded }
                        ColumnLayout {
                            id: pages
                            objectName: "controller-panel-pages"
                            // The board height depends on this width. Show the scrollbar
                            // without changing the width or crossing the overflow threshold again.
                            width: Math.max(0, body.width - 10)
                            spacing: 12
                            ControllerConnectionPage {
                                id: connection
                                Layout.fillWidth: true
                                activePage: visible && panel.opened && panel.visible && !panel.folded
                                bridge: panel.bridge
                                xbox: panel.xbox
                                captureOnly: panel.captureOnly
                                onCaptureSettingsRequested: panel.captureSettingsRequested()
                                onStreamStarted: panel.streamStarted()
                            }
                        }
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 4
                        ControllerPanelButton {
                            objectName: "controller-panel-primary"
                            Layout.fillWidth: true
                            visible: !panel.connected
                            primary: true
                            enabled: panel.connected || connection.primaryEnabled
                            text: connection.primaryLabel
                            onClicked: connection.connectOrPair()
                        }
                        Text {
                            Layout.fillWidth: true
                            visible: panel.connected
                            horizontalAlignment: Text.AlignHCenter
                            text: qsTr("手柄已在转发")
                            color: Theme.t2
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.fsSmall
                            wrapMode: Text.WordWrap
                        }
                    }
                }


                MouseArea {
                    objectName: "controller-panel-resize"
                    anchors.left: parent.left
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    width: 8
                    hoverEnabled: true
                    enabled: panel.opened
                    cursorShape: Qt.SizeHorCursor
                    property real startX: 0
                    onPressed: mouse => {
                        startX = mouse.x
                        panel.pendingWidth = panel.preferredWidth
                    }
                    onPositionChanged: mouse => {
                        if (pressed)
                            panel.pendingWidth = Math.round(Math.max(380, Math.min(520, panel.preferredWidth - mouse.x + startX)))
                    }
                    onReleased: if (panel.pendingWidth !== panel.preferredWidth)
                        panel.bridge.setPreference("controllerPanelWidth", panel.pendingWidth)
                    ToolTip.visible: pressed
                    ToolTip.text: qsTr("%1 px").arg(panel.pendingWidth)
                    Rectangle {
                        anchors.left: parent.left
                        anchors.verticalCenter: parent.verticalCenter
                        width: 2
                        height: 36
                        radius: 1
                        color: Theme.accent
                        visible: parent.containsMouse || parent.pressed
                    }
                }

            }
        }
    }
}
