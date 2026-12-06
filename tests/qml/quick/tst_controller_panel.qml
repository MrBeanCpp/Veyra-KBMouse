import QtQuick
import QtQuick.Window
import QtTest
import Veyra 1.0

Item {
    id: fixture
    width: 980
    height: 760

    Component {
        id: player
        Window {
            id: playerWindow
            width: 1100
            height: 760
            x: 24
            y: 36
            property alias controllerPanel: panel
            property alias mockBridge: backend
            QtObject {
                id: backend
                property var preferences: ({controllerPanelSplit: true, controllerPanelWidth: 420})
                property var ps5: ({state: "off", busy: false, active: false})
                property var ps5Control: ({available: true, enabled: false, state: "off"})
                property var ps5Profiles: []
                property var ps5LoginPrompt: ({})
                property bool isCapture: true
                property string sourceKind: "capture"
                property var xboxControl: ({available: true, enabled: false, state: "off"})
                property string submittedPin: ""
                property string pinRequestId: ""
                property string pairedCode: ""
                property int ps5RestartCalls: 0
                property int xboxResyncCalls: 0
                signal ps5PairSaved()

                property QtObject xbox: QtObject {
                    property var state: ({signedIn: false, selected: "", busy: false})
                    property var consoles: []
                    property int signinCalls: 0
                    function load() {}
                    function signIn() { signinCalls++ }
                    function select(id) { state = Object.assign({}, state, {selected: id}) }
                }

                function ps5Load() {}
                function setPreference(key, value) {
                    const next = Object.assign({}, preferences)
                    next[key] = value
                    preferences = next
                }
                function ps5Set(key, value) {
                    const next = Object.assign({}, ps5)
                    next[key] = value
                    ps5 = next
                }
                function ps5Pair(code) {
                    pairedCode = code
                    ps5 = Object.assign({}, ps5, {busy: true})
                }
                function ps5ControlSet(key, value) {
                    const changes = {}
                    changes[key] = value
                    if (key === "enabled") changes.state = value ? "starting" : "off"
                    ps5Control = Object.assign({}, ps5Control, changes)
                }
                function ps5ControlRestart() {
                    ps5RestartCalls++
                    ps5Control = Object.assign({}, ps5Control, {state: "starting"})
                }
                function ps5SendLoginPin(request, pin) {
                    pinRequestId = request
                    submittedPin = pin
                    return true
                }
                function xboxControlSet(key, value) {
                    const changes = {}
                    changes[key] = value
                    if (key === "enabled") changes.state = value ? "starting" : "off"
                    xboxControl = Object.assign({}, xboxControl, changes)
                }
                function resyncXboxGamepad() {
                    xboxResyncCalls++
                    return true
                }
            }

            ControllerPanelWindow {
                id: panel
                owner: playerWindow
                bridge: backend
            }

        }
    }

    TestCase {
        name: "ControllerPanel"
        when: windowShown

        function createPlayer() {
            const owner = createTemporaryObject(player, fixture)
            verify(owner !== null)
            owner.visible = true
            tryCompare(owner, "visible", true)
            return owner
        }

        function open(owner, options) {
            const panel = owner.controllerPanel
            panel.open(options)
            tryCompare(panel, "visible", true)
            checkDock(owner, panel.dockWidth)
            verify(panel.content)
            return panel
        }

        function checkDock(owner, width) {
            const panel = owner.controllerPanel
            tryCompare(panel, "width", width)
            tryCompare(panel, "height", owner.height)
            tryCompare(panel, "x", owner.x + owner.width - width)
            tryCompare(panel, "y", owner.y)
        }

        function find(panel, name) {
            const item = findChild(panel.content, name)
            verify(item !== null, name)
            return item
        }

        function click(panel, name) {
            wait(25)
            const item = find(panel, name)
            tryVerify(() => item.visible && item.enabled && item.width > 0 && item.height > 0, 3000, name)
            const body = find(panel, "controller-panel-body")
            for (let parent = item.parent; parent; parent = parent.parent) {
                if (parent !== body.contentItem) continue
                const y = item.mapToItem(body.contentItem, 0, item.height / 2).y
                if (y < body.contentY || y > body.contentY + body.height)
                    body.contentY = Math.max(0, Math.min(body.contentHeight - body.height, y - body.height / 2))
                break
            }
            wait(25)
            mouseClick(item)
        }

        function test_widthAndCollapse_data() {
            return [{tag: "380", width: 380}, {tag: "420", width: 420}, {tag: "520", width: 520}]
        }

        function test_widthAndCollapse(data) {
            const owner = createPlayer()
            const panel = owner.controllerPanel
            owner.mockBridge.setPreference("controllerPanelWidth", data.width)
            open(owner, {platform: "ps5", page: "connect"})
            checkDock(owner, data.width)
            compare(panel.rightInset, data.width)
            compare(panel.overlay, false)

            owner.width = 820
            tryCompare(panel, "overlay", true)
            compare(panel.rightInset, 0)
            click(panel, "controller-panel-collapse")
            compare(panel.folded, true)
            checkDock(owner, 40)
            owner.x += 31
            owner.y += 18
            checkDock(owner, 40)
            click(panel, "controller-panel-expand")
            compare(panel.folded, false)
            checkDock(owner, data.width)
            owner.width = 1240
            checkDock(owner, data.width)
            tryCompare(panel, "rightInset", data.width)
            panel.dismiss()
            tryCompare(panel, "visible", false)
            tryCompare(panel, "rightInset", 0)
        }

        function test_dockFollowsOwnerAcrossReopen() {
            const owner = createPlayer()
            const panel = open(owner, {platform: "ps5", page: "connect"})
            owner.x += 84
            owner.y += 57
            owner.width = 1260
            owner.height = 705
            owner.mockBridge.setPreference("controllerPanelWidth", 500)
            checkDock(owner, 500)
            compare(panel.rightInset, 500)
            owner.hide()
            tryCompare(panel, "visible", false)
            compare(panel.rightInset, 0)

            owner.x += 53
            owner.y += 21
            owner.width = 1020
            owner.height = 665
            owner.show()
            tryCompare(panel, "visible", true)
            checkDock(owner, 500)
            panel.dismiss()
            tryCompare(panel, "visible", false)
            open(owner, {page: "connect"})
            checkDock(owner, 500)
            compare(panel.rightInset, 500)
        }

        function test_inlinePairPinAndFailure() {
            const owner = createPlayer()
            const bridge = owner.mockBridge
            const panel = open(owner, {page: "connect", captureOnly: true})
            const connection = panel.content.connectionView
            compare(connection.phase, "nopair")
            compare(find(panel, "controller-panel-primary").enabled, false)
            find(panel, "controller-panel-ps5-account").text = "42"
            find(panel, "controller-panel-ps5-address").text = "192.0.2.1"
            find(panel, "controller-panel-ps5-pair-pin").text = "12345678"
            click(panel, "controller-panel-primary")
            compare(bridge.pairedCode, "12345678")
            compare(bridge.ps5.account, "42")
            compare(bridge.ps5.host, "192.0.2.1")
            bridge.ps5Profiles = [{id: "ps5", label: "PS5 Lab", host: "192.0.2.1"}]
            bridge.ps5 = Object.assign({}, bridge.ps5, {busy: false, profile: "ps5"})
            bridge.ps5PairSaved()
            tryCompare(connection, "phase", "connecting")
            bridge.ps5LoginPrompt = {requestId: "local-pin-request", controlOnly: true}
            tryCompare(connection, "phase", "pin")
            verify(connection.activePage)
            const inlinePin = find(panel, "controller-panel-ps5-login-pin")
            verify(inlinePin.visible)
            findChild(inlinePin, "ps5-login-pin-input").text = "0123"
            click(panel, "ps5-login-pin-submit")
            compare(bridge.pinRequestId, "local-pin-request")
            compare(bridge.submittedPin, "0123")
            bridge.ps5LoginPrompt = ({})
            bridge.ps5Control = {available: true, enabled: true, state: "failed", message: "Fixture failure"}
            tryCompare(connection, "phase", "failed")
            compare(find(panel, "controller-panel-status-detail").text, "Fixture failure")
            click(panel, "controller-panel-status-action")
            compare(bridge.ps5RestartCalls, 1)
            bridge.ps5Control = {available: true, enabled: true, state: "connected", pad: "DualSense", gyro: true}
            tryCompare(connection, "phase", "connected")
            compare(connection.level, "ok")
        }

        function test_xboxControllerPath() {
            const owner = createPlayer()
            const bridge = owner.mockBridge
            const panel = open(owner, {platform: "xbox", page: "connect", captureOnly: true})
            const connection = panel.content.connectionView
            compare(panel.xbox, true)
            compare(connection.phase, "signin")
            click(panel, "controller-panel-primary")
            compare(bridge.xbox.signinCalls, 1)
            bridge.xbox.state = {signedIn: true, selected: "", busy: false}
            bridge.xbox.consoles = [{id: "xboxOne", name: "Xbox Lab"}]
            tryCompare(connection, "phase", "host")
            click(panel, "controller-panel-xbox-host-xboxOne")
            tryCompare(connection, "paired", true)
            verify(!bridge.xboxControl.enabled)
            click(panel, "controller-panel-primary")
            tryCompare(connection, "phase", "connecting")
            compare(bridge.xboxControl.host, "xboxOne")
            bridge.xboxControl = {available: true, enabled: true, state: "connected", host: "xboxOne"}
            tryCompare(connection, "phase", "connected")
            const resyncBtn = find(panel, "controller-panel-xbox-resync")
            verify(resyncBtn.visible)
            click(panel, "controller-panel-xbox-resync")
            compare(bridge.xboxResyncCalls, 1)
        }

    }
}
