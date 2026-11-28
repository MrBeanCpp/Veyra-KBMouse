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
