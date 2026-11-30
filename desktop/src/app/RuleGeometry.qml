pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import Bacuri.Vms.Client.Ui

ColumnLayout {
    id: geometry
    required property VideoRuleEditor editor
    required property Item surface
    required property size frameSize
    property int mode: 0
    property int selected: -1
    readonly property string field: ["include", "exclude", "line"][mode]
    readonly property var regions: mode === 2 ? [] : editor.rule[field] || []
    onRegionsChanged: if (selected >= regions.length) selected = -1
    readonly property bool hasFrame: frameSize.width > 0 && frameSize.height > 0 && !!surface
    readonly property real aspect: hasFrame ? frameSize.width / frameSize.height : 16 / 9
    readonly property var coordinates: {
        if (mode === 2) return editor.rule.line || [0.5, 0, 0.5, 1]
        const r = regions[selected]
        return r ? [r.left, r.top, r.right, r.bottom] : [0, 0, 1, 1]
    }
    function replaceShape(shape) {
        if (mode === 2) editor.edit({line: shape})
        else {
            const list = regions.slice()
            if (selected < 0 && list.length >= 8) return
            const index = selected < 0 ? list.length : selected
            list[index] = shape
            editor.edit({[field]: list})
            selected = index
        }
    }
    KitSegmentedControl {
        objectName: "ruleGeometryMode"
        vertical: geometry.width < Tokens.scaled(325)
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        label: qsTr("Geometry")
        labels: [qsTr("Zone"), qsTr("Exclusion"), qsTr("Line")]
        currentIndex: geometry.mode
        onSelected: index => { geometry.mode = index; geometry.selected = -1 }
    }
    RowLayout {
        Layout.fillWidth: true
        KitChoice {
            Layout.fillWidth: true
            visible: geometry.mode !== 2
            symbol: "layers"; label: qsTr("Region")
            model: [{text: qsTr("New region"), value: -1}].concat(geometry.regions.map((r, i) => ({text: qsTr("Region %1").arg(i + 1), value: i})))
            currentIndex: geometry.selected + 1
            onActivated: index => geometry.selected = index - 1
        }
        KitLabel { visible: geometry.mode === 2; Layout.fillWidth: true; Layout.minimumWidth: 0; text: qsTr("Crossing line") }
        KitButton {
            symbol: "minus"; text: qsTr("Remove shape")
            enabled: geometry.mode === 2 ? !!geometry.editor.rule.line : geometry.selected >= 0
            onClicked: {
                if (geometry.mode === 2) geometry.editor.edit({line: null})
                else geometry.editor.edit({[geometry.field]: geometry.regions.filter((v, i) => i !== geometry.selected)})
                geometry.selected = -1
            }
        }
    }
    Rectangle {
        id: preview
        Layout.fillWidth: true
        Layout.preferredHeight: Math.min(width / geometry.aspect, Tokens.scaled(340))
        color: Tokens.video
        Item {
            id: imageArea
            anchors.centerIn: parent
            width: Math.min(parent.width, parent.height * geometry.aspect)
            height: width / geometry.aspect
            visible: geometry.hasFrame
            ShaderEffectSource {
                anchors.fill: parent
                sourceItem: geometry.hasFrame ? geometry.surface : null
                readonly property real cropWidth: sourceItem ? Math.min(sourceItem.width, sourceItem.height * geometry.aspect) : 0
                readonly property real cropHeight: cropWidth / geometry.aspect
                sourceRect: sourceItem ? Qt.rect((sourceItem.width - cropWidth)/2, (sourceItem.height - cropHeight)/2, cropWidth, cropHeight) : Qt.rect(0,0,0,0)
                live: visible
            }
            Canvas {
                id: overlay
                anchors.fill: parent
                readonly property var rule: geometry.editor.rule
                readonly property color includeColor: Tokens.rind
                readonly property color excludeColor: Tokens.danger
                readonly property color lineColor: Tokens.warning
                readonly property int activeMode: geometry.mode
                readonly property int activeRegion: geometry.selected
                onActiveModeChanged: requestPaint()
                onActiveRegionChanged: requestPaint()
                onIncludeColorChanged: requestPaint()
                onExcludeColorChanged: requestPaint()
                onLineColorChanged: requestPaint()
                onRuleChanged: requestPaint()
                onWidthChanged: requestPaint()
                onHeightChanged: requestPaint()
                onPaint: {
                    const ctx = getContext("2d")
                    ctx.clearRect(0, 0, width, height)
                    function stroke(path, tint, dashed) {
                        ctx.beginPath(); path()
                        ctx.setLineDash([])
                        ctx.strokeStyle = Tokens.video
                        ctx.lineWidth = Tokens.lineFocus + 2
                        ctx.stroke()
                        ctx.setLineDash(dashed ? [7, 4] : [])
                        ctx.strokeStyle = tint
                        ctx.lineWidth = Tokens.lineFocus
                        ctx.stroke()
                        ctx.setLineDash([])
                    }
                    function mark(x, y) {
                        ctx.fillStyle = Tokens.textOnVideo
                        ctx.fillRect(x-3, y-3, 6, 6)
                        ctx.strokeStyle = Tokens.video
                        ctx.lineWidth = 1
                        ctx.strokeRect(x-3, y-3, 6, 6)
                    }
                    function box(r, exclusion, active) {
                        const x = r.left*width, y = r.top*height, u = r.right*width, v = r.bottom*height
                        stroke(() => ctx.rect(x, y, u-x, v-y), exclusion ? excludeColor : includeColor, exclusion)
                        if (active) { mark(x,y); mark(u,y); mark(x,v); mark(u,v) }
                    }
                    function line(x, y, u, v, active) {
                        stroke(() => { ctx.moveTo(x, y); ctx.lineTo(u, v) }, lineColor, false)
                        if (active) { mark(x,y); mark(u,v) }
                    }
                    ;(rule.include || []).forEach((r, i) => box(r, false, geometry.mode === 0 && geometry.selected === i))
                    ;(rule.exclude || []).forEach((r, i) => box(r, true, geometry.mode === 1 && geometry.selected === i))
                    const l = rule.line
                    if (l) line(l[0]*width,l[1]*height,l[2]*width,l[3]*height,geometry.mode === 2)
                    if (draw.pressed && draw.dragging) {
                        if (geometry.mode === 2) line(draw.origin.x,draw.origin.y,draw.corner.x,draw.corner.y,true)
                        else box(draw.region(), geometry.mode === 1, true)
                    }
                }
            }
            MouseArea {
                id: draw
                objectName: "ruleDrawing"
                anchors.fill: parent
                enabled: geometry.mode === 2 || geometry.selected >= 0 || geometry.regions.length < 8
                preventStealing: true
                cursorShape: Qt.CrossCursor
                Accessible.role: Accessible.Graphic
                Accessible.name: qsTr("Draw on the video frame")
                property point start
                property bool dragging: false
                property bool reverseLine: false
                property point origin
                property point corner
                function position(event) { return Qt.point(Math.max(0, Math.min(width, event.x)), Math.max(0, Math.min(height, event.y))) }
                function region() {
                    return {left: Math.min(origin.x, corner.x)/width, right: Math.max(origin.x, corner.x)/width,
                            top: Math.min(origin.y, corner.y)/height, bottom: Math.max(origin.y, corner.y)/height}
                }
                onPressed: event => {
                    start = position(event); origin = start; corner = start; dragging = false; reverseLine = false
                    if (geometry.mode === 2 ? geometry.editor.rule.line : geometry.selected >= 0) {
                        const v = geometry.coordinates
                        const ends = [Qt.point(v[0]*width, v[1]*height), Qt.point(v[2]*width, v[3]*height)]
                        if (geometry.mode !== 2) ends.push(Qt.point(ends[0].x,ends[1].y), Qt.point(ends[1].x,ends[0].y))
                        for (let i=0; i<ends.length; ++i) {
                            if (Math.hypot(start.x-ends[i].x, start.y-ends[i].y) <= Tokens.scaled(10)) {
                                origin = ends[i ^ 1]; reverseLine = i === 0; break
                            }
                        }
                    }
                }
                onPositionChanged: event => { if (pressed) { corner = position(event); dragging = Math.hypot(start.x-corner.x, start.y-corner.y) >= 2; overlay.requestPaint() } }
                onReleased: event => {
                    corner = position(event)
                    if (Math.hypot(start.x-corner.x, start.y-corner.y) < 2) return
                    const dx = Math.abs(corner.x-origin.x), dy = Math.abs(corner.y-origin.y)
                    if (geometry.mode === 2 && Math.hypot(dx, dy) >= 2)
                        geometry.replaceShape(reverseLine ? [corner.x/width, corner.y/height, origin.x/width, origin.y/height] : [origin.x/width, origin.y/height, corner.x/width, corner.y/height])
                    else if (geometry.mode !== 2 && dx >= 2 && dy >= 2) geometry.replaceShape(region())
                    overlay.requestPaint()
                }
                onCanceled: overlay.requestPaint()
            }
        }
        KitLabel {
            anchors.centerIn: parent
            visible: !geometry.hasFrame; color: Tokens.textOnVideo
            text: qsTr("Video frame unavailable")
        }
    }
    AdminDisclosure { id: precise; objectName: "ruleCoordinates"; text: qsTr("Coordinates (%)") }
    GridLayout {
        visible: precise.checked
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        columns: geometry.width < Tokens.scaled(290) ? 1 : 2
        component Coordinate: MapNumber {
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            required property int axis
            minimum: 0; maximum: 100
            text: String(Number((100 * geometry.coordinates[axis]).toFixed(3)))
        }
        Coordinate { id: x1; objectName: "ruleX1"; axis: 0; label: "X₁" }
        Coordinate { id: y1; objectName: "ruleY1"; axis: 1; label: "Y₁" }
        Coordinate { id: x2; objectName: "ruleX2"; axis: 2; label: "X₂" }
        Coordinate { id: y2; objectName: "ruleY2"; axis: 3; label: "Y₂" }
        KitButton {
            objectName: "ruleApplyCoordinates"; Layout.columnSpan: parent.columns; text: qsTr("Apply coordinates")
            enabled: x1.acceptable && y1.acceptable && x2.acceptable && y2.acceptable &&
                (geometry.mode === 2 ? x1.value !== x2.value || y1.value !== y2.value :
                 (geometry.selected >= 0 || geometry.regions.length < 8) && x1.value < x2.value && y1.value < y2.value)
            onClicked: geometry.replaceShape(geometry.mode === 2
                ? [x1.value/100, y1.value/100, x2.value/100, y2.value/100]
                : {left:x1.value/100, top:y1.value/100, right:x2.value/100, bottom:y2.value/100})
        }
    }
}
