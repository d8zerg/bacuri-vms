pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import Bacuri.Vms.Client.Ui
import org.freedesktop.gstreamer.Qt6GLVideoItem

ColumnLayout {
    id: cell
    required property Workspace workspace
    required property string pointId
    required property MapScene topology
    required property InvestigationClock clock
    required property var query
    required property bool interactiveRegion
    signal selectedRegion(var area)
    signal exportRequested(string point, var interval)
    signal switchCamera(string point)
    onPointIdChanged: if (track && pointId && query.interval) reload()
    property string currentSpan
    property var activeRange: ({})
    readonly property var point: {
        workspace.points.version
        return workspace.points.lookup(pointId)
    }
    readonly property real start: Date.parse(query.interval?.start || "")
    readonly property real end: Date.parse(query.interval?.end || "")
    readonly property var quality: track.coverage.find(r => Date.parse(r.interval.start) <= clock.position
                                                        && clock.position < Date.parse(r.interval.end))
    readonly property var catalogRow: track.rows.find(r => Date.parse(r.interval.start) <= clock.position
                                                       && clock.position < Date.parse(r.interval.end))
    readonly property var timeBasis: quality?.basis || catalogRow?.time_basis
    readonly property var uncertaintyUs: quality?.uncertainty_us ?? catalogRow?.uncertainty_us
    readonly property bool lagging: clock.playing && player.position?.getTime() > 0
                                    && Math.abs(clock.position - player.position.getTime()) > 120
    readonly property bool waitingForFrame: clock.playing && player.playbackState === ArchivePlayer.Loading
    property bool loadDelayed: false
    onWaitingForFrameChanged: {
        loadDelayed = false
        if (waitingForFrame) delayNotice.restart()
        else delayNotice.stop()
    }
    Timer {
        id: delayNotice
        interval: 120
        onTriggered: cell.loadDelayed = cell.waitingForFrame
    }
    spacing: Tokens.space1

    function reload() {
        player.close()
        currentSpan = ""
        activeRange = ({})
        track.load(workspace, pointId, query)
    }
    function adjacent(at, direction) {
        const indexed = track.adjacentFrame(at, direction)
        const duration = Math.ceil(player.frameDurationUs / 1000)
        if (indexed && (!duration || Math.abs(indexed - at) < 2 * duration))
            return indexed
        const shown = player.position?.getTime()
        const decodable = shown > 0 && duration > 0 ? shown + direction * duration : 0
        return decodable && track.recordingAt(decodable).start ? decodable : indexed
    }
    function follow(exact) {
        const position = clock.position
        const span = track.recordingAt(position)
        const key = span.start || ""
        if (key !== currentSpan) {
            currentSpan = key
            activeRange = span
            if (key) player.openSynchronized(workspace, pointId, span, position, clock.rate, clock.playing, clock.previewing)
            else player.close()
        } else if (key) player.synchronize(position, clock.rate, clock.playing, exact, clock.previewing)
    }
    Connections {
        target: cell.clock
        function onSynchronize(exact) { cell.follow(exact) }
    }
    InvestigationTrack {
        id: track
        onChanged: cell.follow(false)
    }

    RowLayout {
        Layout.fillWidth: true
        KitLabel {
            Layout.fillWidth: true
            text: cell.point.name || qsTr("Camera unavailable")
            elide: Text.ElideRight
            wrapMode: Text.NoWrap
        }
        KitButton {
            id: hits
            symbol: "search"
            text: qsTr("Matches (%1)").arg(track.hits.length)
            visible: track.hits.length > 0 || track.hasMore
            onClicked: matches.open()
            Menu {
                id: matches
                Instantiator {
                    model: track.hits
                    delegate: MenuItem {
                        required property var modelData
                        text: new Date(modelData.at).toISOString().slice(11, 23) + " UTC"
                        onTriggered: cell.clock.seek(Date.parse(modelData.at))
                    }
                    onObjectAdded: (index, object) => matches.insertItem(index, object)
                    onObjectRemoved: (index, object) => matches.removeItem(object)
                }
                MenuItem {
                    text: qsTr("More matches")
                    visible: track.hasMore
                    enabled: !track.searching
                    onTriggered: track.more()
                }
            }
        }
        KitButton {
            symbol: "file-down"
            text: qsTr("Export interval")
            visible: !!cell.activeRange.start && !!cell.point.can_export
            onClicked: cell.exportRequested(cell.pointId, {
                start: new Date(Math.max(cell.start, Date.parse(cell.activeRange.start))).toISOString(),
                end: new Date(Math.min(cell.end, Date.parse(cell.activeRange.end))).toISOString()
            })
        }
    }

    Rectangle {
        id: picture
        activeFocusOnTab: true
        Keys.forwardTo: [archiveEdges]
        TapHandler {
            enabled: !cell.interactiveRegion
            onTapped: picture.forceActiveFocus(Qt.MouseFocusReason)
        }
        Layout.fillWidth: true
        Layout.fillHeight: true
        Layout.minimumHeight: 0
        clip: true
        color: Tokens.video
        ArchivePlayer {
            id: player
            anchors.fill: parent
            surface: GstGLQt6VideoItem {
                id: primary
                parent: player
                width: Math.max(1, player.width)
                height: Math.max(1, player.height)
                visible: player.hasPicture && player.presentedSurface === primary
            }
            standbySurface: GstGLQt6VideoItem {
                id: standby
                parent: player
                width: Math.max(1, player.width)
                height: Math.max(1, player.height)
                visible: player.hasPicture && player.presentedSurface === standby
            }
        }
        KitLabel {
            objectName: "archiveCellStatus"
            anchors.centerIn: parent
            width: parent.width - 2 * Tokens.space1
            horizontalAlignment: Text.AlignHCenter
            color: Tokens.textOnVideo
            text: !cell.point.id ? qsTr("Camera unavailable")
                : cell.loadDelayed ? qsTr("Video delayed")
                : player.playbackState === ArchivePlayer.Loading ? (player.hasPicture ? qsTr("Seeking…") : qsTr("Loading recording…"))
                : player.playbackState === ArchivePlayer.Unavailable ? player.failure || qsTr("Recording unavailable")
                : player.playbackState === ArchivePlayer.Finished && player.failure ? player.failure
                : cell.catalogRow?.state === "pending_catalog" ? qsTr("Waiting for catalog")
                : cell.catalogRow?.state === "unavailable" ? qsTr("Recording unavailable")
                : !cell.activeRange.start ? (track.searching ? qsTr("Loading recording…") : track.error || qsTr("No recording"))
                : cell.lagging ? qsTr("Video delayed") : ""
            visible: !!text
        }
        FrameNeighbors {
            id: archiveEdges
            anchors.fill: parent
            topology: cell.topology
            workspace: cell.workspace
            camera: cell.pointId
            archive: true
            focusTarget: picture
            visible: !cell.interactiveRegion
            onSwitchCamera: point => cell.switchCamera(point)
        }
        MouseArea {
            id: area
            anchors.centerIn: parent
            readonly property real aspect: player.frameSize.height > 0 ? player.frameSize.width / player.frameSize.height : 1
            width: Math.min(picture.width, picture.height * aspect)
            height: width / aspect
            enabled: cell.interactiveRegion && player.hasPicture
            cursorShape: enabled ? Qt.CrossCursor : Qt.ArrowCursor
            property point origin
            property point corner
            onPressed: mouse => { origin = Qt.point(mouse.x, mouse.y); corner = origin }
            onPositionChanged: mouse => corner = Qt.point(Math.max(0, Math.min(width, mouse.x)),
                                                         Math.max(0, Math.min(height, mouse.y)))
            onReleased: {
                if (selection.width < 5 || selection.height < 5) return
                cell.selectedRegion({left: selection.x / width, top: selection.y / height,
                                     right: (selection.x + selection.width) / width,
                                     bottom: (selection.y + selection.height) / height})
            }
            Rectangle {
                id: selection
                visible: area.pressed
                color: "transparent"
                border.color: Tokens.rind
                border.width: Tokens.lineFocus
                x: Math.min(area.origin.x, area.corner.x)
                y: Math.min(area.origin.y, area.corner.y)
                width: Math.abs(area.origin.x - area.corner.x)
                height: Math.abs(area.origin.y - area.corner.y)
            }
        }
    }
    KitLabel {
        Layout.fillWidth: true
        elide: Text.ElideRight
        wrapMode: Text.NoWrap
        objectName: "archiveClockQuality"
        text: [
            cell.quality ? (cell.quality.indexed ? qsTr("Indexed") : qsTr("Index pending")) : "",
            cell.timeBasis === "reception" ? qsTr("Reception time") : "",
            cell.uncertaintyUs > 0 ? qsTr("±%1 ms").arg(cell.uncertaintyUs / 1000) : "",
            cell.timeBasis === "reception" && cell.uncertaintyUs == null
                ? qsTr("Time uncertainty unknown") : "",
            cell.catalogRow?.state === "recorded" && !cell.quality && !track.searching ? qsTr("Index coverage unavailable") : ""
        ].filter(Boolean).join(" · ")
        visible: !!text
    }
    Rectangle {
        id: trackLine
        Layout.fillWidth: true
        Layout.preferredHeight: Tokens.scaled(6)
        visible: isFinite(cell.start) && cell.end > cell.start
        color: Tokens.line
        clip: true
        function scale(at) {
            return Math.min(1, Math.max(0, (at - cell.start) / (cell.end - cell.start)))
        }
        Repeater {
            model: track.rows
            delegate: Rectangle {
                required property var modelData
                x: trackLine.width * trackLine.scale(Date.parse(modelData.interval.start))
                width: trackLine.width * trackLine.scale(Date.parse(modelData.interval.end)) - x
                height: trackLine.height
                color: modelData.state === "recorded" ? Tokens.rind
                       : modelData.state === "gap" ? Tokens.danger
                       : modelData.state === "pending_catalog" ? Tokens.warning : Tokens.muted
            }
        }
        Rectangle {
            width: Tokens.lineFocus
            height: parent.height
            x: Math.min(parent.width - width, parent.width * trackLine.scale(cell.clock.position))
            color: Tokens.ink
        }
        TapHandler {
            onTapped: event => cell.clock.seek(cell.start + event.position.x / trackLine.width * (cell.end - cell.start))
        }
    }
}
