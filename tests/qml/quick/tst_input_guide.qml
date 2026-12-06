import QtQuick
import QtTest
import Veyra 1.0

Item {
    id: scene
    width: 800
    height: 450
    Ps5InputGuide {
        id: guide
        onPositionSaved: (horizontal, vertical) => position = [horizontal, vertical]
    }
    SignalSpy { id: saves; target: guide; signalName: "positionSaved" }
    SignalSpy { id: captures; target: guide; signalName: "captureRequested" }

    TestCase {
        name: "InputGuide"
        when: windowShown

        function init() {
            guide.captured = false
            guide.armed = true
            guide.driving = false
            guide.mapMenu = false
            guide.throttleGear = 3
            guide.autoHide = true
            guide.position = [1, 0]
            guide.viewport = Qt.rect(0, 0, 800, 450)
            saves.clear()
            captures.clear()
            tryCompare(guide, "opacity", 1)
        }

        function test_dragThenClick() {
            const from = guide.mapToItem(scene, 12, 12)
            mousePress(scene, from.x, from.y)
            mouseMove(scene, from.x - 190, from.y + 130)
            mouseRelease(scene, from.x - 190, from.y + 130)
            compare(captures.count, 0)
            compare(saves.count, 1)
            verify(Math.abs(guide.x + 12 - (from.x - 190)) <= 1)
            verify(Math.abs(guide.y + 12 - (from.y + 130)) <= 1)
            const saved = guide.position
            guide.viewport = Qt.rect(25, 35, 480, 270)
            compare(guide.x, guide.leftEdge + saved[0] * guide.travelX)
            compare(guide.y, guide.topEdge + saved[1] * guide.travelY)
            mouseClick(guide, 12, 12)
            compare(captures.count, 1)
            compare(saves.count, 1)
        }

        function test_transientAndHelp() {
            guide.armed = false
            guide.captured = true
            tryCompare(guide, "visible", false, 3000)
            guide.mapMenu = true
            tryCompare(guide, "opacity", 1)
            guide.toggleHelp()
            wait(2250)
            compare(guide.opacity, 1)
            guide.toggleHelp()
            tryCompare(guide, "visible", false, 3000)
            guide.mapMenu = false
            guide.driving = true
            tryCompare(guide, "opacity", 1)
            tryCompare(guide, "visible", false, 3000)
            guide.throttleGear = 2
            tryCompare(guide, "opacity", 1)
            guide.autoHide = false
            wait(2250)
            compare(guide.opacity, 1)
        }

        function test_expandedAtBottomEdge() {
            guide.position = [0, 1]
            guide.viewport = Qt.rect(25, 35, 480, 270)
            guide.fullscreen = true
            guide.armed = false
            guide.captured = true
            guide.driving = true
            const collapsedY = guide.y
            guide.toggleHelp()
            verify(guide.y >= guide.topEdge)
            verify(guide.y + guide.height * guide.scale <= 35 + 270)
            verify(guide.x + guide.width * guide.scale <= 25 + 480)
            guide.toggleHelp()
            compare(guide.y, collapsedY)
            guide.fullscreen = false
        }
    }
}
