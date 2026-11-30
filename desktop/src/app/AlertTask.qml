pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import Bacuri.Vms.Client.Settings
import Bacuri.Vms.Client.Ui
import org.freedesktop.gstreamer.Qt6GLVideoItem

Popup {
    id: task
    objectName: "alertTask"
    required property Workspace workspace
    property string site
    property string current
    property string returnState
    property string anchor
    property string skipped
    property double pendingCount: -1
    property bool queueDirty: false
    property var nextCritical: ({})
    readonly property var critical: work.card.priority === "normal" && nextCritical.id ? nextCritical : null
    property var neighbors: []
    property string requestedArchive
    property string archiveNotice
    signal restore(string state)

    parent: Overlay.overlay
    width: parent?.width || 0
    height: parent?.height || 0
    padding: Tokens.space3
    modal: true
    focus: true
    closePolicy: Popup.NoAutoClose
    background: Rectangle { color: Tokens.surface }

    function begin(scope, id, state) {
        if (!id || !workspace.supportsCapability(scope, "alert_tasks")) return
        site = scope
        returnState = state
        anchor = workspace.alertFeed(site)[0]?.id || ""
        skipped = ""
        pendingCount = -1
        nextCritical = ({})
        workspace.watchAlerts(site)
        work.attach(workspace, site)
        candidate.attach(workspace, site)
        queueReader.attach(workspace, site)
        media.attach(workspace, site)
        scene.attach(workspace, site)
        open()
        selectTask(id)
    }
    function selectTask(id) {
        current = id
        requestedArchive = ""
        archiveNotice = ""
        media.dismiss()
        queueReader.dismiss()
        nextCritical = ({})
        player.close()
        work.select(id)
        syncQueue()
        updateNeighbors()
    }
    function syncQueue() {
        if (!visible || !current) return
        queueDirty = true
        if (!queueReader.busy && !queueUpdate.running) queueUpdate.start()
    }
    Timer {
        id: queueUpdate; interval: 45
        onTriggered: {
            if (!task.visible || !task.current || queueReader.busy) return
            task.queueDirty = false
            queueReader.readTaskQueue(task.current, task.anchor, task.skipped)
        }
    }
    Timer {
        interval: 1500; repeat: true
        running: task.visible && !!queueReader.cause
        onTriggered: task.syncQueue()
    }
    AlertWork {
        id: queueReader
        onTaskQueueReady: (after, count, critical) => {
            task.anchor = after
            task.pendingCount = count
            task.nextCritical = critical
        }
        onChanged: if (task.visible && task.queueDirty && !busy) queueUpdate.start()
    }
    function updateNeighbors() {
        const ids = scene.neighbors(work.card.point_id || "", false)
        const next = Array.from(new Set(Object.values(ids))).filter(id => !!id)
        if (next.length !== neighbors.length || next.some((id, index) => id !== neighbors[index]))
            neighbors = next
    }
    function checkCard() {
        if (!visible || work.alert !== current || work.busy) return
        if (!work.card.alert_id) {
            if (["forbidden", "not_found", "unauthenticated"].includes(work.cause)) close()
            return
        }
        if (!work.card.actions.includes("defer")) { close(); return }
        if (requestedArchive !== current) {
            requestedArchive = current
            media.archiveForPoint(current, work.card.point_id)
        }
        syncQueue()
        updateNeighbors()
    }
    onOpened: exitButton.forceActiveFocus(Qt.PopupFocusReason)
    onClosed: {
        const saved = returnState
        current = ""; site = ""; returnState = ""; queueDirty = false; nextCritical = ({}); neighbors = []
        queueUpdate.stop(); queueReader.dismiss()
        work.dismiss(); candidate.dismiss(); media.dismiss(); scene.attach(null, ""); player.close()
        restore(saved)
    }
    Connections {
        target: task.workspace
        function onCommandObjectsChanged() { task.syncQueue() }
        function onLeavingReady() { if (task.visible) { task.returnState = ""; task.close() } }
    }
    Connections {
        target: Preferences
        function onTaskModeChanged() { if (!Preferences.taskMode && task.visible) task.close() }
    }
    MapScene { id: scene; loadAssets: false; onChanged: if (task.visible) task.updateNeighbors() }
    AlertWork {
        id: work; objectName: "taskWork"
        onChanged: Qt.callLater(task.checkCard)
        onActionDone: action => { if (["transfer", "defer", "close"].includes(action)) task.close() }
        onInvalidated: if (task.visible) task.close()
    }
    AlertWork {
        id: media
        onArchiveReady: (point, interval, at) => { if (task.visible) player.openAt(task.workspace, point, interval, at) }
        onArchiveStatus: (state, reason) => task.archiveNotice = [AlertLabels.archive(state),AlertLabels.archive(reason)].filter(Boolean).join(" · ")
    }
    AlertWork {
        id: candidate
        property bool claiming: false
        onChanged: {
            if (!claiming || busy || !card.alert_id) return
            claiming = false
            if (card.actions.includes("claim")) apply("claim", qsTranslate("AlertCard", "Taken for review"), card.version)
            else task.syncQueue()
        }
        onActionDone: {
            const id = alert
            Qt.callLater(() => { if (task.visible) task.selectTask(id) })
        }
    }
    contentItem: ColumnLayout {
        spacing: Tokens.space2
        RowLayout {
            Layout.fillWidth: true
            KitLabel { text: qsTr("Alert task"); typeSize: Tokens.textPanelTitle; font.bold: true; Layout.fillWidth: true }
            KitLabel { objectName: "taskQueue"; Layout.maximumWidth: task.availableWidth * 0.45; text: queueReader.cause ? task.workspace.describeError(queueReader.cause) : qsTr("Queued · %1").arg(task.pendingCount >= 0 ? task.pendingCount : "…") }
            KitButton { id: exitButton; objectName: "leaveTask"; symbol: "circle-x"; text: qsTr("Leave task mode"); onClicked: Preferences.taskMode = false }
        }
        Flow {
            Layout.fillWidth: true; visible: !!task.critical || !!candidate.cause || candidate.retryPending
            spacing: Tokens.space2
            KitLabel {
                visible: !!task.critical
                width: Math.min(implicitWidth, parent.width)
                text: qsTr("Critical alert · %1").arg(task.workspace.points.lookupAt(task.critical?.point_id || "", task.workspace.points.version).name || "")
                color: Tokens.danger; font.bold: true; textFormat: Text.PlainText; Accessible.role: Accessible.AlertMessage
            }
            KitButton {
                objectName: "stayOnTask"; text: qsTr("Stay on this task"); visible: !!task.critical
                enabled: !candidate.busy && !candidate.retryPending
                onClicked: { task.skipped = task.critical.id; queueReader.dismiss(); task.nextCritical = ({}); task.syncQueue() }
            }
            KitButton {
                objectName: "switchTask"; text: qsTr("Take critical alert"); visible: !!task.critical
                enabled: !candidate.busy && !candidate.retryPending && !work.busy && !work.retryPending
                onClicked: { candidate.claiming = true; candidate.select(task.critical.id) }
            }
            KitLabel { visible: !!candidate.cause; width: Math.min(implicitWidth, parent.width); text: visible ? task.workspace.describeError(candidate.cause) : "" }
            KitButton { visible: candidate.retryPending; enabled: !candidate.busy; text: qsTranslate("AlertCard", "Retry sending"); onClicked: candidate.retry() }
        }
        KitScrollView {
            id: scroll
            objectName: "alertTaskScroll"
            rightPadding: ScrollBar.vertical.implicitWidth
            Layout.minimumWidth: 0
            Layout.minimumHeight: 0
            Layout.fillWidth: true; Layout.fillHeight: true; contentWidth: availableWidth; clip: true
            GridLayout {
                width: scroll.availableWidth
                columns: width >= Tokens.scaled(760) ? 2 : 1
                columnSpacing: Tokens.space4; rowSpacing: Tokens.space3
                ColumnLayout {
                    Layout.fillWidth: true; Layout.alignment: Qt.AlignTop; Layout.preferredWidth: Tokens.scaled(570)
                    Rectangle {
                        color: Tokens.video; Layout.fillWidth: true
                        implicitHeight: Math.max(Tokens.scaled(130), Math.min(task.height * .52, width * 9 / 16))
                        ArchivePlayer {
                            id: player; objectName: "taskPlayer"; anchors.fill: parent
                            surface: GstGLQt6VideoItem { id: primary; parent: player; width: Math.max(1, player.width); height: Math.max(1, player.height); visible: player.hasPicture && player.presentedSurface === primary }
                            standbySurface: GstGLQt6VideoItem { id: standby; parent: player; width: Math.max(1, player.width); height: Math.max(1, player.height); visible: player.hasPicture && player.presentedSurface === standby }
                        }
                        KitLabel {
                            anchors.centerIn: parent; width: parent.width; horizontalAlignment: Text.AlignHCenter
                            color: Tokens.textOnVideo; visible: !player.hasPicture
                            text: task.archiveNotice || player.failure || (media.cause ? task.workspace.describeError(media.cause) : qsTranslate("InvestigationCell", "Loading recording…"))
                        }
                    }
                    RowLayout {
                        KitButton { objectName: "replayTask"; symbol: "rotate-cw"; text: qsTr("Replay event"); enabled: !media.busy && !!work.card.point_id; onClicked: media.archiveForPoint(task.current, work.card.point_id) }
                        KitButton { symbol: player.playbackState === ArchivePlayer.Playing ? "pause" : "play"; text: player.playbackState === ArchivePlayer.Playing ? qsTr("Pause") : qsTr("Play"); enabled: player.hasPicture; onClicked: player.togglePlayback() }
                        KitLabel { visible: player.hasPicture; text: player.hasPicture && Number.isFinite(player.position.getTime()) ? player.position.toISOString().slice(11, 23) : "" }
                    }
                    GridLayout {
                        Layout.fillWidth: true; columns: 2; uniformCellWidths: true
                        Repeater {
                            model: task.neighbors
                            delegate: Rectangle {
                                id: tile; required property string modelData
                                Layout.fillWidth: true; implicitHeight: Tokens.scaled(100); color: Tokens.video
                                WallPreview {
                                    id: preview; anchors.fill: parent; objectName: "taskNeighbor-" + tile.modelData
                                    readonly property string revision: task.workspace.points.lookupAt(tile.modelData, task.workspace.points.version).access_revision || ""
                                    function sync() { open(task.workspace, tile.modelData, "secondary") }
                                    Component.onCompleted: Qt.callLater(sync)
                                    onRevisionChanged: Qt.callLater(sync)
                                }
                                KitLabel { anchors.bottom: parent.bottom; width: parent.width; leftPadding: Tokens.space1; color: Tokens.textOnVideo; textFormat: Text.PlainText; text: [task.workspace.points.lookupAt(tile.modelData, task.workspace.points.version).name, preview.stale ? qsTranslate("Shell", "No connection · %1 s").arg(preview.secondsSinceFrame) : !preview.ready && qsTranslate("WallView", "Connecting…")].filter(Boolean).join(" · "); background: Rectangle { color: Tokens.video; opacity: .8 } }
                            }
                        }
                    }
                }
                AlertCard {
                    Layout.fillWidth: true; Layout.preferredWidth: Tokens.scaled(360); Layout.alignment: Qt.AlignTop
                    taskCard: true; controller: work; workspace: task.workspace; site: task.site; archiveNotice: ""
                }
            }
        }
    }
}
