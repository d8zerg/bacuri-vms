pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import Bacuri.Vms.Client.Ui
import org.freedesktop.gstreamer.Qt6GLVideoItem

ColumnLayout {
    id: page
    required property Workspace workspace
    signal monitor(string point, string event, string site, bool live, var interval, string at)
    signal monitorMarker(string point, point origin)
    readonly property bool editing: !!administration.item?.visible
    property string site
    property string point
    property string eventId
    property var activity: []
    property string feedState
    property string hoverPoint
    property point hoverPosition
    readonly property var marker: sceneModel.markers.find(m => m.point_id === point)
    readonly property var events: activity.filter(a => a.point_id === point)
    readonly property var counts: {
        const counts = {};
        for (const a of activity)
            if (!a.work_state || a.work_state === "new")
                counts[a.point_id] = (counts[a.point_id] || 0) + 1;
        return counts;
    }
    readonly property bool wide: width >= Tokens.scaled(750)
    spacing: Tokens.space2
    function clearHover() {
        hoverPoint = ""
        previewDelay?.stop()
        hoverVideo?.close()
    }
    function hover(id, position, entered) {
        if (!entered) {
            if (hoverPoint === id) clearHover()
            return
        }
        if (!visible) return
        const camera = workspace.points.lookup(id)
        if (camera.site_id !== site || !camera.can_preview || !(camera.can_live ?? camera.can_preview)) return
        clearHover()
        hoverPoint = id
        hoverPosition = position
        previewDelay.restart()
    }
    onVisibleChanged: if (!visible) clearHover()
    function selectPoint(id) {
        if (point !== id) {
            details.stop();
            details.resumeMode = "";
            eventId = "";
            point = id;
        }
    }
    function selectEvent(id) {
        eventId = id;
        details.preview("archive");
    }
    function selectSite(id) {
        if (!id || site === id)
            return;
        selectPoint("");
        clearHover()
        site = id;
        sceneModel.attach(workspace, id);
        workspace.watchAlerts(id);
        syncEvents();
    }
    function syncEvents() {
        feedState = workspace.alertFeedState(site);
        const next = workspace.alertFeed(site);
        if (JSON.stringify(next) !== JSON.stringify(activity))
            activity = next;
    }
    Component.onCompleted: selectSite(workspace.siteIds[0])
    Connections {
        target: page.workspace
        function onChanged() {
            if (!page.workspace.siteIds.includes(page.site))
                page.selectSite(page.workspace.siteIds[0]);
        }
        function onCommandObjectsChanged() {
            page.syncEvents();
        }
        function onAlertScopeInvalidated(scope) {
            if (scope === page.site) {
                page.selectPoint("");
                page.clearHover()
            }
        }
    }
    MapScene {
        id: sceneModel
        objectName: "mapScene"
        onChanged: if (page.point && !markers.some(m => m.point_id === page.point))
            page.selectPoint("")
    }
    Timer {
        id: previewDelay
        interval: 300
        onTriggered: if (page.visible && page.hoverPoint) hoverVideo.open(page.workspace, page.hoverPoint, true)
    }
    Loader {
        id: administration
        active: page.workspace.adminSites.includes(page.site)
        visible: false
        sourceComponent: MapAdministration {
            workspace: page.workspace
            scope: page.site
            scene: sceneModel
            selectedPoint: page.point
        }
    }
    Flow {
        Layout.fillWidth: true
        spacing: Tokens.space2
        KitChoice {
            visible: page.workspace.siteIds.length > 1
            label: qsTr("Site")
            symbol: "link-2"
            model: page.workspace.siteIds.map(s => ({
                        text: s,
                        value: s
                    }))
            currentIndex: model.findIndex(m => m.value === page.site)
            onActivated: page.selectSite(currentValue)
        }
        KitChoice {
            id: surfaces
            objectName: "mapSurfaces"
            label: qsTr("Region or floor")
            symbol: "layers"
            visible: model.length > 0
            model: sceneModel.surfaces.map(s => ({
                        text: [s.building, s.name].filter(Boolean).join(" · "),
                        value: s.key
                    }))
            currentIndex: model.findIndex(m => m.value === sceneModel.surface)
            displayText: currentIndex >= 0 ? currentText : label
            onActivated: {
                page.selectPoint("");
                page.clearHover()
                sceneModel.select(currentValue);
            }
        }
        KitChoice {
            id: cameras
            objectName: "mapPoints"
            label: qsTr("Camera")
            symbol: "cctv"
            visible: model.length > 0
            model: sceneModel.markers.map(m => ({
                        text: m.name,
                        value: m.point_id
                    }))
            currentIndex: model.findIndex(m => m.value === page.point)
            displayText: currentIndex >= 0 ? currentText : label
            onActivated: page.selectPoint(currentValue)
        }
        KitButton {
            objectName: "manageMaps"
            visible: administration.active
            symbol: "settings-2"
            text: qsTr("Manage maps")
            onClicked: administration.item.showFrom(this)
        }
    }
    GridLayout {
        Layout.fillWidth: true
        columns: page.wide ? 2 : 1
        columnSpacing: Tokens.space2
        rowSpacing: Tokens.space2
        MapSurface {
            id: board
            objectName: "mapSurface"
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.preferredHeight: Math.max(Tokens.scaled(260), Math.min(Tokens.scaled(640), (page.Window.window?.height || 700) * (page.wide ? 0.73 : 0.5)))
            scene: sceneModel
            point: page.point
            counts: page.counts
            onChoose: id => page.selectPoint(id)
            onCentered: (id, origin) => {
                const camera = page.workspace.points.lookup(id)
                if (!(camera.can_live ?? camera.can_preview)) return
                page.clearHover()
                page.monitorMarker(id, origin)
            }
            onMarkerHover: (id, position, entered) => page.hover(id, position, entered)
            Rectangle {
                z: 10
                width: Math.min(Tokens.scaled(192), board.width / 2)
                height: width * 9 / 16
                x: Math.max(0, page.hoverPosition.x + width + Tokens.space4 < board.width
                    ? page.hoverPosition.x + Tokens.space4 : page.hoverPosition.x - width - Tokens.space4)
                y: Math.max(0, Math.min(board.height - height, page.hoverPosition.y + Tokens.space3))
                visible: page.visible && hoverVideo.ready && !hoverVideo.stale
                color: Tokens.video
                border.color: Tokens.line
                border.width: Tokens.lineThin
                clip: true
                LivePreview {
                    id: hoverVideo
                    objectName: "mapHoverPreview"
                    anchors.fill: parent
                    preferMain: false
                    surface: GstGLQt6VideoItem {
                        parent: hoverVideo
                        anchors.fill: parent
                    }
                }
            }
        }
        MapEventPanel {
            id: details
            objectName: "mapPointPanel"
            visible: !!page.marker
            Layout.fillHeight: page.wide
            Layout.preferredWidth: page.wide ? Math.min(page.width * 0.36, Tokens.scaled(400)) : page.width
            Layout.fillWidth: !page.wide
            workspace: page.workspace
            site: page.site
            marker: page.marker || null
            viewing: page.visible && !!page.marker
            feedState: page.feedState
            eventId: page.eventId
            events: page.events
            onCloseRequested: {
                page.selectPoint("");
                cameras.forceActiveFocus(Qt.OtherFocusReason);
            }
            onSelectEvent: id => page.selectEvent(id)
            onMonitor: (point, event, site, live, interval, at) => page.monitor(point, event, site, live, interval, at)
        }
    }
}
