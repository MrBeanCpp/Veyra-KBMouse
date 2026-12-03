import QtQuick
import QtTest
import Veyra

Item {
    width: 640
    height: 360
    QtObject {
        id: feed
        property var rows: []
        property bool listening: false
        property var preferences: ({})
        function setPreference(key, value) {
            const copy = Object.assign({}, preferences)
            copy[key] = value
            preferences = copy
        }
        signal ps5PromptFrame()
        signal ps5KeyboardMouseChanged()
        function setPs5PromptRecognition(on) { listening = on }
        function ps5PromptLabels(w, h) { return rows }
    }
    Ps5PromptOverlay {
        id: layer
        anchors.fill: parent
        bridge: feed
        active: false
    }
    TestCase {
        name: "Ps5PromptOverlay"
        when: windowShown
        Component { id: iconsRow; Ps5PromptIconsRow { bridge: feed } }
        Component { id: xboxGroup; XboxMappingGroup { bridge: feed } }
        function test_xboxMappingKeepsPs5Preferences() {
            feed.preferences = { ps5PromptIcons: true, ps5KeyboardMouseEnabled: false }
            const group = createTemporaryObject(xboxGroup, layer.parent)
            const toggle = findChild(group, "xbox-keyboard-mouse-switch")
            const icons = findChild(group, "xbox-prompt-icons-switch")
            verify(!icons.enabled && !icons.checked && !toggle.checked)
            toggle.toggled(true)
            compare(toggle.checked, true)
            compare(feed.preferences.ps5KeyboardMouseEnabled, false)
            compare(feed.preferences.ps5PromptIcons, true)
            group.gamepadEnabled = false
            verify(!toggle.enabled)
        }
        function test_sourcesShareIconPreference() {
            feed.preferences = ({})
            const stream = createTemporaryObject(iconsRow, layer.parent)
            const capture = createTemporaryObject(iconsRow, layer.parent)
            const a = findChild(stream, "ps5-prompt-icons-switch")
            const b = findChild(capture, "ps5-prompt-icons-switch")
            verify(a.checked && b.checked)
            a.toggled(false)
            compare(feed.preferences.ps5PromptIcons, false)
            compare(b.checked, false)
            b.toggled(true)
            compare(a.checked, true)
        }
        function test_mapMenuSurvivesOneEmptyUpdate() {
            layer.active = true
            const rows = ["Ctrl","C","Space","T","Backspace"].map((key,i) =>
                ({key, x: .97, y: .55+i*.07, pad: .03}))
            feed.rows = rows
            feed.ps5PromptFrame()
            feed.rows = []
            feed.ps5PromptFrame()
            compare(layer.hints.length, 5)
            feed.rows = rows
            feed.ps5PromptFrame()
            wait(90)
            compare(layer.hints.length, 5)
            feed.rows = rows.slice(2)
            feed.ps5PromptFrame()
            compare(layer.hints.length, 3)
            feed.rows = []
            feed.ps5PromptFrame()
            tryCompare(layer, "hints", [], 250)
            layer.active = false
        }
        function test_heldDrinkMenuReordersRows() {
            const row = (key, y) => ({key, x: .4, y, pad: .10, faceRgb: 0xf5f5f5,
                                       shoulder: key !== "Backspace"})
            const capFor = key => layer.children.find(item => item.hint?.key === key)
            function show(rows) {
                feed.rows = rows
                feed.ps5PromptFrame()
                verify(waitForRendering(layer, 100))
            }
            layer.active = true
            const keys = ["Q", "Backspace", "Mouse1"]
            show([row("Q", .3), row("Backspace", .5), row("Mouse1", .7)])
            const reference = keys.map(key => grabImage(capFor(key)))
            verify(!reference[0].equals(reference[2]))
            for (let i=0; i<4; ++i) {
                // The recognizer can discover the same buttons in a different order.
                show([row("Backspace", .7), row("Q", .5)])
                verify(grabImage(capFor("Q")).equals(reference[0]))
                show([row("Mouse1", .7), row("Q", .3), row("Backspace", .5)])
                keys.forEach((key, index) => verify(grabImage(capFor(key)).equals(reference[index])))
            }
            layer.active = false
        }
        function test_visibleLetterInk() {
            layer.active = true
            for (const key of ["R", "T", "Q"]) {
                const shoulder = key === "Q"
                feed.rows = [{key, shoulder, x: .5, y: .5, pad: .10, faceRgb: 0xaaaaaa}]
                feed.ps5PromptFrame()
                const cap = layer.children.find(item => item.hint?.key === key)
                verify(cap && cap.visible)
                tryVerify(() => {
                    const im = grabImage(cap)
                    let l = im.width, r = -1, t = im.height, b = -1
                    for (let y = 0; y < im.height; ++y) {
                        for (let x = 0; x < im.width; ++x) {
                            if (im.alpha(x,y) < 200 || im.red(x,y) > 65) continue
                            l = Math.min(l,x); r = Math.max(r,x)
                            t = Math.min(t,y); b = Math.max(b,y)
                        }
                    }
                    return b-t+1 >= im.height * .56 && b-t+1 <= im.height * .90
                        && Math.abs(l+r+1-im.width) <= 3 && Math.abs(t+b+1-im.height) <= 3
                }, 120)
            }
            layer.active = false
        }
        function test_positionAndExpiry() {
            layer.active = true
            verify(feed.listening)
            feed.rows = [{key: "F", x: .5, y: .6, pad: .03, floating: true}]
            feed.ps5PromptFrame()
            compare(layer.hints.length, 1)
            const cap = layer.children.find(item => item.hint !== undefined && item.hint !== null)
            verify(cap && cap.visible)
            verify(Math.abs(cap.x + cap.width/2 - layer.width * .5) < 1)
            verify(cap.width < .03 * layer.height)
            compare(cap.width, cap.height)
            compare(cap.radius, cap.width / 2)
            feed.rows = [{key: "C", x: .96, y: .9, pad: .03, floating: false}]
            feed.ps5PromptFrame()
            compare(layer.hints[0].key, "C")
            verify(Math.abs(cap.x + cap.width/2 - layer.width * .96) < 1)
            const center = cap.x + cap.width/2
            for (const key of ["Space", "Backspace", "Mouse1", "Mouse2", "WheelUp", "WheelDown"]) {
                feed.rows = [{key: key, x: .96, y: .9, pad: .03, floating: false}]
                feed.ps5PromptFrame()
                verify(cap.pictogram)
                compare(cap.x + cap.width/2, center)
            }
            feed.rows = [{key: "Mouse1", x: .96, y: .9, pad: .03, floating: false, shoulder: true, faceRgb: 0xedeef0}]
            feed.ps5PromptFrame()
            verify(cap.width > cap.height)
            compare(cap.color.toString(), "#edeef0")
            verify(cap.exactVideoCover)
            tryCompare(layer, "hints", [], 500)
            layer.active = false
            verify(!feed.listening)
            feed.ps5PromptFrame()
            compare(layer.hints.length, 0)
        }
    }
}
