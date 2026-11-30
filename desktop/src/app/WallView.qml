pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import Bacuri.Vms.Client.Ui

Item {
    id: wall
    required property Workspace workspace
    required property WindowCommands registry
    required property var layout
    required property var replacements
    required property bool fullScreen
    signal openEditor(Item opener, var order)
    signal openWallWindow(string key, string screen)
    signal openCamera(string point)
    signal investigate()
    signal reviewRequested()
    function liveSurfaces() {
        const surfaces = []
        for (let i = 0; i < cells.count; ++i) {
            const video = cells.itemAt(i)?.video
            if (video?.ready && !video.stale && video.watchPoint) surfaces.push(video)
        }
        return surfaces
    }
    signal replaceCamera(int slot, string source, string target)
    readonly property string site: layout.site || workspace.points.lookupAt(layout.data?.points?.[0] || "", workspace.points.version).site_id || ""
    readonly property bool temporary: layout.temporary === true
    readonly property bool mayEdit: temporary || layout.data?.editable === true
    readonly property var cameras: layout.data?.points || []
    readonly property var displayedCameras: {
        const revision = workspace.points.version
        return cameras.map((id, index) => {
            const replacement = replacements[index]
            if (replacement?.source !== id) return id
            const target = workspace.points.lookupAt(replacement.target, revision)
            return target.site_id === site && (target.can_live ?? target.can_preview) ? replacement.target : id
        })
    }
    property alias expandedSlot: arrangement.expanded
    property string alertPoint
    property var rectangles: []
    readonly property var quickWindow: Window.window
    onQuickWindowChanged: if (arrangement) arrangement.measure(quickWindow)
    function diagnostics() {
        const results = []
        for (let i = 0; i < cells.count; ++i)
            results.push(cells.itemAt(i)?.diagnostics())
        return { render: arrangement.renderReport(), cells: results }
    }
    function collapse() {
        if (arrangement.expanded < 0) return false
        arrangement.expanded = -1
        return true
    }
    function syncLayout() {
        arrangement.configure(registry.layoutProfile(site), layout.id || "", cameras, temporary ? 4 : 0)
        updateAlerts()
    }
    function updateAlerts() {
        if (!arrangement.alarmSlot || !site) {
            alertPoint = ""
            return
        }
        workspace.watchAlerts(site)
        const events = workspace.alertFeed(site)
        const newest = events.find(row => (!row.work_state || row.work_state === "new" || row.work_state === "in_progress")
                                    && workspace.points.lookup(row.point_id).id)
        alertPoint = newest ? newest.point_id : ""
    }
    onLayoutChanged: if (arrangement) syncLayout()
    Component.onCompleted: {
        arrangement.measure(quickWindow)
        syncLayout()
    }

    WallLayout {
        id: arrangement
        onChanged: wall.rectangles = geometry(Qt.size(grid.width, grid.height), Tokens.space1)
    }
    MapScene {
        loadAssets: false
        id: topology
        readonly property string scope: wall.site
        onScopeChanged: attach(scope ? wall.workspace : null, scope)
    }
    Connections {
        target: wall.workspace
        function onCommandObjectsChanged() { wall.updateAlerts() }
        function onAlertScopeInvalidated(site) { if (site === wall.site) wall.alertPoint = "" }
    }
    Connections {
        target: wall.registry
        function onResultsChanged() {
            if (screenMenu.visible) screenMenu.screens = wall.registry.screens()
        }
    }

    RowLayout {
        id: toolbar
        anchors { top: parent.top; left: parent.left; right: parent.right }
        spacing: Tokens.space1
        KitButton {
            objectName: "wallEdit"
            symbol: "layers"
            text: qsTr("Layouts")
            onClicked: wall.openEditor(this, [])
        }
        KitButton {
            objectName: "wallAdaptive"
            symbol: "scan-line"
            text: qsTr("Fit cells to camera proportions")
            checked: arrangement.adaptive
            onClicked: arrangement.adaptive = !arrangement.adaptive
        }
        KitButton {
            objectName: "wallAlarmSlot"
            symbol: "bell-ring"
            text: qsTr("Alarm slot")
            checked: arrangement.alarmSlot
            enabled: !!wall.site && wall.cameras.length < 16
            onClicked: {
                arrangement.alarmSlot = !arrangement.alarmSlot
                wall.updateAlerts()
            }
        }
        KitButton {
            symbol: "archive"
            text: qsTr("Synchronized archive")
            enabled: wall.cameras.some(id => !!id)
            onClicked: wall.investigate()
        }
        KitButton {
            objectName: "wallMissedEvents"
            text: qsTranslate("MissedPanel", "Missed events")
            symbol: "clock-alert"
            enabled: wall.cameras.some(id => !!id)
            onClicked: wall.reviewRequested()
        }
        KitButton {
            objectName: "wallBreak"
            text: wall.workspace.viewing.paused ? qsTranslate("MissedPanel", "End break") : qsTranslate("MissedPanel", "Start break")
            symbol: wall.workspace.viewing.paused ? "play" : "pause"
            checked: wall.workspace.viewing.paused
            onClicked: wall.workspace.viewing.paused = !wall.workspace.viewing.paused
        }
        Item { Layout.fillWidth: true }
        KitButton {
            id: screens
            objectName: "wallScreens"
            symbol: "monitor"
            text: qsTr("Show layout on screen")
            onClicked: {
                screenMenu.screens = wall.registry.screens()
                screenMenu.open()
            }
            Menu {
                id: screenMenu
                property var screens: []
                Instantiator {
                    model: screenMenu.screens
                    delegate: Menu {
                        id: destination
                        required property var modelData
                        title: modelData.text
                        MenuItem {
                            text: qsTr("Move window")
                            enabled: destination.modelData.screenId !== wall.registry.currentScreen()
                            onTriggered: wall.registry.moveWall(destination.modelData.screenId)
                        }
                        MenuItem {
                            text: qsTr("Open in another window")
                            enabled: !wall.temporary
                            onTriggered: wall.openWallWindow("layout/" + wall.site + "/" + wall.layout.id, destination.modelData.screenId)
                        }
                    }
                    onObjectAdded: (index, object) => screenMenu.insertMenu(index, object)
                    onObjectRemoved: (index, object) => screenMenu.removeMenu(object)
                }
            }
        }
        KitButton {
            objectName: "wallFullScreen"
            symbol: wall.fullScreen ? "shrink" : "expand"
            text: wall.fullScreen ? qsTranslate("Shell", "Exit full screen") : qsTranslate("Shell", "Full screen")
            onClicked: wall.registry.invoke("expand")
        }
    }
    FocusScope {
        id: grid
        objectName: "wallGrid"
        anchors { top: toolbar.bottom; left: parent.left; right: parent.right; bottom: parent.bottom; topMargin: Tokens.space1 }
        property string commandScope: "video"
        onWidthChanged: wall.rectangles = arrangement.geometry(Qt.size(width, height), Tokens.space1)
        onHeightChanged: wall.rectangles = arrangement.geometry(Qt.size(width, height), Tokens.space1)

        Repeater {
            id: cells
            model: arrangement.count
            delegate: Rectangle {
                id: cell
                required property int index
                readonly property var bounds: wall.rectangles[index]
                readonly property bool alarm: arrangement.alarmSlot && index === arrangement.count - 1
                readonly property string pointId: alarm ? wall.alertPoint : wall.displayedCameras[index] || ""
                readonly property var point: wall.workspace.points.lookupAt(pointId, wall.workspace.points.version)
                property alias video: tile
                function diagnostics() { return tile.videoReport() }
                x: bounds?.x || 0
                y: bounds?.y || 0
                width: bounds?.width || 0
                height: bounds?.height || 0
                color: Tokens.video
                clip: true
                border.width: Tokens.lineThin
                border.color: alarm ? Tokens.warning : Tokens.line

                WallPreview {
                    id: tile
                    objectName: "layoutVideo-" + cell.index
                    readonly property string watchPoint: camera
                    anchors.fill: parent
                    anchors.bottomMargin: strip.height
                    opacity: stale ? 0.55 : 1
                    readonly property string quality: arrangement.expanded === cell.index ? "main" : "secondary"
                    readonly property string camera: wall.workspace.state === Workspace.Ready && (cell.point.can_live ?? cell.point.can_preview) ? cell.pointId : ""
                    readonly property string accessRevision: cell.point.access_revision || ""
                    function sync() { open(wall.workspace, camera, quality) }
                    onCameraChanged: Qt.callLater(sync)
                    onQualityChanged: Qt.callLater(sync)
                    onAccessRevisionChanged: Qt.callLater(sync)
                    onChanged: if (ready && !cell.alarm) arrangement.observeSize(camera, frameSize)
                    Component.onCompleted: Qt.callLater(sync)
                }
                KitLabel {
                    anchors.centerIn: tile
                    width: Math.max(0, parent.width - 2 * Tokens.space2)
                    horizontalAlignment: Text.AlignHCenter
                    color: Tokens.textOnVideo
                    visible: !tile.ready || tile.stale
                    text: tile.stale ? qsTranslate("Shell", "No connection · %1 s").arg(tile.secondsSinceFrame)
                        : cell.alarm && !cell.pointId ? qsTr("Alarm slot")
                        : cell.pointId ? (tile.camera ? qsTr("Connecting…") : qsTr("Camera unavailable"))
                        : cell.index < wall.cameras.length ? qsTr("Camera unavailable") : ""
                }
                MouseArea {
                    anchors { top: parent.top; left: parent.left; right: parent.right; bottom: controls.top }
                    enabled: !!cell.point.id
                    cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                    onClicked: {
                        caption.forceActiveFocus(Qt.MouseFocusReason)
                        arrangement.expanded = arrangement.expanded === cell.index ? -1 : cell.index
                    }
                }
                DropArea {
                    anchors.fill: parent
                    keys: ["bacuri-layout-camera"]
                    onDropped: drop => {
                        const source = drop.source?.slot ?? -1
                        if (!wall.mayEdit || cell.alarm || source < 0 || source === cell.index || cell.index >= wall.cameras.length)
                            return
                        const order = wall.cameras.slice()
                        order.splice(cell.index, 0, order.splice(source, 1)[0])
                        drop.acceptProposedAction()
                        wall.openEditor(caption, order)
                    }
                }
                FrameNeighbors {
                    id: cellEdges
                    anchors.fill: parent
                    anchors.bottomMargin: strip.height
                    topology: topology
                    workspace: wall.workspace
                    camera: cell.pointId
                    archive: false
                    focusTarget: caption
                    bottomInset: controls.height
                    visible: !cell.alarm && !wall.registry.modal
                    onSwitchCamera: target => wall.replaceCamera(cell.index, wall.cameras[cell.index], target)
                }
                Loader {
                    id: strip
                    anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
                    active: arrangement.expanded === cell.index && !cell.alarm
                    height: item?.visible ? item.implicitHeight : 0
                    sourceComponent: NeighborStrip {
                        objectName: "wallNeighborStrip"
                        navigation: cellEdges
                    }
                }
                RowLayout {
                    id: controls
                    anchors { left: parent.left; right: parent.right; bottom: parent.bottom; margins: Tokens.space1 }
                    anchors.bottomMargin: Tokens.space1 + strip.height
                    visible: !!cell.point.id
                    spacing: Tokens.space1
                    ToolButton {
                        id: caption
                        objectName: "wallCell-" + cell.index
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        text: cell.point.name || ""
                        padding: Tokens.space1
                        focusPolicy: Qt.StrongFocus
                        Accessible.name: text
                        Accessible.description: arrangement.expanded === cell.index ? qsTr("Collapse camera") : qsTr("Expand camera")
                        ToolTip.visible: hovered || visualFocus
                        ToolTip.delay: 600
                        ToolTip.text: text + " · " + Accessible.description
                        Keys.forwardTo: [cellEdges]
                        contentItem: Text {
                            text: caption.text
                            textFormat: Text.PlainText
                            font.pixelSize: Tokens.scaled(Tokens.textControl)
                            color: Tokens.textOnVideo
                            elide: Text.ElideRight
                        }
                        background: Rectangle {
                            color: Tokens.overlay
                            border.color: caption.visualFocus ? Tokens.focus : "transparent"
                        }
                        onClicked: arrangement.expanded = arrangement.expanded === cell.index ? -1 : cell.index
                        DragHandler {
                            id: drag
                            enabled: wall.mayEdit && !cell.alarm
                            target: dragImage
                            onActiveChanged: {
                                if (active) {
                                    dragImage.x = 0
                                    dragImage.y = 0
                                    dragImage.Drag.active = true
                                } else {
                                    dragImage.Drag.drop()
                                    dragImage.Drag.active = false
                                }
                            }
                        }
                        Item {
                            id: dragImage
                            property int slot: cell.index
                            Drag.hotSpot.x: drag.centroid.pressPosition.x
                            Drag.hotSpot.y: drag.centroid.pressPosition.y
                            Drag.keys: ["bacuri-layout-camera"]
                            Drag.source: dragImage
                        }
                    }
                    KitButton {
                        visible: arrangement.expanded === cell.index
                        text: qsTr("Open camera")
                        symbol: "cctv"
                        onClicked: wall.openCamera(cell.pointId)
                    }
                }
            }
        }
    }
}
