import QtQuick
import QtQuick.Shapes

Item {
    id: overlay
    required property var bridge
    required property bool active
    property var hints: []
    // Vector capitals keep the ink centered inside the button at fractional display scales.
    readonly property var letters: ({
        F: "M6 16 V4 H14 M6 10 H13",
        T: "M4.5 4 H15.5 M10 4 V16",
        R: "M6 16 V4 H10.5 C16.5 4 16.5 10.7 10.5 10.7 H6 M10.5 10.7 L15 16",
        X: "M5.5 4 L14.5 16 M14.5 4 L5.5 16",
        C: "M14.6 5.3 C8.8 1 4.8 5 4.8 10 C4.8 15 8.8 19 14.6 14.7",
        Q: "M10 3.8 C3.3 3.8 3.3 15.2 10 15.2 C16.7 15.2 16.7 3.8 10 3.8 Z M10.9 12 L15 16.2",
        E: "M14 4 H6 V16 H14 M6 10 H13",
        S: "M14.1 5.1 C9.4 1.9 4.6 4.6 5.8 8 C6.8 10.5 13.8 9.4 14.2 12.6 C14.8 16.7 8.7 17.5 5.4 14.9",
        W: "M3.5 4 L6.6 16 L10 7.5 L13.4 16 L16.5 4"
    })
    readonly property var symbols: ({
        Space: "M2 7.5 V12.5 H18 V7.5",
        Backspace: "M1.5 10 L7.5 4.5 H18.5 V15.5 H7.5 Z M9 7.8 L13.5 12.3 M13.5 7.8 L9 12.3",
        Mouse1: "M4 9 H16 M10 1 V9", Mouse2: "M4 9 H16 M10 1 V9",
        WheelUp: "M10 13 V6 L7.5 10 M10 6 L12.5 10",
        WheelDown: "M10 6 V13 L7.5 10 M10 13 L12.5 10"
    })
    visible: active
    function sync() {
        if (!bridge) return
        bridge.setPs5PromptRecognition(active)
        if (!active) {
            menuGap.stop()
            expiry.stop()
            hints = []
        }
    }
    onActiveChanged: sync()
    Component.onCompleted: sync()

    function refresh(allowMenuGap = false) {
        if (!active || !bridge) return
        const dpr = overlay.Screen.devicePixelRatio
        const next = overlay.bridge.ps5PromptLabels(overlay.width * dpr, overlay.height * dpr)
        // The entire fixed menu can miss one observation during a map pan.
        // Only bridge an empty update. A changed row or binding takes effect immediately.
        if (allowMenuGap && !next.length && hints.length > 1) {
            if (!menuGap.running) menuGap.start()
            return
        }
        menuGap.stop()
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
        function onPs5PromptFrame() { overlay.refresh(true) }
        function onPs5KeyboardMouseChanged() { overlay.refresh() }
    }
    Timer {
        id: expiry
        interval: overlay.hints.length > 1 ? 200 : 130
        onTriggered: overlay.hints = []
    }
    Timer {
        id: menuGap
        interval: 80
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
            readonly property bool pictogram: !!overlay.symbols[key]
            readonly property string letterPath: overlay.letters[key] ?? ""
            FontMetrics { id: metrics; font: legend.font }
            Text {
                id: legend
                visible: !cap.pictogram && !cap.letterPath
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
            // Resolve the ink from the same key as the plate in this scene update.
            // Index-based delegates can change keys when a menu inserts a row.
            Shape {
                readonly property real inkSize: cap.snap(cap.height * (cap.letterPath ? (cap.shoulder ? 1.16 : .94)
                                                         : cap.shoulder ? .94 : .74))
                x: cap.snap(cap.cx - cap.x - inkSize / 2)
                y: cap.snap(cap.cy - cap.y - inkSize / 2)
                width: 20; height: 20
                scale: inkSize / 20
                transformOrigin: Item.TopLeft
                visible: cap.pictogram || !!cap.letterPath
                ShapePath {
                    fillColor: "transparent"
                    strokeColor: "#161616"
                    strokeWidth: cap.letterPath ? 2.15 : 1.9
                    capStyle: ShapePath.RoundCap
                    joinStyle: ShapePath.RoundJoin
                    PathSvg {
                        path: (cap.key.startsWith("Mouse") || cap.key.startsWith("Wheel")
                            ? "M9 1 H11 A5 5 0 0 1 16 6 V14 A5 5 0 0 1 11 19 H9 A5 5 0 0 1 4 14 V6 A5 5 0 0 1 9 1 Z " : "")
                            + (cap.letterPath || overlay.symbols[cap.key] || "")
                    }
                }
                ShapePath {
                    strokeColor: "transparent"
                    fillColor: "#161616"
                    PathSvg {
                        path: cap.key === "Mouse1" ? "M4 9 V6 Q4 1 9 1 H10 V9 Z"
                            : cap.key === "Mouse2" ? "M16 9 V6 Q16 1 11 1 H10 V9 Z" : ""
                    }
                }
            }
        }
    }
}
