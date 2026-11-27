import QtQuick
import QtQuick.Layouts

ColumnLayout {
    id: chart
    objectName: "ps5-look-curve-plot"
    property var preview: null
    property bool lowSpeed: false
    readonly property real rateLimit: (lowSpeed ? preview?.lowRate : preview?.maxRate) ?? 1
    readonly property real stickLimit: lowSpeed ? 40 : 100
    Layout.fillWidth: true
    spacing: 6

    RowLayout {
        Layout.fillWidth: true
        Text {
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            text: chart.preview?.calibration === 2 ? qsTr("含低速校准")
                : chart.preview?.calibration === 1 ? qsTr("已校准转速") : qsTr("默认曲线")
            color: Theme.t2
            font.family: Theme.fontUi
            font.pixelSize: Theme.fsSmall
        }
        VSeg {
            objectName: "ps5-look-curve-range"
            options: [{ id: "full", label: qsTr("全范围") }, { id: "low", label: qsTr("低速放大") }]
            current: chart.lowSpeed ? "low" : "full"
            onPicked: id => chart.lowSpeed = id === "low"
        }
    }
    Text {
        text: qsTr("右摇杆推量 (%)")
        color: Theme.t2
        font.family: Theme.fontUi
        font.pixelSize: Theme.fsSmall
    }
    Canvas {
        id: graph
        objectName: "ps5-look-curve-canvas"
        Layout.fillWidth: true
        Layout.preferredHeight: 148
        readonly property real plotLeft: 32
        readonly property real plotRight: Math.max(plotLeft + 1, width - 26)
        readonly property real plotTop: 8
        readonly property real plotBottom: height - 22
        readonly property color gridColor: Theme.stroke2
        readonly property color tickColor: Theme.t2
        readonly property color lineColor: Theme.accent
        readonly property var samples: chart.preview?.points ?? []
        readonly property var hovered: {
            const x = hover.point.position.x
            const y = hover.point.position.y
            if (!hover.hovered || x < plotLeft || x > plotRight || y < plotTop || y > plotBottom)
                return null
            const rate = (x - plotLeft) / (plotRight - plotLeft) * chart.rateLimit
            for (let i = 1; i < samples.length; ++i) {
                if (samples[i].x >= rate) {
                    const previous = samples[i - 1], next = samples[i]
                    return rate - previous.x <= next.x - rate ? previous : next
                }
            }
            return null
        }
        function xForRate(rate) { return plotLeft + rate / chart.rateLimit * (plotRight - plotLeft) }
        function yForStick(stick) { return plotBottom - stick / chart.stickLimit * (plotBottom - plotTop) }

        onWidthChanged: requestPaint()
        onHeightChanged: requestPaint()
        onSamplesChanged: requestPaint()
        onGridColorChanged: requestPaint()
        onTickColorChanged: requestPaint()
        onLineColorChanged: requestPaint()
        Connections {
            target: chart
            function onRateLimitChanged() { graph.requestPaint() }
            function onStickLimitChanged() { graph.requestPaint() }
        }

        onPaint: {
            const ctx = getContext("2d")
            ctx.reset()
            ctx.strokeStyle = gridColor
            ctx.fillStyle = tickColor
            ctx.font = "11px sans-serif"
            ctx.beginPath()
            for (let i = 0; i <= 4; ++i) {
                const rate = chart.rateLimit * i / 4
                const stick = chart.stickLimit * i / 4
                const x = xForRate(rate), y = yForStick(stick)
                ctx.moveTo(plotLeft, y); ctx.lineTo(plotRight, y)
                ctx.moveTo(x, plotTop); ctx.lineTo(x, plotBottom)
                ctx.textAlign = "right"; ctx.textBaseline = "middle"
                ctx.fillText(stick.toFixed(0), plotLeft - 6, y)
                ctx.textAlign = "center"; ctx.textBaseline = "top"
                ctx.fillText(Number(rate.toFixed(1)).toString(), x, plotBottom + 6)
            }
            ctx.stroke()
            ctx.strokeStyle = lineColor
            ctx.lineWidth = 2
            ctx.beginPath()
            ctx.moveTo(plotLeft, plotBottom)
            for (const point of samples) {
                if (point.x > chart.rateLimit) break
                ctx.lineTo(xForRate(point.x), yForStick(point.y))
            }
            ctx.stroke()
        }

        HoverHandler { id: hover }
        Rectangle {
            visible: graph.hovered !== null
            x: graph.xForRate(graph.hovered?.x ?? 0) - width / 2
            y: graph.yForStick(graph.hovered?.y ?? 0) - height / 2
            width: 7; height: 7; radius: 4
            color: graph.lineColor
        }
    }
    RowLayout {
        Layout.fillWidth: true
        Text {
            Layout.fillWidth: true
            text: qsTr("目标转速 (°/s)")
            color: Theme.t2
            font.family: Theme.fontUi
            font.pixelSize: Theme.fsSmall
        }
        Text {
            text: graph.hovered ? qsTr("%1 °/s → %2%")
                .arg(graph.hovered.x.toFixed(1)).arg(graph.hovered.y.toFixed(1)) : ""
            color: Theme.t1
            font.family: Theme.fontMono
            font.pixelSize: Theme.fsSmall
        }
    }
}
