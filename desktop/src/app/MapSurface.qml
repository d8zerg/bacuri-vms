pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import Bacuri.Vms.Client.Map
import Bacuri.Vms.Client.Ui

Rectangle {
    id: board
    required property MapScene scene
    required property string point
    required property var counts
    signal choose(string point)
    signal centered(string point, point location)
    signal markerHover(string point, point location, bool hovered)
    signal picked(real x, real y)
    property bool picking: false
    property var draftSector: null
    property var landmarks: []
    property var footprint: []
    property string overlayImage
    property real overlayOpacity: 0.55
    function fitFootprint() {
        if (plan || footprint.length !== 4 || !available)
            return;
        const xs = footprint.map(p => p[0]), ys = footprint.map(p => p[1]);
        lon = (Math.min(...xs) + Math.max(...xs)) / 2;
        lat = (Math.min(...ys) + Math.max(...ys)) / 2;
        const span = Math.max((Math.max(...xs) - Math.min(...xs)) / Math.max(1, width), (Math.max(...ys) - Math.min(...ys)) / Math.cos(lat * Math.PI / 180) / Math.max(1, height));
        level = Math.max(minLevel, Math.min(maxLevel, Math.log2(0.8 * 360 / (512 * Math.max(span, 1e-10)))));
    }
    readonly property bool plan: !!scene.current.plan
    property real level: 1
    property real lat: 0
    property real lon: 0
    property string cameraKey
    property bool badImage: false
    readonly property bool available: scene.status === "ready" && !badImage
    readonly property real minLevel: plan ? 1 : Math.max(0, (scene.current.min_zoom || 0) - 1)
    readonly property real maxLevel: plan ? 6 : picking ? 22 : Math.min(22, (scene.current.max_zoom || 0) + 3)
    color: Tokens.raised
    radius: Tokens.radius
    clip: true
    function initialize() {
        const row = scene.current;
        const key = (row.key || "") + (row.revision || "");
        if (!row.key || key === cameraKey)
            return;
        cameraKey = key;
        badImage = false;
        if (plan) {
            level = 1;
            floor.contentX = 0;
            floor.contentY = 0;
        } else {
            const b = row.bounds;
            if (!b || b.length !== 4)
                return;
            lat = (b[1] + b[3]) / 2;
            lon = (b[0] + b[2]) / 2;
            const span = Math.max(b[2] - b[0], (b[3] - b[1]) / Math.cos(lat * Math.PI / 180));
            level = Math.max(minLevel, Math.min(maxLevel, Math.log2(Math.max(200, Math.min(width, height)) * 360 / (512 * Math.max(span, 0.00001)))));
        }
    }
    Component.onCompleted: initialize()
    Connections {
        target: board.scene
        function onChanged() {
            board.initialize();
        }
    }
    function zoomBy(delta) {
        const z = Math.max(minLevel, Math.min(maxLevel, level + delta));
        if (z === level)
            return;
        const cx = (floor.contentX + width / 2) / Math.max(1, floor.contentWidth);
        const cy = (floor.contentY + height / 2) / Math.max(1, floor.contentHeight);
        level = z;
        if (plan) {
            floor.contentX = Math.max(0, Math.min(floor.contentWidth - width, cx * floor.contentWidth - width / 2));
            floor.contentY = Math.max(0, Math.min(floor.contentHeight - height, cy * floor.contentHeight - height / 2));
        }
    }
    activeFocusOnTab: available
    Accessible.role: Accessible.Graphic
    Accessible.name: scene.current.name || qsTr("Map")
    Accessible.description: qsTr("Arrow keys pan the map. Plus and minus change the zoom.")
    Keys.onPressed: event => {
        if (!available || event.modifiers & (Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier)) return
        const stride = Math.max(1, Math.round(Math.min(width, height) / 5))
        let dx = 0, dy = 0
        switch (event.key) {
        case Qt.Key_Left: dx = -stride; break
        case Qt.Key_Right: dx = stride; break
        case Qt.Key_Up: dy = -stride; break
        case Qt.Key_Down: dy = stride; break
        case Qt.Key_Plus: case Qt.Key_Equal: zoomBy(1); break
        case Qt.Key_Minus: zoomBy(-1); break
        default: return
        }
        event.accepted = true
        if (!dx && !dy) return
        if (plan) {
            floor.contentX = Math.max(0, Math.min(floor.contentWidth - floor.width, floor.contentX + dx))
            floor.contentY = Math.max(0, Math.min(floor.contentHeight - floor.height, floor.contentY + dy))
        } else if (geo.item) geo.item.pan(-dx, -dy)
    }
    Rectangle {
        anchors.fill: parent; z: 10
        visible: board.activeFocus
        color: "transparent"; border.color: Tokens.focus; border.width: Tokens.lineFocus
    }
    function chooseMarker(id) {
        board.choose(id);
    }
    component Landmark: Rectangle {
        required property string caption
        z: 5
        radius: Tokens.radius
        color: Tokens.surface
        border.color: Tokens.focus
        border.width: Tokens.lineFocus
        width: label.implicitWidth + 2 * Tokens.space1
        height: label.implicitHeight + Tokens.space1
        KitLabel {
            id: label
            anchors.centerIn: parent
            text: parent.caption
            textFormat: Text.PlainText
            typeSize: Tokens.textCaption
        }
    }
    Loader {
        id: geo
        anchors.fill: parent
        active: !board.plan && board.scene.status === "ready"
        sourceComponent: MapView {
            id: region
            objectName: "regionMap"
            latitude: board.lat
            longitude: board.lon
            zoom: board.level
            styleJson: board.scene.asset
            MouseArea {
                anchors.fill: parent
                cursorShape: board.picking ? Qt.CrossCursor : pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor
                property point last
                property point start
                onPressed: m => {
                    start = Qt.point(m.x, m.y);
                    last = start;
                }
                onReleased: m => {
                    if (board.picking && Math.hypot(m.x - start.x, m.y - start.y) < Qt.styleHints.startDragDistance) {
                        const geo = region.unproject(Qt.point(m.x, m.y));
                        board.picked(geo.x, geo.y);
                    }
                }
                onPositionChanged: m => {
                    if (pressed) {
                        region.pan(m.x - last.x, m.y - last.y);
                        last = Qt.point(m.x, m.y);
                    }
                }
                onWheel: event => board.zoomBy(event.angleDelta.y > 0 ? 1 : -1)
            }
            Image {
                source: board.footprint.length === 4 ? board.overlayImage : ""
                cache: false
                width: 1
                height: 1
                smooth: true
                opacity: board.overlayOpacity
                visible: source.toString() !== ""
                transform: Matrix4x4 {
                    matrix: {
                        const revision = region.projectionRevision;
                        const corners = board.footprint;
                        if (corners.length !== 4)
                            return Qt.matrix4x4();
                        const a = region.project(corners[0][0], corners[0][1]);
                        const b = region.project(corners[1][0], corners[1][1]);
                        const d = region.project(corners[3][0], corners[3][1]);
                        return Qt.matrix4x4(b.x - a.x, d.x - a.x, 0, a.x, b.y - a.y, d.y - a.y, 0, a.y, 0, 0, 1, 0, 0, 0, 0, 1);
                    }
                }
            }
            Repeater {
                model: board.landmarks
                delegate: Landmark {
                    required property var modelData
                    caption: modelData.label
                    readonly property point location: {
                        const revision = region.projectionRevision;
                        return region.project(modelData.x, modelData.y);
                    }
                    x: location.x - width / 2
                    y: location.y - height / 2
                }
            }
            Repeater {
                model: board.scene.markers
                delegate: MapMarker {
                    required property var modelData
                    enabled: !board.picking
                    placement: board.draftSector && selected ? Object.assign({}, modelData, {
                        view: board.draftSector
                    }) : modelData
                    selected: board.point === modelData.point_id
                    newEvents: board.counts[modelData.point_id] || 0
                    readonly property point position: {
                        const revision = region.projectionRevision;
                        return region.project(modelData.x, modelData.y);
                    }
                    x: position.x - width / 2
                    y: position.y - height / 2
                    onClicked: {
                        board.chooseMarker(modelData.point_id)
                        board.centered(modelData.point_id, mapToItem(null, width / 2, height / 2))
                    }
                    onHoveredChanged: board.markerHover(modelData.point_id, mapToItem(board, width / 2, height / 2), hovered)
                }
            }
        }
    }
    Flickable {
        id: floor
        objectName: "floorViewport"
        anchors.fill: parent
        clip: true
        visible: board.plan && board.available
        boundsBehavior: Flickable.StopAtBounds
        readonly property real fit: Math.min(width / Math.max(1, board.scene.current.width || 1), height / Math.max(1, board.scene.current.height || 1))
        contentWidth: Math.max(width, drawing.width)
        contentHeight: Math.max(height, drawing.height)
        Item {
            id: drawing
            width: (board.scene.current.width || 0) * floor.fit * board.level
            height: (board.scene.current.height || 0) * floor.fit * board.level
            x: (floor.contentWidth - width) / 2
            y: (floor.contentHeight - height) / 2
            Image {
                id: raster
                objectName: "floorImage"
                anchors.fill: parent
                source: board.plan ? board.scene.asset : ""
                cache: false
                onStatusChanged: board.badImage = status === Image.Error
            }
            TapHandler {
                enabled: board.picking
                onTapped: event => board.picked(event.position.x / drawing.width, event.position.y / drawing.height)
            }
            Repeater {
                model: board.landmarks
                delegate: Landmark {
                    required property var modelData
                    caption: modelData.label
                    x: modelData.x * drawing.width - width / 2
                    y: modelData.y * drawing.height - height / 2
                }
            }
            Repeater {
                model: board.plan && board.available ? board.scene.markers : []
                delegate: MapMarker {
                    required property var modelData
                    enabled: !board.picking
                    placement: board.draftSector && selected ? Object.assign({}, modelData, {
                        view: board.draftSector
                    }) : modelData
                    selected: board.point === modelData.point_id
                    newEvents: board.counts[modelData.point_id] || 0
                    x: modelData.x * drawing.width - width / 2
                    y: modelData.y * drawing.height - height / 2
                    onClicked: {
                        board.chooseMarker(modelData.point_id)
                        board.centered(modelData.point_id, mapToItem(null, width / 2, height / 2))
                    }
                    onHoveredChanged: board.markerHover(modelData.point_id, mapToItem(board, width / 2, height / 2), hovered)
                }
            }
        }
        ScrollBar.vertical: ScrollBar {}
        ScrollBar.horizontal: ScrollBar {}
    }
    ColumnLayout {
        anchors.centerIn: parent
        visible: !board.available
        KitLabel {
            Layout.alignment: Qt.AlignHCenter
            text: board.badImage || board.scene.status === "plan_unavailable" ? qsTr("Floor plan unavailable") : board.scene.status === "no_region" ? qsTr("No region installed") : board.scene.status === "loading" ? qsTr("Loading map…") : qsTr("Map unavailable")
        }
        KitButton {
            Layout.alignment: Qt.AlignHCenter
            visible: board.scene.status !== "loading"
            text: qsTr("Reload")
            symbol: "rotate-cw"
            onClicked: {
                board.badImage = false;
                board.scene.retry();
            }
        }
    }
    Frame {
        visible: board.available
        anchors.right: parent.right
        anchors.top: board.picking ? undefined : parent.top
        anchors.bottom: board.picking ? parent.bottom : undefined
        anchors.margins: Tokens.space2
        anchors.bottomMargin: board.picking && !board.plan ? credit.parent.height + Tokens.space2 : Tokens.space2
        padding: Tokens.lineThin
        background: Rectangle {
            radius: Tokens.radius / 2
            color: Tokens.surface
            border.color: Tokens.line
        }
        contentItem: RowLayout {
            spacing: 0
            KitButton {
                objectName: "mapZoomOut"
                symbol: "minus"
                text: qsTr("Zoom out")
                enabled: board.level > board.minLevel
                onClicked: board.zoomBy(-1)
            }
            KitButton {
                objectName: "mapZoomIn"
                symbol: "plus"
                text: qsTr("Zoom in")
                enabled: board.level < board.maxLevel
                onClicked: board.zoomBy(1)
            }
        }
    }
    Rectangle {
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        visible: !board.plan && board.available
        width: Math.min(board.width, credit.implicitWidth + 2 * Tokens.space1)
        height: credit.implicitHeight + Tokens.space1
        color: Tokens.surface
        KitLabel {
            id: credit
            width: Math.max(0, parent.width - 2 * Tokens.space1)
            anchors.centerIn: parent
            typeSize: Tokens.textCaption
            text: [board.scene.current.attribution, board.scene.current.source_time?.slice(0, 10)].filter(Boolean).join(" · ")
        }
    }
}
