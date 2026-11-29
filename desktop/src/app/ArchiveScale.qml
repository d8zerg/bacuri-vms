pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import Bacuri.Vms.Client.Ui

FocusScope {
    id: scale
    required property Workspace workspace
    required property WindowCommands registry
    required property string pointId
    required property real initialStart
    required property real initialEnd
    required property real positionMs
    signal selected(real position)
    property real startMs: 0
    property real spanMs: 60000
    required property var blocks
    property var sound: []
    function addSound(from, until, amplitude) {
        sound = sound.filter(b => b.end > startMs && b.start < startMs + spanMs).slice(-1023)
        sound.push({start:from, end:until, amplitude:amplitude})
        chart.requestPaint()
    }
    function clearSound() { sound = []; chart.requestPaint() }
    onBlocksChanged: chart.requestPaint()
    readonly property real fraction: (positionMs - startMs) / spanMs
    implicitHeight: Tokens.scaled(48)
    activeFocusOnTab: true
    Accessible.role: Accessible.Slider
    Accessible.name: qsTr("Recording timeline")
    Accessible.description: model.error || registry.localTime(new Date(Math.round(startMs)).toISOString())
    function reset() {
        if (initialEnd <= initialStart || initialStart <= 0 || !visible || !pointId) {
            fetch.stop()
            model.clear()
            return
        }
        startMs = initialStart
        spanMs = Math.min(86400000, Math.max(1, initialEnd - initialStart))
        fetch.restart()
    }
    function zoom(f, span, anchor) {
        const next = Math.min(86400000, Math.max(1, span))
        startMs = anchor - f * next
        spanMs = next
        fetch.restart()
    }
    function pick(pos) {
        const t = Math.floor(startMs + Math.min(1, Math.max(0, pos)) * spanMs)
        selected(Math.min(t, Math.ceil(startMs + spanMs) - 1))
    }
    onInitialStartChanged: reset()
    onInitialEndChanged: reset()
    onPointIdChanged: reset()
    onVisibleChanged: reset()
    onSpanMsChanged: chart.requestPaint()
    onStartMsChanged: chart.requestPaint()
    Keys.onLeftPressed: selected(Math.max(startMs, positionMs - 1000))
    Keys.onRightPressed: selected(Math.min(startMs+spanMs-1, positionMs + 1000))
    Timer {
        id: fetch
        interval: 160
        onTriggered: {
            if (scale.visible && scale.initialStart > 0) {
                const from = Math.floor(scale.startMs)
                model.load(scale.workspace, scale.pointId, from, Math.min(from + 86400000, Math.ceil(scale.startMs + scale.spanMs)))
            }
        }
    }
    ArchiveTimeline { id: model; onChanged: chart.requestPaint() }
    KitLabel {
        anchors.centerIn: chart
        visible: !!model.error
        text: model.error
        color: Tokens.textOnVideo
        z: 1
    }
    readonly property var colors: ({recorded: Tokens.rind, gap: Tokens.danger, pending_catalog: Tokens.warning,
        unavailable: Tokens.muted, uncertain: Tokens.warning, indexed: Tokens.action, index_gap: Tokens.muted,
        hits: Tokens.success, events: Tokens.danger, protected: Tokens.info, frames: Tokens.textOnVideo})
    Canvas {
        id: chart
        anchors { fill: parent; leftMargin: Tokens.space2; rightMargin: Tokens.space2; bottomMargin: Tokens.scaled(18) }
        onPaint: {
            const ctx = getContext("2d")
            ctx.clearRect(0,0,width,height)
            const lanes = {protected:0,events:0, recorded:1,gap:1,pending_catalog:1,unavailable:1,
                uncertain:2,frames:2,indexed:3,index_gap:3,hits:3}
            const h = height / 4
            ctx.fillStyle = Tokens.control
            ctx.fillRect(0,h,width,h)
            const bands = model.bands
            for (const b of bands) {
                const x = (b.start-scale.startMs) / scale.spanMs * width
                const w = Math.max(2,(b.end-b.start) / scale.spanMs * width)
                ctx.fillStyle = scale.colors[b.kind]
                ctx.fillRect(x,lanes[b.kind]*h,w,b.kind === "hits" ? Math.max(1,h*(b.strength || 1)) : h)
            }
            for (const block of scale.blocks) {
                ctx.fillStyle = Tokens.textOnVideo
                for (const edge of [block.start,block.end])
                    ctx.fillRect((edge-scale.startMs)/scale.spanMs*width,h,1,h)
            }
            for (const sample of scale.sound) {
                ctx.fillStyle = Tokens.info
                const volume = Math.max(1, h*Math.min(1,sample.amplitude*3))
                ctx.fillRect((sample.start-scale.startMs)/scale.spanMs*width,height-volume,
                    Math.max(1,(sample.end-sample.start)/scale.spanMs*width),volume)
            }
        }
        Rectangle {
            x: scale.fraction * parent.width
            visible: scale.positionMs > 0 && scale.fraction >= 0 && scale.fraction < 1
            width: Tokens.scaled(2); height: parent.height
            color: Tokens.textOnVideo
        }
    }
    readonly property var tickTimes: {
        const spacing = spanMs / Math.max(1, Math.floor(chart.width / Tokens.scaled(150)))
        const steps = [1,2,5,10,20,50,100,200,500,1000,2000,5000,10000,15000,30000,
                       60000,120000,300000,600000,900000,1800000,3600000,7200000,10800000,21600000,43200000,86400000]
        const step = steps.find(s => s >= spacing) || steps[steps.length - 1]
        const times = []
        for (let t = Math.ceil(startMs / step) * step; t < startMs + spanMs; t += step)
            times.push(t)
        return times
    }
    Repeater {
        model: scale.tickTimes
        KitLabel {
            required property var modelData
            readonly property real tickX: chart.x + (modelData - scale.startMs) / scale.spanMs * chart.width
            x: Math.max(0, Math.min(scale.width - width, tickX - width / 2))
            Rectangle {
                x: parent.tickX - parent.x
                anchors.bottom: parent.top
                width: 1; height: Tokens.scaled(3)
                color: Tokens.textOnVideo
            }
            anchors.bottom: scale.bottom
            typeSize: Tokens.textCaption
            color: Tokens.textOnVideo
            text: scale.registry.localTime(new Date(modelData).toISOString(), false, scale.spanMs < 5000)
        }
    }
    MouseArea {
        id: pointer
        objectName: "scalePointer"
        anchors.fill: chart
        acceptedButtons: Qt.LeftButton
        preventStealing: true
        hoverEnabled: true
        property real initialY
        property real initialX
        property real originalSpan
        property real anchorTime
        property bool dragging: false
        readonly property real pointerTime: scale.startMs + mouseX / Math.max(1,width) * scale.spanMs
        onWheel: wheel => {
            const fraction = wheel.x / width
            scale.zoom(fraction, scale.spanMs * Math.pow(2,-wheel.angleDelta.y/240), scale.startMs + fraction*scale.spanMs)
        }
        onPressed: mouse => {
            scale.forceActiveFocus(Qt.MouseFocusReason)
            initialY = mouse.y; initialX = mouse.x; originalSpan = scale.spanMs; anchorTime = pointerTime; dragging = false
        }
        onPositionChanged: mouse => {
            if (!pressed) return
            if (Math.abs(mouse.y-initialY) > 4 || Math.abs(mouse.x-initialX) > 4) dragging = true
            if (dragging) scale.zoom(mouse.x/width, originalSpan * Math.pow(2,(mouse.y-initialY)/80), anchorTime)
        }
        onReleased: mouse => { if (!dragging) scale.pick(mouse.x/width) }
        ToolTip.visible: containsMouse && !pressed
        ToolTip.delay: 400
        ToolTip.text: {
            const states = model.bands.filter(b => b.start <= pointerTime && pointerTime < (b.end > b.start ? b.end : b.start + 3*scale.spanMs/Math.max(1,width))).map(b => b.kind)
            const names = {recorded: qsTr("Recorded"), gap: qsTr("Recording gap"), unavailable: qsTr("Media unavailable"),
                pending_catalog: qsTr("Pending catalog"), uncertain: qsTr("Uncertain time"), protected: qsTr("Protected interval"),
                index_gap: qsTr("Analysis gap"), indexed: qsTr("Indexed"), events:qsTr("Event"),hits:qsTr("Motion"),frames:qsTr("Frame")}
            return [scale.registry.localTime(new Date(Math.floor(pointerTime)).toISOString(), true, true),
                ...states.map(k => names[k]).filter(Boolean),model.error].filter(Boolean).join(" · ")
        }
    }
}
