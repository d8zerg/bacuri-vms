pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Controls.impl
import QtQuick.Layouts
import Bacuri.Vms.Client.Ui
import Bacuri.Vms.Client.Settings
import org.freedesktop.gstreamer.Qt6GLVideoItem

ApplicationWindow {
    id: win
    required property Workspace workspace
    readonly property alias navigation: nav
    readonly property OverviewContent overviewContent: overviewPage.item as OverviewContent
    readonly property bool working: nav.page === Navigation.Point || nav.page === Navigation.Layout
    property var investigationPoints: []
    property string investigationTime
    property var investigationInterval: ({})
    property var wallNeighbors: ({})
    property var neighborTime: null
    function openInvestigation() {
        investigationInterval = ({})
        investigationPoints = nav.page === Navigation.Layout ? (wallView.item?.displayedCameras || []).filter(id => !!id)
            : nav.page === Navigation.Point ? [nav.pointId] : []
        investigationTime = playerView.archive && playerView.stamp ? playerView.stamp.toISOString() : ""
        nav.push(Navigation.Investigation, "", currentFocusTarget())
        backButton.forceActiveFocus()
    }
    function openCaseRecording(point, interval, at) {
        if (nav.page === Navigation.Investigation && investigation.item) {
            investigation.item.openMaterial(point, interval, at)
            return
        }
        investigationPoints = [point]
        investigationInterval = interval
        investigationTime = at
        nav.push(Navigation.Investigation, "", currentFocusTarget())
    }
    readonly property bool wide: width >= Tokens.scaled(800)
    property int cameraPanePreference: -1
    property bool cameraOverlay: false
    readonly property bool cameraPaneOpen: working && !commands.playerFullScreen && (wide ? cameraPanePreference !== 0 : cameraOverlay)
    function toggleCameras() {
        if (wide) cameraPanePreference = cameraPaneOpen ? 0 : 1
        else {
            if (!cameraOverlay && panel.sideTool && panel.visible) panel.close()
            cameraOverlay = !cameraOverlay
        }
    }
    property Component overviewTools
    property string overviewTitle: connected ? qsTr("Observation points") : qsTr("Site sign-in")
    readonly property Flickable viewport: scroll.contentItem as Flickable
    signal newWindow
    signal newWallWindow(string key, string screen)
    signal offlineExport(url bundle)
    function presentWall(key) {
        if (wallNeighbors[key]) {
            const next = Object.assign({}, wallNeighbors)
            delete next[key]
            wallNeighbors = next
        }
        nav.push(Navigation.Layout, key, currentFocusTarget())
        backButton.forceActiveFocus()
    }
    signal connectServer(string address, bool newWindow)
    function requestHelp(article: string, cause: string) {
        const picker = nav.page === Navigation.Settings ? settingsServers.item as ServerPicker : overviewContent?.servers
        const address = connected || cause.length ? workspace.address : picker?.address || ""
        if (!connected && !ServerDirectory.validAddress(address) && picker) {
            picker.requestAddress()
            return
        }
        if (picker) picker.enteringHelpAddress = false
        helpNotice.article = article
        helpNotice.cause = cause
        helpPortal.open(workspace, address, Preferences.language, Preferences.theme, article, cause)
    }
    HelpPortal {
        id: helpPortal
        onFailed: message => helpNotice.show(message, true)
    }
    HelpNotice {
        id: helpNotice
        parent: Overlay.overlay
        onRequested: win.requestHelp(article, cause)
    }
    PointFilterModel {
        id: pointProxy
        sourceModel: win.workspace.points
    }
    readonly property AppearancePage appearance: settingsPage.item as AppearancePage
    readonly property VideoPlayerView viewer: playerView
    readonly property Item mediaHost: viewer ? viewer.surface : null
    property LivePreview displayedStream
    readonly property LivePreview previewStream: displayedStream === firstStream ? secondStream : firstStream
    Item { id: parking; visible: false }
    component StreamSlot: LivePreview {
        id: slot
        parent: win.displayedStream === slot && win.mediaHost ? win.mediaHost
              : win.previewStream === slot && panel.visible && panel.searching ? panel.previewHost : parking
        anchors.fill: parent
        visible: !!point && parent !== parking
        opacity: stale ? 0.55 : 1
        surface: GstGLQt6VideoItem {
            id: primaryLive
            parent: slot
            width: Math.max(1, slot.width)
            height: Math.max(1, slot.height)
            visible: slot.presentedSurface === primaryLive
        }
        standbySurface: GstGLQt6VideoItem {
            id: standbyLive
            parent: slot
            width: Math.max(1, slot.width)
            height: Math.max(1, slot.height)
            visible: slot.presentedSurface === standbyLive
        }
        onChanged: {
            if (win.displayedStream === slot && slot.ready && !slot.stale && win.liveRequested
                    && archivePlayer.playbackState !== ArchivePlayer.Closed)
                archivePlayer.close()
        }
    }
    StreamSlot { id: firstStream }
    StreamSlot { id: secondStream }
    property bool liveRequested: false
    ArchivePlayer {
        id: archivePlayer
        objectName: "archivePlayer"
        parent: playbackState !== ArchivePlayer.Closed && win.mediaHost ? win.mediaHost : parking
        anchors.fill: parent
        z: 1
        surface: GstGLQt6VideoItem {
            id: primaryArchive
            parent: archivePlayer
            width: Math.max(1, parent.width)
            height: Math.max(1, parent.height)
            visible: archivePlayer.hasPicture && archivePlayer.presentedSurface === primaryArchive
        }
        standbySurface: GstGLQt6VideoItem {
            id: standbyArchive
            parent: archivePlayer
            width: Math.max(1, archivePlayer.width)
            height: Math.max(1, archivePlayer.height)
            visible: archivePlayer.hasPicture && archivePlayer.presentedSurface === standbyArchive
        }
        onChanged: {
            if (win.recoveryScale && hasPicture && playerView.archiveScale.initialStart > 0) {
                const saved = win.recoveryScale
                win.recoveryScale = null
                if (saved.start > 0 && saved.span > 0)
                    playerView.archiveScale.zoom(0, saved.span, saved.start)
            }
            if (!win.liveRequested && (hasPicture || playbackState === ArchivePlayer.Unavailable))
                win.closeDisplayedStream()
        }
    }
    property string alertOrigin
    function enterTask(site, id) {
        if (!Preferences.taskMode || !workspace.supportsCapability(site, "alert_tasks")) return
        if (!alertOrigin) {
            const state = JSON.parse(workstationState())
            delete state.monitor
            delete state.card
            state.navigation[state.navigation.length - 1].focus = {role:"control", id:nav.page === Navigation.Alerts ? "alert-" + id : "cameraInput"}
            alertOrigin = JSON.stringify(state)
        }
        task.begin(site, id, alertOrigin)
    }
    AlertTask {
        id: task
        workspace: win.workspace
        onRestore: state => {
            if (state && win.workspace.state === Workspace.Ready) {
                win.restoreWorkstation(state)
                win.leftWall = false
                resumeReview.stop()
            }
        }
    }
    AlertWork {
        id: monitorWork
        onInvalidated: monitorCard.close()
        onArchiveReady: (point, interval, at) => {
            monitorCard.close()
            win.liveRequested = false
            archivePlayer.openAt(win.workspace, point, interval, at)
        }
        onArchiveStatus: (state, reason) => monitorCard.notice = [AlertLabels.archive(state),AlertLabels.archive(reason)].filter(Boolean).join(" · ")
    }
    AdminDrawer {
        id: monitorCard; title: qsTr("Alert"); workspace: win.workspace; preferredWidth: 480
        property string notice
        onClosed: { notice = ""; monitorWork.dismiss() }
        body: Component {
            AlertCard {
                onTaskRequested: id => { monitorCard.close(); win.enterTask(site, id) }
                controller: monitorWork; workspace: win.workspace
                site: win.selected.site_id || ""; archiveNotice: monitorCard.notice
                onExportRequested: (point, interval, alert) => { monitorCard.close(); win.exportEpisode(point, interval, alert) }
                onJournalRequested: {
                    const id = monitorWork.alert
                    monitorCard.close()
                    win.openAlerts(site, "")
                    alertPage.item?.openJournal(id)
                }
            }
        }
    }
    AdminDrawer {
        id: ruleDrawer
        guardChanges: !!loadedBody?.dirty
        title: [qsTranslate("VideoRuleForm", "Video rule"), win.selected.name].filter(Boolean).join(" · ")
        workspace: win.workspace
        preferredWidth: 540
        property string point
        property string accessRevision
        property real at: 0
        readonly property bool permitted: nav.page === Navigation.Point && point === win.selected.id
            && accessRevision === String(win.selected.access_revision || "") && win.workspace.adminSites.includes(win.selected.site_id)
        onPermittedChanged: if (!permitted && visible) close()
        body: Component {
            VideoRuleForm {
                visible: ruleDrawer.permitted
                workspace: win.workspace
                point: ruleDrawer.point
                surface: playerView.surface
                frameSize: !ruleDrawer.permitted ? Qt.size(0,0)
                    : playerView.archive && archivePlayer.point === point && archivePlayer.hasPicture ? archivePlayer.frameSize
                    : win.liveRequested && win.displayedStream?.point === point && win.displayedStream.ready && !win.displayedStream.stale
                        ? win.displayedStream.frameSize : Qt.size(0,0)
                presets: (commands.cameraControls.actions || []).filter(action => action.command === "preset_goto" && !!action.target)
                frameLabel: !frameSize.width ? "" : playerView.archive && playerView.stamp ?
                    qsTr("Archive") + " · " + playerView.stamp.toISOString().replace("T", " ").replace("Z", " UTC") : qsTr("Live")
                referenceTime: ruleDrawer.at
                onOpenHit: at => {
                    win.liveRequested = false
                    archivePlayer.openEventTime(win.workspace, point, at)
                    tab = 0
                }
            }
        }
    }
    function showRecordings() {
        if (!wide) cameraOverlay = false
        if (panel.visible && panel.mode === "intervals") {
            panel.close()
            return
        }
        const latest = Date.parse(selected.last_recorded_at || commands.now())
        const at = commands.archiveTime || (playerView.stamp ? playerView.stamp.toISOString()
                        : new Date(latest - 60000).toISOString())
        commands.pointAction("archive", nav.pointId, at)
    }
    function closeDisplayedStream() {
        if (displayedStream) {
            displayedStream.close();
            displayedStream = null;
        }
    }
    function exportEpisode(point, interval, alert) {
        const camera = workspace.points.lookup(point)
        if (camera.can_export)
            panel.show("export", Object.assign({}, camera, {at: interval.start, end: interval.end, alert: alert}))
    }
    CommandPanel {
        id: panel
        objectName: "commandPanel"
        registry: commands
        headerOffset: win.header.visible ? win.header.height : 0
        allowDocking: !commands.playerFullScreen
        transportHeight: nav.page === Navigation.Point ? playerView.transportHeight : 0
        workspace: win.workspace
        showPreview: !!win.previewStream.point
        onHelpRequested: article => win.requestHelp(article, "")
        onOfflineRequested: bundle => win.offlineExport(bundle)
        onPlayRecording: (id, interval) => {
            panel.close()
            win.openPoint(id, false)
            archivePlayer.open(win.workspace, id, interval)
            win.viewer?.surface.forceActiveFocus(Qt.OtherFocusReason)
        }
        onInspectPoint: id => win.previewStream.open(win.workspace, id, true)
        onClosed: Qt.callLater(() => { if (!panel.visible) win.previewStream.close(); })
    }
    property bool leftWall: false
    readonly property bool monitoringWall: workspace.state === Workspace.Ready && !!wallView.item
        && nav.page === Navigation.Layout && active && visibility !== Window.Minimized && !workspace.viewing.paused
    function syncMissedLayout() {
        if (!wallView.item || nav.page !== Navigation.Layout || workspace.state !== Workspace.Ready) return
        const wall = wallView.item
        if (missed.layout(wall.temporary ? "temporary" : wall.site + "/" + wall.layout.id, wall.displayedCameras)) {
            leftWall = true
            if (monitoringWall) resumeReview.restart()
        }
    }
    onMonitoringWallChanged: {
        workspace.viewing.sample(win, [])
        if (!monitoringWall && missed.available) leftWall = true
        if (monitoringWall && leftWall) resumeReview.restart()
    }
    Timer {
        id: resumeReview
        interval: 200
        onTriggered: {
            if (!win.monitoringWall || !win.leftWall || missedPanel.visible || commands.modal) return
            win.syncMissedLayout()
            win.leftWall = false
            missed.search(true)
        }
    }
    Connections {
        target: win.workspace
        function onPointsChanged() { missed.accessChanged(); win.syncMissedLayout() }
        function onLeavingReady() { win.alertOrigin = ""; missed.clear(); missedPanel.close(); win.leftWall = false }
    }
    Timer {
        interval: 250
        repeat: true
        running: win.workspace.state === Workspace.Ready
        onTriggered: {
            let surfaces = []
            if (nav.page === Navigation.Layout && wallView.item)
                surfaces = wallView.item.liveSurfaces()
            else if (nav.page === Navigation.Point && win.liveRequested && win.displayedStream?.ready
                     && !win.displayedStream.stale && !archivePlayer.hasPicture)
                surfaces = [playerView.surface]
            const obstructions = []
            if (surfaces.length) {
                for (const item of win.Overlay.overlay.children)
                    if (item.visible && item instanceof Control) obstructions.push(item)
                for (const popup of [task, missedPanel, shiftPanel, caseEditor, monitorCard, wallEditor, windowMenu, panel]) {
                    const visual = popup.visible && popup.contentItem?.parent
                    if (visual && !obstructions.includes(visual)) obstructions.push(visual)
                }
                if (radial.visible) obstructions.push(radial)
                if (win.cameraOverlay && side.visible) obstructions.push(side)
            }
            win.workspace.viewing.sample(win, surfaces, obstructions)
        }
    }
    MissedSummary {
        id: missed
        objectName: "missedSummary"
        workspace: win.workspace
        onChanged: if (!available) missedPanel.close()
        onPresent: if (win.monitoringWall && !commands.modal) missedPanel.open()
    }
    MissedPanel {
        id: missedPanel
        workspace: win.workspace
        summary: missed
        onRecordingRequested: (point, at) => {
            if (!win.workspace.points.lookup(point).id) return
            win.openPoint(point, false)
            archivePlayer.openEventTime(win.workspace, point, at)
        }
    }
    function checkHandover() { shiftPanel.check() }
    ShiftPanel {
        id: shiftPanel
        workspace: win.workspace
        onAlertRequested: (site, id) => win.openAlerts(site, id)
    }
    CaseEditor {
        id: caseEditor
        objectName: "caseEditor"
        workspace: win.workspace
        onRecordingRequested: (point, interval, at) => win.openCaseRecording(point, interval, at)
        onReleaseQueued: panel.show("exports", {})
    }
    WallEditorPanel {
        id: wallEditor
        workspace: win.workspace
        onViewLayout: key => win.presentWall(key)
        onDeleted: key => {
            if (nav.page === Navigation.Layout && key === "layout/" + commands.layout.site + "/" + commands.layout.id)
                nav.back()
        }
    }
    CameraMenu { id: radial; parent: win.contentItem; objectName: "cameraMenu"; registry: commands }
    WindowCommands {
        id: commands
        objectName: "commandRegistry"
        modal: caseEditor.visible || !!mapPage.item?.editing || task.visible || missedPanel.visible || shiftPanel.visible || monitorCard.visible || ruleDrawer.visible || helpNotice.visible || panel.visible || windowMenu.visible || radial.visible || !!win.appearance?.capturing || !!administrationPage.item?.editing || !!fleetPage.item?.editing || !!alertPage.item?.editing || wallEditor.visible
        frame: win.viewer ? win.viewer.frame : null
        onPointChosen: (id, live) => {
            if (live || nav.page !== Navigation.Point || nav.pointId !== id)
                win.openPoint(id, live)
        }
        onAlertChosen: (site,id) => { panel.close(); win.openAlerts(site,id) }
        onSubmitted: panel.close()
        onLayoutApplied: key => {
            panel.close();
            win.presentWall(key)
        }
        onTool: (kind, data) => {
            if (radial.visible || radial.tracking) radial.hideMenu();
            if (kind === "case") {
                panel.close()
                caseEditor.show(data.site, data.id, [], {}, "")
            } else {
                panel.show(kind, data)
            }
        }
        onResultsChanged: if (panel.visible && panel.searching) panel.refresh(true)
        onActionError: (message, article, cause) => {
            helpPortal.cancel()
            helpNotice.article = article
            helpNotice.cause = cause
            helpNotice.show(message, false)
        }
        onFeedback: message => {
            if (panel.visible && panel.mode === "exports" && win.workspace.exports.rows.some(job =>
                    message === job.error || (job.state === "complete" && message === qsTranslate("Shell", "Saved to %1").arg(job.path))))
                return;
            if (panel.visible) panel.notify(message);
            else { toast.text = message; toast.open(); scroll.announceStatus(message); }
        }
        onArchiveLoaded: (id, at, intervals) => {
            if (nav.pointId === id && intervals.length) {
                playerView.searchStart = Date.parse(intervals[0].interval.start)
                playerView.searchEnd = Date.parse(intervals[intervals.length-1].interval.end)
            }
            if (panel.visible && panel.mode === "intervals" && panel.data.id === id && panel.data.at === at) {
                if (panel.data.seek) {
                    const ms = Number(panel.data.seek)
                    const row = intervals.find(r => r.state === "recorded" && Date.parse(r.interval.start) <= ms && ms < Date.parse(r.interval.end))
                    if (row) {
                        panel.playRecording(id, row.interval)
                        archivePlayer.seek(ms)
                        return
                    }
                }
                panel.intervals = intervals;
                if (intervals.length)
                    scroll.announceStatus(qsTr("Archive intervals: %1").arg(intervals.length))
                else panel.notify(qsTr("No recording at this time."));
            }
        }
        Component.onCompleted: attach(win, nav, win.workspace)
        onPlayerFullScreenChanged: {
            if (playerFullScreen) {
                if (panel.visible) panel.close()
                playerView.surface.forceActiveFocus(Qt.OtherFocusReason)
            }
        }
        onTriggered: id => {
            switch (id) {
            case "map": nav.push(Navigation.Map, "", currentFocusTarget()); viewport.contentY = 0; backButton.forceActiveFocus(Qt.TabFocusReason); break
            case "alerts": win.openAlerts("", ""); break;
            case "administration":
                win.openAdministration()
                break;
            case "camera-setup":
                win.openCameraSetup()
                break;
            case "help":
                win.requestHelp(!win.connected ? "sign-in" : nav.page === Navigation.Fleet ? "connect-camera" : nav.page === Navigation.Point ?
                                    (playerView.archive ? "archive-playback" : "start-monitoring") : "", "")
                break;
            case "bindings":
                win.settings();
                Qt.callLater(() => win.appearance?.openShortcuts());
                break;
            case "context":
                radial.begin(Qt.point(radial.width / 2, radial.height / 2), win.activeFocusItem);
                radial.finish(0, 0);
                break;
            case "new":
                win.newWindow();
                break;
            case "close":
                win.close();
                break;
            case "back":
                win.back();
                break;
            case "settings":
                if (nav.page === Navigation.Settings)
                    win.back();
                else
                    win.settings();
                break;
            case "find":
                if (commands.playerFullScreen) commands.leavePlayerFullScreen()
                if (win.working && !win.cameraPaneOpen) win.toggleCameras()
                cameraList.filterPanel.focusSearch();
                break;
            }
        }
    }
    KitPanel {
        parent: Overlay.overlay
        anchors.centerIn: parent
        visible: commands.hints
        width: Math.min(parent.width - 2 * Tokens.space3, Tokens.scaled(500))
        height: Math.min(parent.height - 2 * Tokens.space3, implicitHeight)
        z: 2
        contentItem: ScrollView {
            clip: true
            contentWidth: availableWidth
            implicitHeight: hintsColumn.implicitHeight
            ColumnLayout {
                id: hintsColumn
                width: parent.width
                KitLabel { text: qsTr("Keyboard shortcuts"); font.bold: true }
                Repeater {
                    model: commands.hints ? commands.commandIds.filter(id => commands.entries[id].available && commands.entries[id].bindings.length) : []
                    RowLayout {
                        required property string modelData
                        Layout.fillWidth: true
                        KitLabel { Layout.fillWidth: true; text: commands.entries[parent.modelData].name }
                        KitLabel { text: commands.entries[parent.modelData].bindings.join(" · ") }
                    }
                }
            }
        }
    }
    ToolTip { id: toast; parent: Overlay.overlay; timeout: 4500; x: (parent.width - width) / 2; y: parent.height - height - Tokens.space3; width: Math.min(implicitWidth, parent.width - 2 * Tokens.space3) }
    onActiveFocusItemChanged: {
        const target = activeFocusItem;
        if (!target || !viewport)
            return;
        const focus = focusedControl()
        if (focus) {
            lastFocusPage = nav.page
            lastWindowFocus = focus
        }
    }
    readonly property int stationState: workspace.state
    readonly property bool connected: workspace.signedIn
    readonly property var selected: workspace.points.lookupAt(nav.pointId, workspace.points.version)
    readonly property bool overview: nav.page === Navigation.Overview
    readonly property string section: nav.page === Navigation.Investigation ? qsTr("Synchronized archive") : nav.page === Navigation.Map ? qsTr("Map") : nav.page === Navigation.Alerts ? qsTr("Alerts") : nav.page === Navigation.Administration ? qsTr("Site administration") : nav.page === Navigation.Fleet ? qsTr("Camera setup") : nav.page === Navigation.Settings ? qsTr("Settings") : nav.page === Navigation.Point ? (selected.name || qsTr("Observation point")) : nav.page === Navigation.Layout ? commands.layout.name || qsTr("Layout") : overviewTitle

    width: 1000
    height: 720
    minimumWidth: 420
    minimumHeight: 350
    visible: true
    title: section + (connected && workspace.serverLabel ? " | " + workspace.serverLabel : "") + " | Bacuri VMS"
    color: Tokens.canvas

    Navigation {
        id: nav
        onChanged: {
            if (page !== Navigation.Point && monitorCard.visible) monitorCard.close()
            playerView.stopAudio()
            playerView.searchStart = 0
            playerView.searchEnd = 0
            helpPortal.cancel()
            helpNotice.close()
            win.cameraOverlay = false
            if (panel.sideTool && panel.visible) panel.close()
            if (win.displayedStream && (!containsPoint || pointId !== win.displayedStream.point
                                       || page === Navigation.Layout || page === Navigation.Investigation))
                win.closeDisplayedStream()
            if (!containsPoint || pointId !== archivePlayer.point || page === Navigation.Layout || page === Navigation.Investigation)
                archivePlayer.close()
        }
    }
    function back() {
        if (commands.playerFullScreen) { commands.leavePlayerFullScreen(); return }
        if (nav.page === Navigation.Layout && wallView.item?.collapse()) return
        if (working && !wide && cameraOverlay) { cameraOverlay = false; cameraToggle.forceActiveFocus(); return }
        if (overview)
            return;
        nav.back();
        restoreFocus();
    }
    function restoreFocus() {
        const focus = nav.focusTarget;
        if (overview && focus.role === "point" && overviewContent) {
            const list = overviewContent.list;
            list.currentIndex = pointProxy.rowFor(focus.id);
            if (list.currentIndex >= 0)
                list.positionViewAtIndex(list.currentIndex, ListView.Contain);
            list.forceActiveFocus(Qt.BacktabFocusReason);
        } else {
            const target = focus.id ? nav.findTarget(win.contentItem, focus.id) : null;
            (target && target.visible ? target : windowActions).forceActiveFocus(Qt.BacktabFocusReason);
        }
    }
    property int lastFocusPage: -1
    property var lastWindowFocus: null
    function focusedControl():var {
        const list = overviewContent?.list
        if (overview && list && activeFocusItem === list && list.currentIndex >= 0)
            return {id: pointProxy.idAt(list.currentIndex), role: "point"}
        for (let item = activeFocusItem; item && item !== contentItem; item = item.parent)
            if (item.objectName && !item.objectName.startsWith("qt_")) return {id: item.objectName, role: "control"}
        return null
    }
    function currentFocusTarget():var {
        return focusedControl() || (lastFocusPage === nav.page ? lastWindowFocus : null)
            || {id: overview ? "windowMenu" : "back", role: "control"}
    }
    function saveNavigation():var { return nav.save(currentFocusTarget()) }
    property var recoveryScale: null
    function workstationState(): string {
        const card = alertPage.item?.recoveryCard() || {}
        const intents = saveNavigation().map(entry => {
            if (entry.page !== "alerts") return entry
            return Object.assign({}, entry, {id: alertPage.item?.site || entry.id.split("/")[0]})
        })
        const state = {navigation: intents, card: card, fullScreen: commands.playerFullScreen}
        if (nav.page === Navigation.Point) {
            state.live = liveRequested
            if (playerView.stamp && playerView.archive) {
                state.at = playerView.stamp.toISOString()
                const scale = playerView.archiveScale
                state.scale = {start: scale.startMs, span: scale.spanMs}
            } else if (!liveRequested && neighborTime) {
                state.at = neighborTime.toISOString()
                state.scale = recoveryScale
            }
            if (monitorCard.visible && monitorWork.card.point_id)
                state.monitor = {id: monitorWork.alert, point: monitorWork.card.point_id}
        }
        if (nav.page === Navigation.Layout && wallView.item) {
            state.expanded = wallView.item.expandedSlot
            state.expandedCamera = wallView.item.displayedCameras[state.expanded] || ""
            state.replacements = wallView.item.replacements
            if (commands.layout.temporary) state.temporary = wallView.item.cameras
        }
        if (investigation.item) {
            state.cameras = investigation.item.cameras.length ? investigation.item.cameras : investigation.item.selected
            state.interval = investigation.item.query.interval || {}
            if (investigation.item.archivePosition > 0) state.position = new Date(investigation.item.archivePosition).toISOString()
        }
        if (caseEditor.caseId) state.caseFile = {site: caseEditor.caseSite, id: caseEditor.caseId}
        return JSON.stringify(state)
    }
    function restoreWorkstation(encoded: string) {
        const state = JSON.parse(encoded)
        const points = workspace.points
        const available = id => !!points.lookup(id).id
        const layouts = workspace.monitorLayouts
        const temporary = (state.temporary || []).filter(available)
        const valid = state.navigation.filter(entry => {
            if (entry.page === "point") return available(entry.id)
            if (entry.page === "layout")
                return entry.id === "temporary" ? temporary.length > 0 : layouts.some(row => row.key === entry.id)
            if (entry.page === "alerts") return workspace.alertSites.includes(entry.id)
            if (["fleet","administration"].includes(entry.page)) return workspace.adminSites.length > 0
            return true
        }).map(entry => entry.focus?.role === "point" && !available(entry.focus.id)
                      ? Object.assign({}, entry, {focus: {id:"windowMenu", role:"control"}}) : entry)
        investigationPoints = (state.cameras || []).filter(available)
        investigationInterval = state.interval || {}
        investigationTime = state.position || ""
        if (temporary.length && valid.some(entry => entry.page === "layout" && entry.id === "temporary"))
            commands.temporaryLayout(temporary.map(id => "point/" + id), Number(commands.screens().find(row => row.screenId === commands.currentScreen())?.value || 1))
        if (!nav.restore(valid)) return
        const top = state.navigation[state.navigation.length - 1]
        const sameView = valid[valid.length - 1].page === top.page && valid[valid.length - 1].id === top.id
        if (nav.page === Navigation.Point) {
            openPoint(nav.pointId, (!sameView || !!state.live) && !!(selected.can_live ?? selected.can_preview))
            if (sameView && state.at && !state.live) {
                neighborTime = new Date(state.at)
                recoveryScale = state.scale
                archivePlayer.openAtTime(workspace, nav.pointId, neighborTime)
            }
            if (state.monitor?.point === nav.pointId) {
                monitorWork.attach(workspace, selected.site_id)
                monitorWork.select(state.monitor.id)
                monitorCard.open()
            }
        } else if (sameView && nav.page === Navigation.Layout && wallView.item) {
            const key = valid[valid.length - 1].id
            const replacements = {}
            for (const [index, link] of Object.entries(state.replacements || {}))
                if (available(link.source) && available(link.target)) replacements[index] = link
            wallNeighbors = Object.assign({}, wallNeighbors, {[key]: replacements})
            wallView.item.expandedSlot = state.expandedCamera && wallView.item.displayedCameras[state.expanded] === state.expandedCamera
                                      ? state.expanded : -1
        }
        if (state.card?.id && points.lookup(state.card.point).site_id === state.card.site && alertPage.item)
            alertPage.item.restoreCard(state.card.id, nav.page !== Navigation.Alerts, nav.focusTarget.id || "")
        if (state.caseFile && workspace.siteIds.includes(state.caseFile.site))
            caseEditor.show(state.caseFile.site, state.caseFile.id, [], {}, "")
        const fullScreen = sameView && state.fullScreen && working
        if (fullScreen && !commands.playerFullScreen) commands.invoke("expand")
        else if (!fullScreen && commands.playerFullScreen) commands.leavePlayerFullScreen()
        if (!state.card?.id || nav.page !== Navigation.Alerts) Qt.callLater(restoreFocus)
    }
    function openAlerts(site, id) {
        if (!workspace.alertSites.length) return
        const target = site || workspace.alertSites[0]
        if (!workspace.alertSites.includes(target)) return
        if (nav.page === Navigation.Alerts && alertPage.item) {
            if (id) alertPage.item.openTarget(target,id)
            return
        }
        alertOrigin = workstationState()
        nav.push(Navigation.Alerts, target + (id ? "/" + id : ""), currentFocusTarget())
        viewport.contentY = 0
        if (!id) backButton.forceActiveFocus(Qt.TabFocusReason)
    }
    function openAdministration() {
        if (!workspace.adminSites.length) return
        nav.push(Navigation.Administration, "", currentFocusTarget())
        backButton.forceActiveFocus(Qt.TabFocusReason)
        viewport.contentY = 0
    }
    function openCameraSetup() {
        if (!workspace.adminSites.length) return
        nav.push(Navigation.Fleet, "", currentFocusTarget())
        backButton.forceActiveFocus(Qt.TabFocusReason)
        viewport.contentY = 0
    }
    function settings() {
        if (nav.page === Navigation.Settings)
            return;
        nav.push(Navigation.Settings, "", currentFocusTarget());
        backButton.forceActiveFocus(Qt.TabFocusReason);
        viewport.contentY = 0;
    }
    function openPoint(id, live = true) {
        recoveryScale = null
        neighborTime = null
        const target = previewStream.point === id ? previewStream : displayedStream?.point === id ? displayedStream : previewStream;
        if (nav.page === Navigation.Point && nav.pointId !== id) nav.replacePoint(id);
        else nav.push(Navigation.Point, id, (nav.page === Navigation.Map || nav.page === Navigation.Alerts) ? currentFocusTarget() : {
            id: id,
            role: "point"
        });
        const sameArchive = archivePlayer.point === id
        if (!live || !sameArchive)
            archivePlayer.close()
        else if (archivePlayer.playbackState === ArchivePlayer.Playing)
            archivePlayer.togglePlayback()
        win.liveRequested = live
        if (live) {
            if (displayedStream && displayedStream !== target) closeDisplayedStream();
            target.open(workspace, id);
            if (target.point === id) {
                displayedStream = target;
                if (target.ready && !target.stale) archivePlayer.close()
            }
        } else if (displayedStream?.point !== id) closeDisplayedStream();
        if (commands.playerFullScreen) playerView.surface.forceActiveFocus(Qt.OtherFocusReason)
        else backButton.forceActiveFocus(Qt.TabFocusReason)
        viewport.contentY = 0;
    }
    function openNeighbor(point) {
        const archive = !liveRequested
        const at = playerView.stamp || neighborTime
        if (archive && !at) return
        openPoint(point, !archive)
        if (archive) {
            neighborTime = at
            archivePlayer.openAtTime(workspace, point, at)
        }
        cameraInput.forceActiveFocus(Qt.OtherFocusReason)
    }
    function openMapCamera(point, origin) {
        const from = markerTransition.parent.mapFromItem(null, origin.x, origin.y)
        openPoint(point, true)
        cameraInput.forceActiveFocus(Qt.OtherFocusReason)
        const frame = markerTransition.parent.mapFromItem(playerView.surface, 0, 0)
        markerTransition.start(from, Qt.rect(frame.x, frame.y, playerView.surface.width, playerView.surface.height))
    }
    Rectangle {
        id: markerTransition
        parent: Overlay.overlay
        visible: reveal.running
        property point from
        property rect frame
        property real progress: 0
        x: from.x - 24 + (frame.x - from.x + 24) * progress
        y: from.y - 24 + (frame.y - from.y + 24) * progress
        width: 48 + (frame.width - 48) * progress
        height: 48 + (frame.height - 48) * progress
        color: Qt.alpha(Tokens.info, 0.16)
        border.color: Tokens.info
        border.width: Tokens.lineFocus
        opacity: 1 - progress
        function start(origin, destination) {
            from = origin
            frame = destination
            reveal.restart()
        }
        NumberAnimation on progress {
            id: reveal
            running: false
            from: 0
            to: 1
            duration: Preferences.motion ? Tokens.motionShort : 0
            easing.type: Easing.OutCubic
        }
    }

    MapScene {
        id: pointTopology
        objectName: "pointTopology"
        loadAssets: false
        readonly property string scope: nav.page === Navigation.Point ? win.selected?.site_id || "" : ""
        onScopeChanged: attach(scope ? win.workspace : null, scope)
    }

    Connections {
        target: win.workspace
        function onChanged() {
            if ((nav.page === Navigation.Fleet || nav.page === Navigation.Administration) && !win.workspace.adminSites.length) nav.reset()
            if (!win.workspace.signedIn) {
                win.wallNeighbors = ({})
                win.overviewContent?.filterPanel.reset();
                if (nav.containsMap || nav.containsPoint || nav.containsAlerts || nav.page === Navigation.Layout || nav.page === Navigation.Investigation)
                    nav.reset();
            }
        }
    }
    Connections {
        target: win.workspace.points
        function onStatusChanged(id, name, connection, recording) {
            if (!win.active || nav.page === Navigation.Settings || (nav.page === Navigation.Point && nav.pointId !== id))
                return;
            const parts = [name];
            if (connection)
                parts.push(StatusText.describe(connection, false));
            if (recording)
                parts.push(StatusText.describe(recording, true));
            scroll.announceStatus(parts.join(". "));
        }
    }
    header: Rectangle {
        visible: !commands.playerFullScreen
        implicitHeight: headerRow.implicitHeight + 2 * Tokens.space1
        color: Tokens.surface
        RowLayout {
            id: headerRow
            anchors.fill: parent
            anchors.margins: Tokens.space1
            spacing: Tokens.space1
            Image {
                source: "qrc:/design/brand/mark.svg"
                sourceSize: Qt.size(Tokens.scaled(26) * Screen.devicePixelRatio, Tokens.scaled(26) * Screen.devicePixelRatio)
                Layout.preferredWidth: Tokens.scaled(26)
                Layout.preferredHeight: Layout.preferredWidth
                visible: win.width >= Tokens.scaled(570)
                Accessible.role: Accessible.Graphic
                Accessible.name: "Bacuri VMS"
            }
            KitButton {
                id: backButton
                objectName: "back"
                visible: !win.overview
                text: commands.entries.back?.name || ""
                symbol: "arrow-left"
                onClicked: commands.invoke("back")
            }
            KitButton {
                id: cameraToggle
                objectName: "cameraPaneToggle"
                visible: win.working
                text: qsTr("Cameras")
                symbol: "panel-left"
                checked: win.cameraPaneOpen
                onClicked: win.toggleCameras()
            }
            KitLabel {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                text: win.section
                textFormat: Text.PlainText
                font.weight: Font.DemiBold
                typeSize: Tokens.textPanelTitle
                wrapMode: Text.NoWrap
                elide: Text.ElideRight
                ToolTip.visible: truncated && titleHover.hovered
                ToolTip.text: text
                HoverHandler { id: titleHover }
            }
            Item {
                id: headerCameraStatus
                visible: nav.page === Navigation.Point && !!win.selected.id && win.wide
                Layout.preferredWidth: cameraStatus.implicitWidth
                Layout.preferredHeight: cameraStatus.implicitHeight
            }
            Rectangle {
                visible: win.connected && !!win.workspace.serverLabel
                Layout.preferredWidth: Math.min(serverName.implicitWidth + 2 * Tokens.space2, win.width * (win.wide ? 0.30 : 0.22))
                implicitHeight: serverName.implicitHeight + Tokens.space1
                color: Tokens.raised
                radius: Tokens.radius / 2
                KitLabel {
                    id: serverName
                    objectName: "connectedServer"
                    anchors.fill: parent
                    anchors.leftMargin: Tokens.space2
                    anchors.rightMargin: Tokens.space2
                    verticalAlignment: Text.AlignVCenter
                    text: win.workspace.serverLabel
                    typeSize: Tokens.textCaption
                    textFormat: Text.PlainText
                    wrapMode: Text.NoWrap
                    elide: Text.ElideMiddle
                    ToolTip.visible: serverHover.hovered && truncated
                    ToolTip.text: text
                    HoverHandler { id: serverHover }
                }
            }
            KitButton {
                objectName: "palette"
                text: (commands.entries.palette?.name || "")
                symbol: (commands.entries.palette?.icon || "")
                shortcutHint: (commands.entries.palette?.bindings || []).join(" · ")
                onClicked: commands.invoke("palette")
            }
            RowLayout {
                id: account
                visible: win.workspace.signedIn && !!win.workspace.username
                spacing: Tokens.space1
                Layout.fillWidth: false
                Layout.preferredWidth: Math.min(implicitWidth, Tokens.scaled(190), win.width * 0.25)
                Layout.minimumWidth: Layout.preferredWidth
                Layout.maximumWidth: Layout.preferredWidth
                IconLabel {
                    icon.source: "qrc:/design/icons/user-round.svg"
                    icon.width: Tokens.scaled(18)
                    icon.height: Tokens.scaled(18)
                    icon.color: Tokens.ink
                    Accessible.ignored: true
                }
                KitLabel {
                    id: accountName
                    objectName: "accountName"
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    text: win.workspace.username
                    textFormat: Text.PlainText
                    typeSize: Tokens.textControl
                    wrapMode: Text.NoWrap
                    elide: Text.ElideRight
                    ToolTip.visible: truncated && accountHover.hovered
                    ToolTip.text: text
                    HoverHandler { id: accountHover }
                }
            }
            KitButton {
                id: windowActions
                objectName: "windowMenu"
                text: qsTr("Window menu")
                symbol: "ellipsis"
                onClicked: windowMenu.open()
                Menu {
                    id: windowMenu
                    x: windowActions.width - width
                    y: windowActions.height
                    modal: true
                    popupType: Popup.Item
                    component WindowAction: MenuItem {
                        required property string commandId
                        readonly property var command: commands.entries[commandId]
                        objectName: "menu-" + commandId
                        text: command?.name || ""
                        icon.source: command ? "qrc:/design/icons/" + command.icon + ".svg" : ""
                        enabled: !!command?.available
                        Accessible.onPressAction: activateCommand()
                        onTriggered: activateCommand()
                        function activateCommand() {
                            if (!enabled) return
                            windowMenu.close()
                            windowActions.forceActiveFocus(Qt.MenuBarFocusReason)
                            commands.invoke(commandId)
                        }
                    }
                    MenuItem {
                        objectName: "menu-wall"
                        text: qsTr("Layouts")
                        visible: win.workspace.sessionActions && win.workspace.state === Workspace.Ready
                        height: visible ? implicitHeight : 0
                        icon.source: "qrc:/design/icons/layers.svg"
                        onTriggered: wallEditor.show(commands.layout, windowActions, [])
                    }
                    WindowAction { commandId: "map"; visible: enabled; height: visible ? implicitHeight : 0 }
                    MenuItem {
                        objectName: "menu-handover"
                        text: qsTranslate("ShiftPanel", "Shift handover")
                        icon.source: "qrc:/design/icons/clipboard-list.svg"
                        visible: win.workspace.siteIds.length > 0
                        height: visible ? implicitHeight : 0
                        onTriggered: shiftPanel.show(win.selected.site_id || win.workspace.siteIds[0])
                    }
                    WindowAction { commandId: "alerts"; visible: enabled; height: visible ? implicitHeight : 0 }
                    MenuItem {
                        objectName: "menu-investigation"
                        text: qsTr("Synchronized archive")
                        visible: win.workspace.sessionActions
                        height: visible ? implicitHeight : 0
                        enabled: visible
                        icon.source: "qrc:/design/icons/archive.svg"
                        onTriggered: win.openInvestigation()
                    }
                    WindowAction { commandId: "exports"; visible: enabled; height: visible ? implicitHeight : 0 }
                    MenuItem {
                        objectName: "menu-offline-export"
                        text: qsTr("Offline export viewer")
                        icon.source: "qrc:/design/icons/archive.svg"
                        onTriggered: win.offlineExport("")
                    }
                    WindowAction { commandId: "administration"; visible: enabled; height: visible ? implicitHeight : 0 }
                    WindowAction { commandId: "camera-setup"; visible: enabled; height: visible ? implicitHeight : 0 }
                    WindowAction { commandId: "settings" }
                    WindowAction { commandId: "new" }
                    WindowAction { commandId: "help" }
                    WindowAction { commandId: "refresh"; visible: enabled; height: visible ? implicitHeight : 0 }
                    WindowAction { commandId: "sign-out"; visible: enabled; height: visible ? implicitHeight : 0 }
                }
            }
        }
        Rectangle {
            anchors.bottom: parent.bottom
            width: parent.width
            height: 1
            color: Tokens.line
        }
    }

    Loader {
        id: investigation
        objectName: "investigationPage"
        anchors.fill: parent
        anchors.margins: Tokens.space2
        active: nav.page === Navigation.Investigation && win.workspace.sessionActions
        visible: active
        sourceComponent: InvestigationPage {
            workspace: win.workspace
            initialPoints: win.investigationPoints
            initialTime: win.investigationTime
            initialInterval: win.investigationInterval
            onExportRequested: (point, interval) => win.exportEpisode(point, interval, "")
            onExportQueued: panel.show("exports", {})
            onCasesRequested: (site, cameras, interval, at) => caseEditor.show(site, "", cameras, interval, at)
        }
    }
    KitScrollView {
        id: scroll
        objectName: "workspaceScroll"
        visible: !win.working && nav.page !== Navigation.Investigation
        function announceStatus(message: string) {
            Accessible.announce(message);
        }
        anchors.fill: parent
        clip: true
        contentWidth: availableWidth
        ColumnLayout {
            x: Math.max(Tokens.space3, (scroll.availableWidth - width) / 2)
            readonly property real preferredWidth: 880
            width: nav.page === Navigation.Map || (win.connected && win.overview && !win.overviewTools) ? scroll.availableWidth - 2 * Tokens.space3 : Math.min(preferredWidth, scroll.availableWidth - 2 * Tokens.space3)
            y: Tokens.space2
            spacing: Tokens.space3
            Loader {
                id: mapPage; Layout.fillWidth: true
                active: nav.containsMap && win.workspace.siteIds.length > 0
                visible: nav.page === Navigation.Map
                sourceComponent: MapPage {
                    workspace: win.workspace
                    onMonitorMarker: (point, origin) => win.openMapCamera(point, origin)
                    onMonitor: (point, event, site, live, interval, at) => {
                        if (event) win.alertOrigin = win.workstationState()
                        win.openPoint(point, live)
                        if (!live && at) archivePlayer.openAt(win.workspace, point, interval, at)
                        if (event) {
                            monitorWork.attach(win.workspace, site)
                            monitorWork.select(event)
                            monitorCard.open()
                        }
                    }
                }
            }
            Loader {
                id: alertPage; Layout.fillWidth: true
                active: nav.containsAlerts && win.workspace.alertSites.length > 0
                visible: nav.page === Navigation.Alerts
                sourceComponent: AlertPage {
                    workspace: win.workspace; initialTarget: nav.alertTarget
                    onTaskRequested: (site, id) => win.enterTask(site, id)
                    onHandoverRequested: (site, station, id) => shiftPanel.show(site, station, id)
                    onExportRequested: (point, interval, alert) => win.exportEpisode(point, interval, alert)
                    onPlay: (id,interval,at) => {
                        win.openPoint(id,false)
                        archivePlayer.openAt(win.workspace,id,interval,at)
                        playerView.surface.forceActiveFocus(Qt.OtherFocusReason)
                    }
                }
            }
            Loader {
                Layout.fillWidth: true
                id: fleetPage
                active: nav.page === Navigation.Fleet && win.workspace.adminSites.length > 0
                visible: active
                sourceComponent: FleetPage {
                    workspace: win.workspace
                    onHelpRequested: cause => win.requestHelp("connect-camera", cause)
                }
            }
            Loader {
                id: administrationPage
                Layout.fillWidth: true
                active: nav.page === Navigation.Administration && win.workspace.adminSites.length > 0
                visible: active
                sourceComponent: SiteAdministrationPage { workspace: win.workspace }
            }
            Loader {
                id: settingsPage
                Layout.fillWidth: true
                active: nav.page === Navigation.Settings
                visible: active
                sourceComponent: AppearancePage {
                    registry: commands
                    supportsAlertTasks: win.workspace.alertSites.some(site => win.workspace.supportsCapability(site, "alert_tasks"))
                }
            }
            Loader {
                id: settingsServers
                Layout.fillWidth: true
                active: nav.page === Navigation.Settings && win.workspace.sessionActions
                visible: active
                sourceComponent: ServerPicker {
                    settings: true
                    onHelpRequested: win.requestHelp("sign-in", "")
                    workspace: win.workspace
                    onConnectTo: (address, newWindow) => {
                        win.connectServer(address, newWindow)
                        if (!newWindow && win.visible) nav.reset()
                    }
                }
            }
            Loader {
                id: overviewPage
                Layout.fillWidth: true
                visible: win.overview
                sourceComponent: OverviewContent {}
            }
            Item {
                Layout.preferredHeight: Tokens.space3
            }
        }
    }
    Item {
        id: work
        visible: win.working
        anchors { fill: parent; leftMargin: win.wide && win.cameraPaneOpen ? side.width : 0
                  rightMargin: panel.visible && panel.docked ? panel.width : 0 }
        Loader {
            id: wallView
            anchors.fill: parent
            active: nav.page === Navigation.Layout
            visible: active
            sourceComponent: WallView {
                workspace: win.workspace
                registry: commands
                layout: commands.layout
                replacements: win.wallNeighbors[nav.currentId] || ({})
                fullScreen: commands.playerFullScreen
                onDisplayedCamerasChanged: Qt.callLater(win.syncMissedLayout)
                Component.onCompleted: Qt.callLater(win.syncMissedLayout)
                onReviewRequested: { win.syncMissedLayout(); missed.search(false); missedPanel.open() }
                onReplaceCamera: (index, source, target) => {
                    const walls = Object.assign({}, win.wallNeighbors)
                    const slots = Object.assign({}, replacements)
                    slots[index] = {source: source, target: target}
                    walls[nav.currentId] = slots
                    win.wallNeighbors = walls
                }
                onOpenEditor: (opener, order) => wallEditor.show(commands.layout, opener, order)
                onOpenWallWindow: (key, screen) => win.newWallWindow(key, screen)
                onOpenCamera: point => win.openPoint(point)
                onInvestigate: win.openInvestigation()
            }
        }
        Item {
            id: pointPage
            objectName: "cameraCard"
            anchors.fill: parent
            visible: nav.page === Navigation.Point
            Item {
                id: cameraInput
                parent: pointPage
                objectName: "cameraInput"
                property string commandScope: "video"
                activeFocusOnTab: true
                Keys.forwardTo: [pointEdges]
            }
            Keys.priority: Keys.AfterItem
            Keys.onSpacePressed: event => {
                event.accepted = event.modifiers === Qt.NoModifier
                    && (win.activeFocusItem === cameraInput || win.activeFocusItem === playerView.surface)
                    && (archivePlayer.playbackState === ArchivePlayer.Playing || archivePlayer.playbackState === ArchivePlayer.Paused
                        || archivePlayer.playbackState === ArchivePlayer.Finished)
                if (event.accepted) archivePlayer.togglePlayback()
            }
            TapHandler {
                acceptedButtons: Qt.LeftButton
                onTapped: cameraInput.forceActiveFocus(Qt.MouseFocusReason)
            }
            MouseArea {
                objectName: "cameraContextArea"
                parent: pointPage
                anchors.fill: parent
                z: 1
                acceptedButtons: Qt.RightButton
                onWheel: wheel => wheel.accepted = false
                preventStealing: true
                property point start
                onPressed: mouse => {
                    start = Qt.point(mouse.x, mouse.y);
                    radial.begin(mapToItem(radial, mouse.x, mouse.y), win.activeFocusItem);
                }
                onPositionChanged: mouse => radial.hoverAt(mouse.x - start.x, mouse.y - start.y)
                onReleased: mouse => radial.finish(mouse.x - start.x, mouse.y - start.y)
                onCanceled: if (radial.tracking) radial.hideMenu()
            }
            VideoPlayerView {
                id: playerView
                objectName: "videoPlayerView"
                anchors.fill: parent
                visible: !!win.selected.id && (showPicture || showPanel)
                workspace: win.workspace
                frameNavigation: pointEdges
                registry: commands
                searchingArchive: panel.visible && panel.mode === "intervals"
                pointData: win.selected
                onAudioFailure: message => commands.feedback(message)
                onPlayAround: ms => {
                    const start = new Date(ms - 30000).toISOString()
                    commands.pointAction("archive", nav.pointId, start, new Date(ms + 30000).toISOString(), String(ms))
                }
                playback: archivePlayer
                liveStream: win.displayedStream
                liveRequested: win.liveRequested
                siteActions: win.workspace.sessionActions
                liveAvailable: !!(win.selected?.can_live ?? win.selected?.can_preview) && win.selected.connection === "online"
                archiveAvailable: !!commands.entries.archive?.available
                archiveLabel: commands.entries.archive?.name || ""
                archiveTime: win.neighborTime ? win.neighborTime.toISOString() : commands.archiveTime
                fullScreen: commands.playerFullScreen
                fullScreenAvailable: !!commands.entries.expand?.available
                onHelpRequested: win.requestHelp(playerView.archive ? "archive-playback" : "start-monitoring", "")
                onToggleFullScreen: commands.invoke("expand")
                onExportRequested: win.exportEpisode(nav.pointId, archivePlayer.selection, "")
                onOpenArchive: commands.invoke("archive")
                onOpenRecords: win.showRecordings()
                onGoLive: win.openPoint(nav.pointId, true)
            }
            FrameNeighbors {
                id: pointEdges
                objectName: "pointFrameNeighbors"
                anchors { top: playerView.top; left: playerView.left; right: playerView.right }
                height: playerView.surface.height
                z: 2
                topology: pointTopology
                workspace: win.workspace
                camera: nav.pointId
                archive: !win.liveRequested
                focusTarget: playerView.surface.activeFocus ? playerView.surface : cameraInput
                visible: playerView.visible && !commands.modal && (win.liveRequested || !!playerView.stamp || !!win.neighborTime)
                onSwitchCamera: point => win.openNeighbor(point)
            }
            RowLayout {
                id: cameraStatus
                parent: win.wide ? headerCameraStatus : pointPage
                anchors { left: parent.left; top: parent.top; right: parent.right; margins: win.wide ? 0 : Tokens.space1 }
                spacing: Tokens.space1
                visible: nav.page === Navigation.Point && !!win.selected.id && !commands.playerFullScreen
                PointStatus { recording: false; value: win.selected.connection ?? "unknown"; compact: win.width < Tokens.scaled(1100) }
                PointStatus { recording: true; reason: win.selected.recording_reason || ""; value: win.selected.recording ?? "unknown"; compact: win.width < Tokens.scaled(1100) }
                StatusChip { visible: !!win.selected.alarm; text: qsTr("Alarm"); severity: StatusChip.Critical; symbol: "bell-ring" }
                Item { Layout.fillWidth: true }
                KitButton {
                    objectName: "cameraVideoRule"
                    visible: win.workspace.adminSites.includes(win.selected.site_id)
                    text: qsTranslate("VideoRuleForm", "Video rule"); symbol: "scan-line"
                    onClicked: {
                        ruleDrawer.point = win.selected.id
                        ruleDrawer.accessRevision = String(win.selected.access_revision || "")
                        ruleDrawer.at = playerView.stamp?.getTime() || Date.now()
                        ruleDrawer.showFrom(this)
                    }
                }
                KitButton {
                    objectName: "cameraActions"
                    text: commands.entries.context?.name || ""
                    symbol: "cctv"
                    enabled: !!commands.entries.context?.available
                    onClicked: commands.invoke("context")
                }
            }
            StatePane {
                anchors.centerIn: parent
                width: parent.width
                visible: !win.selected.id
                message: qsTr("This observation point is unavailable.")
            }
        }
    }
    Pane {
        id: side
        objectName: "cameraSidebar"
        visible: win.cameraPaneOpen
        anchors { left: parent.left; top: parent.top; bottom: parent.bottom }
        anchors.bottomMargin: !win.wide && nav.page === Navigation.Point ? playerView.transportHeight : 0
        clip: true
        width: Math.min(win.width - Tokens.scaled(80), Tokens.scaled(258))
        padding: Tokens.space2
        background: Rectangle { color: Tokens.surface; border.color: Tokens.line }
    }
    component OverviewContent: ColumnLayout {
        readonly property alias servers: loginServers
        readonly property ListView list: cameraList.list
        readonly property PointFilters filterPanel: cameraList.filterPanel
        property alias listHost: placeholder
        spacing: Tokens.space3
        Loader {
            Layout.fillWidth: true
            visible: !!item
            sourceComponent: win.overviewTools
        }
        ServerPicker {
            id: loginServers
            onHelpRequested: win.requestHelp("sign-in", "")
            Layout.fillWidth: true
            visible: !win.connected && win.overview
            workspace: win.workspace
            onConnectTo: (address, newWindow) => win.connectServer(address, newWindow)
        }
        StatePane {
            objectName: "statePane"
            Layout.fillWidth: true
            visible: win.overview && (win.stationState === Workspace.Authorizing || (win.stationState === Workspace.Loading && !win.workspace.points.count) || win.stationState === Workspace.SigningOut || failure || (win.connected && win.workspace.points.count === 0))
            failure: win.stationState === Workspace.Failed
            message: {
                if (failure) {
                    return win.workspace.failureMessage;
                }
                if (win.stationState === Workspace.Authorizing)
                    return qsTr("Waiting for browser confirmation.");
                if (win.stationState === Workspace.Loading)
                    return qsTr("Loading observation points…");
                if (win.stationState === Workspace.SigningOut)
                    return qsTr("Signing out…");
                return qsTr("No observation points are available.");
            }
            action: win.stationState === Workspace.Authorizing ? qsTr("Cancel") : failure && win.connected ? qsTr("Retry") : ""
            helpAvailable: failure && !!win.workspace.address && win.workspace.cause !== "invalid_site"
            onHelpRequested: win.requestHelp(win.connected ? "" : "sign-in", win.workspace.cause)
            actionSymbol: win.stationState === Workspace.Authorizing ? "circle-x" : "rotate-cw"
            onTriggered: {
                if (!win.connected)
                    win.workspace.cancel();
                else if (win.workspace.retrySignOut)
                    win.workspace.signOut();
                else
                    win.workspace.refresh();
            }
        }
        Item {
            id: placeholder
            Layout.fillWidth: true
            visible: win.overview && win.connected && win.workspace.points.count > 0
            Layout.preferredHeight: Math.max(cameraList.minimumListHeight, scroll.availableHeight - y - 3 * Tokens.space3)
        }
    }
    CameraList {
        id: cameraList
        parent: win.working ? side.contentItem : win.overviewContent?.listHost || parking
        anchors.fill: parent
        visible: win.connected && (win.overview || win.cameraPaneOpen)
        compact: win.working
        showHeading: win.working || win.overviewTitle !== qsTr("Observation points")
        loading: win.stationState === Workspace.Loading
        proxy: pointProxy
        currentPoint: nav.page === Navigation.Point ? nav.pointId : ""
        onChosen: id => {
            if (!win.wide && win.cameraOverlay) win.cameraOverlay = false
            if (nav.page === Navigation.Point && nav.pointId === id) return
            const archiveAt = playerView.archive && playerView.stamp ? playerView.stamp.toISOString() : ""
            win.openPoint(id, !archiveAt)
            if (archiveAt) commands.pointAction("archive", id, archiveAt)
        }
    }
}
