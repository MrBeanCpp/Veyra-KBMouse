import QtQuick

Item {
    id: overlay
    required property var bridge
    required property bool active
    property var hints: []
    visible: active
    function sync() {
        if (!bridge) return
        bridge.setPs5PromptRecognition(active)
        if (!active) hints = []
    }
    onActiveChanged: sync()
    Component.onCompleted: sync()

    function refresh() {
        if (!active || !bridge) return
        const dpr = overlay.Screen.devicePixelRatio
        const next = overlay.bridge.ps5PromptLabels(overlay.width * dpr, overlay.height * dpr)
        if (next.length) expiry.restart()
        else expiry.stop()
        // Keep delegates and their native-video cutouts still when only the video changed.
        if (next.length === overlay.hints.length && next.every((v,i) => {
            const old = overlay.hints[i]
            return old.key === v.key && old.floating === v.floating
                && old.faceRgb === v.faceRgb && old.shoulder === v.shoulder
                && old.x === v.x && old.y === v.y && old.pad === v.pad
        })) return
        overlay.hints = next
    }
    onWidthChanged: refresh()
    onHeightChanged: refresh()
    Connections {
        target: overlay.bridge
        enabled: overlay.active
        function onPs5PromptFrame() { overlay.refresh() }
        function onPs5KeyboardMouseChanged() { overlay.refresh() }
    }
    Timer {
        id: expiry
        interval: 130
        onTriggered: overlay.hints = []
    }

    Repeater {
        model: 16
        delegate: Rectangle {
            id: cap
            required property int index
            readonly property var hint: overlay.hints[index] ?? null
            readonly property bool videoCover: true
            readonly property bool passiveVideoCover: true
            readonly property bool exactVideoCover: true
            readonly property real coverRadius: radius
            readonly property bool shoulder: !!hint?.shoulder
            readonly property int faceRgb: hint?.faceRgb ?? 0xf9f9f9
            readonly property real dpr: overlay.Screen.devicePixelRatio
            function snap(value: real): real { return Math.round(value * dpr) / dpr }
            readonly property real size: hint ? hint.pad * overlay.height : 0
            readonly property real cx: hint ? hint.x * overlay.width : 0
            readonly property real cy: hint ? hint.y * overlay.height : 0
            visible: !!hint && x >= 0 && x + width <= overlay.width && y >= 0 && y + height <= overlay.height
            // Shoulder legends sit on a flat-bottomed plate inside the hold ring.
            // Paint over the ink only, leaving the game's rim and progress animation visible.
            width: snap(size * (shoulder ? .87 : .92))
            height: shoulder ? snap(size * .61) : width
            radius: shoulder ? size * .09 : width / 2
            x: snap(cx - width/2)
            y: snap(cy - height/2)
            color: Qt.rgba(((faceRgb >>> 16) & 255) / 255, ((faceRgb >>> 8) & 255) / 255, (faceRgb & 255) / 255, 1)
            readonly property string key: hint ? hint.key : ""
            readonly property bool pictogram: ["Space", "Backspace", "Mouse1", "Mouse2", "WheelUp", "WheelDown"].includes(key)
            FontMetrics { id: metrics; font: legend.font }
            Text {
                id: legend
                visible: !cap.pictogram
                text: visible ? cap.key : ""
                readonly property rect ink: metrics.tightBoundingRect(text)
                x: cap.snap((cap.width - ink.width) / 2 - ink.x)
                y: cap.snap((cap.height - ink.height) / 2 - ink.y - baselineOffset)
                font.family: "Segoe UI"
                font.weight: Font.Bold
                font.pixelSize: Math.max(1, Math.round(text.length > 2 ? cap.width * .42
                    : text.length > 1 ? cap.width * .50 : cap.height * .74))
                color: "#161616"
            }
            Loader {
                anchors.centerIn: parent
                width: cap.snap(cap.height * (cap.shoulder ? .94 : .74))
                height: width
                active: cap.pictogram && cap.visible
                sourceComponent: Canvas {
                    readonly property string glyph: cap.key
                    onGlyphChanged: requestPaint()
                    onPaint: {
                        const c = getContext("2d")
                        c.reset()
                        c.scale(width / 20, height / 20)
                        c.strokeStyle = c.fillStyle = "#161616"
                        c.lineWidth = 1.9
                        c.lineJoin = c.lineCap = "round"
                        c.beginPath()
                        if (glyph === "Space") {
                            c.moveTo(2,7.5); c.lineTo(2,12.5); c.lineTo(18,12.5); c.lineTo(18,7.5)
                        } else if (glyph === "Backspace") {
                            c.moveTo(1.5,10); c.lineTo(7.5,4.5); c.lineTo(18.5,4.5); c.lineTo(18.5,15.5)
                            c.lineTo(7.5,15.5); c.closePath()
                            c.moveTo(9,7.8); c.lineTo(13.5,12.3); c.moveTo(13.5,7.8); c.lineTo(9,12.3)
                        } else {
                            c.roundedRect(4,1,12,18,5,5); c.stroke(); c.beginPath()
                            if (glyph === "Mouse1" || glyph === "Mouse2") {
                                c.save(); c.roundedRect(4,1,12,18,5,5); c.clip()
                                c.fillRect(glyph === "Mouse1" ? 4 : 10,1,6,8); c.restore()
                                c.beginPath(); c.moveTo(4,9); c.lineTo(16,9)
                                c.moveTo(10,1); c.lineTo(10,9)
                            } else {
                                const top = glyph === "WheelUp" ? 6 : 13
                                const end = 19 - top
                                c.moveTo(10,end); c.lineTo(10,top); c.lineTo(7.5,10)
                                c.moveTo(10,top); c.lineTo(12.5,10)
                            }
                        }
                        c.stroke()
                    }
                }
            }
        }
    }
}
