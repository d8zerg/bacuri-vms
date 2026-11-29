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
    readonly property bool plan: !!scene.current.plan
    property real level: 1
    property real lat: 0
    property real lon: 0
    property string cameraKey
    property bool badImage: false
    readonly property bool available: scene.status === "ready" && !badImage
    readonly property real minLevel: plan ? 1 : Math.max(0, (scene.current.min_zoom || 0) - 1)
    readonly property real maxLevel: plan ? 6 : Math.min(22, (scene.current.max_zoom || 0) + 3)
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
    function chooseMarker(id) {
        board.choose(id);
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
                cursorShape: pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor
                property point last
                onPressed: m => last = Qt.point(m.x, m.y)
                onPositionChanged: m => {
                    if (pressed) {
                        region.pan(m.x - last.x, m.y - last.y);
                        last = Qt.point(m.x, m.y);
                    }
                }
                onWheel: event => board.zoomBy(event.angleDelta.y > 0 ? 1 : -1)
            }
            Repeater {
                model: board.scene.markers
                delegate: MapMarker {
                    required property var modelData
                    placement: modelData
                    selected: board.point === modelData.point_id
                    newEvents: board.counts[modelData.point_id] || 0
                    readonly property point position: {
                        const revision = region.projectionRevision;
                        return region.project(modelData.x, modelData.y);
                    }
                    x: position.x - width / 2
                    y: position.y - height / 2
                    onClicked: board.chooseMarker(modelData.point_id)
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
            Repeater {
                model: board.plan && board.available ? board.scene.markers : []
                delegate: MapMarker {
                    required property var modelData
                    placement: modelData
                    selected: board.point === modelData.point_id
                    newEvents: board.counts[modelData.point_id] || 0
                    x: modelData.x * drawing.width - width / 2
                    y: modelData.y * drawing.height - height / 2
                    onClicked: board.chooseMarker(modelData.point_id)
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
        anchors.top: parent.top
        anchors.margins: Tokens.space2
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
        width: credit.implicitWidth + 2 * Tokens.space1
        height: credit.implicitHeight + Tokens.space1
        color: Tokens.surface
        KitLabel {
            id: credit
            anchors.centerIn: parent
            typeSize: Tokens.textCaption
            text: [board.scene.current.attribution, board.scene.current.source_time?.slice(0, 10)].filter(Boolean).join(" · ")
        }
    }
}
