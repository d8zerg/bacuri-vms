pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import Bacuri.Vms.Client.Ui

Item {
    id: view
    required property WindowCommands registry
    required property Workspace workspace
    required property var pointData
    required property FrameNeighbors frameNavigation
    required property bool searchingArchive
    property real searchStart: 0
    property real searchEnd: 0
    signal audioFailure(string message)
    signal playAround(real ms)
    required property ArchivePlayer playback
    required property LivePreview liveStream
    required property bool liveRequested
    required property bool siteActions
    required property bool liveAvailable
    required property bool archiveAvailable
    required property string archiveLabel
    required property string archiveTime
    required property bool fullScreen
    required property bool fullScreenAvailable
    signal helpRequested()
    signal toggleFullScreen()
    readonly property real transportHeight: (showPanel ? bar.height : 0) + neighbors.height
    signal openRecords()
    readonly property alias archiveScale: timeline
    readonly property alias surface: media
    readonly property Item frame: media.children.length ? media.children[0] : null
    readonly property bool archive: !liveRequested && playback.playbackState !== ArchivePlayer.Closed
    readonly property bool showPanel: fullScreen || (siteActions && (archive || archiveAvailable || !!archiveTime || (liveRequested && (fullScreenAvailable || !!liveStream?.ready))))
    readonly property bool showPicture: !!frame || (siteActions && (archive || liveRequested))
    readonly property var stamp: archive && playback.position && !isNaN(playback.position.getTime())
                                 ? playback.position : null
    readonly property string timestamp: stamp ? stamp.toISOString() : (!liveRequested ? archiveTime : "")
    signal exportRequested()
    signal openArchive()
    signal goLive()

    visible: showPicture || showPanel
    Rectangle {
        anchors.fill: media
        color: Tokens.video
        visible: view.showPicture
    }
    Item {
        id: media
        objectName: "mediaSurface"
        readonly property string watchPoint: view.liveStream?.point || ""
        property string commandScope: "video"
        anchors { left: parent.left; right: parent.right; top: parent.top }
        height: Math.max(0, view.height - view.transportHeight)
        clip: true
        Keys.forwardTo: view.frameNavigation ? [view.frameNavigation] : []
    }
    FramePtz {
        id: ptzInput
        objectName: "framePtz"
        anchors.fill: media
        registry: view.registry
        pointData: view.pointData
        visible: view.liveRequested && !!view.liveStream?.ready && !view.liveStream.stale
                 && !view.playback.hasPicture && !view.archive && !view.registry.modal
    }
    AudioChannel {
        id: listening
        onFailed: message => view.audioFailure(message)
        onLevel: (from, until, amplitude) => timeline.addSound(from, until, amplitude)
        onChanged: if (!active) timeline.clearSound()
    }
    AudioChannel { id: recording; onFailed: message => view.audioFailure(message) }
    AudioChannel { id: talking; onFailed: message => view.audioFailure(message) }
    function stopAudio() { talking.stop(); listening.stop(); recording.stop() }
    readonly property string audioPoint: pointData?.id || ""
    onAudioPointChanged: if (talking && listening && recording) stopAudio()
    onLiveRequestedChanged: if (!liveRequested && !archive) stopAudio()
    onVisibleChanged: if (!visible) stopAudio()
    onArchiveChanged: stopAudio()
    Connections {
        target: view.Window.window
        function onActiveChanged() { if (!view.Window.window.active) view.stopAudio() }
    }
    Connections {
        target: view.workspace
        function onLeavingReady() { view.stopAudio() }
    }
    Connections {
        target: view.playback
        function onChanged() {
            if (view.archive && view.playback.playbackState !== ArchivePlayer.Playing) listening.stop()
        }
    }
    Timer {
        interval: 5000
        running: view.visible && view.liveRequested && !view.archive && !!view.pointData?.can_record
        repeat: true
        onTriggered: view.registry.readManual()
    }
    KitLabel {
        id: mediaStatus
        anchors.centerIn: media
        width: Math.max(0, media.width - 2 * Tokens.space3)
        horizontalAlignment: Text.AlignHCenter
        visible: view.showPicture && view.siteActions && text.length > 0
        color: Tokens.textOnVideo
        text: view.archive ? (view.playback.playbackState === ArchivePlayer.Loading ? qsTr("Loading recording…")
                : view.playback.playbackState === ArchivePlayer.Finished ? qsTr("End of recording")
                : view.playback.playbackState === ArchivePlayer.Unavailable ? view.playback.failure || qsTr("Recording unavailable") : "")
            : view.liveRequested && view.liveStream?.stale
                ? qsTr("No connection · %1 s").arg(view.liveStream.secondsSinceFrame)
            : view.liveRequested && !view.liveStream?.ready
                ? (view.liveStream?.point ? qsTr("Connecting to live video…") : qsTr("Live video unavailable")) : ""
    }

    KitButton {
        anchors { top: mediaStatus.bottom; horizontalCenter: media.horizontalCenter }
        visible: mediaStatus.visible && (view.archive ? view.playback.playbackState === ArchivePlayer.Unavailable
                                                       : view.liveRequested && !view.liveStream?.point)
        text: qsTranslate("Shell", "Help")
        symbol: "circle-help"
        onClicked: view.helpRequested()
    }

    component MediaButton: ToolButton {
        id: control
        required property string symbol
        property bool showText: false
        focusPolicy: Qt.StrongFocus
        hoverEnabled: true
        padding: Tokens.space1
        horizontalPadding: Tokens.space2
        spacing: Tokens.space1
        display: showText ? AbstractButton.TextBesideIcon : AbstractButton.IconOnly
        icon.source: "qrc:/design/icons/" + symbol + ".svg"
        icon.width: Tokens.scaled(20)
        icon.height: Tokens.scaled(20)
        icon.color: checked ? Tokens.rind : Tokens.textOnVideo
        palette.buttonText: Tokens.textOnVideo
        palette.brightText: Tokens.textOnVideo
        font.pixelSize: Tokens.scaled(Tokens.textControl)
        Accessible.name: text
        ToolTip.visible: hovered || visualFocus
        ToolTip.delay: 600
        ToolTip.text: Accessible.name
        background: Rectangle {
            implicitWidth: Tokens.scaled(40)
            implicitHeight: Tokens.scaled(40)
            radius: Tokens.radius / 2
            color: control.down || control.hovered ? Qt.alpha(Tokens.textOnVideo, control.down ? 0.22 : 0.12) : "transparent"
            border.width: control.visualFocus ? Tokens.lineFocus : 0
            border.color: Tokens.textOnVideo
        }
    }
    NeighborStrip {
        id: neighbors
        objectName: "pointNeighborStrip"
        navigation: view.frameNavigation
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom; bottomMargin: view.showPanel ? bar.height : 0 }
        height: visible ? implicitHeight : 0
    }
    Rectangle {
        id: bar
        objectName: "videoTransport"
        Accessible.role: Accessible.ToolBar
        Accessible.name: qsTr("Video controls")
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
        height: row.implicitHeight + 2 * Tokens.space1 + (timeline.visible ? timeline.implicitHeight : 0)
        visible: view.showPanel
        color: Tokens.overlay
        RowLayout {
            id: row
            anchors { top: parent.top; left: parent.left; right: parent.right; margins: Tokens.space1 }
            height: implicitHeight
            spacing: Tokens.space1
            MediaButton {
                objectName: "archivePause"
                visible: view.playback.playbackState === ArchivePlayer.Playing || view.playback.playbackState === ArchivePlayer.Paused
                         || view.playback.playbackState === ArchivePlayer.Finished
                symbol: view.playback.playbackState === ArchivePlayer.Playing ? "pause" : "play"
                text: view.playback.playbackState === ArchivePlayer.Finished ? qsTr("Replay recording")
                    : view.playback.playbackState === ArchivePlayer.Paused ? qsTr("Resume playback") : qsTr("Pause playback")
                onClicked: view.playback.togglePlayback()
            }
            MediaButton {
                objectName: "timelinePosition"
                property string commandScope: "timeline"
                visible: !!view.timestamp
                enabled: view.archiveAvailable
                symbol: "clock"
                showText: !!view.timestamp
                readonly property string timeText: view.registry.localTime(view.timestamp, false)
                readonly property string fullTime: view.registry.localTime(view.timestamp)
                text: showText ? (row.width < Tokens.scaled(520) ? timeText : fullTime) : view.archiveLabel
                Accessible.name: showText ? view.archiveLabel + " · " + fullTime : view.archiveLabel
                Layout.minimumWidth: Tokens.scaled(40)
                onClicked: view.openArchive()
            }
            MediaButton {
                objectName: "archiveExport"
                visible: view.archive && !!view.pointData.can_export && !!view.playback.selection.start
                symbol: "file-down"
                text: qsTranslate("Shell", "Export interval")
                onClicked: view.exportRequested()
            }
            MediaButton {
                objectName: "cameraListen"
                visible: view.archive ? view.pointData.audio?.archive === true && view.playback.playbackState === ArchivePlayer.Playing
                                      : view.liveRequested && view.pointData.audio?.listen === true
                symbol: "headphones"
                checked: listening.active
                text: checked ? qsTr("Mute audio") : qsTr("Listen")
                onClicked: if (listening.active) listening.stop(); else listening.start(view.workspace, view.pointData.id,
                    view.archive ? "archive" : "listen", view.stamp ? view.stamp.getTime() : 0)
            }
            MediaButton {
                objectName: "cameraRecordSound"
                visible: !view.archive && view.liveRequested && view.pointData.audio?.record === true
                symbol: "record-sound"
                checked: recording.active
                text: checked ? qsTr("Stop recording audio") : qsTr("Record audio")
                onClicked: if (recording.active) recording.stop(); else recording.start(view.workspace, view.pointData.id, "record")
            }
            MediaButton {
                objectName: "cameraTalk"
                visible: !view.archive && view.liveRequested && view.pointData.audio?.talk === true
                symbol: "mic"
                checked: talking.active
                text: qsTr("Hold to talk")
                onPressed: talking.start(view.workspace, view.pointData.id, "talk")
                onReleased: talking.stop()
                onCanceled: talking.stop()
                onActiveFocusChanged: if (!activeFocus) talking.stop()
            }
            MediaButton {
                objectName: "cameraManualRecording"
                readonly property var stateData: view.registry.manualRecording
                visible: !view.archive && view.liveRequested && !!view.pointData.can_record && (!!stateData.enabled || !!stateData.error)
                enabled: !stateData.busy
                checked: !!stateData.active
                symbol: stateData.error ? "rotate-cw" : checked ? "ptz-stop" : "record-video"
                text: stateData.error || (checked ? qsTr("Stop manual recording") : qsTr("Start manual recording"))
                Accessible.description: stateData.until_us ? view.registry.localTime(new Date(stateData.until_us/1000).toISOString()) : ""
                onClicked: view.registry.readManual(!stateData.error)
            }
            Item { Layout.fillWidth: true }
            MediaButton {
                objectName: "recordingsButton"
                visible: view.archiveAvailable
                symbol: "archive"
                showText: row.width >= Tokens.scaled(420)
                text: qsTr("Recordings")
                onClicked: view.openRecords()
            }
            MediaButton {
                objectName: "returnToLive"
                visible: view.liveAvailable && (view.archive || (!view.liveRequested && !!view.archiveTime))
                symbol: "radio"
                showText: row.width >= Tokens.scaled(420)
                text: qsTr("Live")
                Accessible.name: qsTr("Return to live video")
                onClicked: view.goLive()
            }
            MediaButton {
                id: quality
                objectName: "liveQuality"
                visible: view.liveRequested && !!view.liveStream?.ready && !view.archive
                symbol: "monitor"
                showText: true
                readonly property var video: view.liveStream?.video || ({})
                text: video.profile ? (video.profile === "main" ? qsTr("Main stream") : qsTr("Secondary stream"))
                    : qsTr("Stream quality")
                Accessible.name: video.codec ? qsTr("%1 · %2 × %3 · Camera %4 · Delivery %5")
                    .arg(text).arg(video.width).arg(video.height).arg((video.source_codec || video.codec).toUpperCase()).arg(video.codec.toUpperCase())
                    : text
                onClicked: qualityMenu.open()
                Menu {
                    id: qualityMenu
                    y: -height
                    MenuItem { text: qsTr("Auto"); checkable: true; checked: view.liveStream?.quality === "auto"; onTriggered: view.liveStream.quality = "auto" }
                    MenuItem { text: qsTr("Main stream"); checkable: true; checked: view.liveStream?.quality === "main"; onTriggered: view.liveStream.quality = "main" }
                    MenuItem { text: qsTr("Secondary stream"); checkable: true; checked: view.liveStream?.quality === "secondary"; onTriggered: view.liveStream.quality = "secondary" }
                    MenuSeparator { visible: !!quality.video.codec }
                    MenuItem {
                        enabled: false
                        visible: !!quality.video.codec
                        text: quality.Accessible.name
                    }
                }
            }
            MediaButton {
                objectName: "videoFullScreen"
                visible: view.fullScreenAvailable || view.fullScreen
                symbol: view.fullScreen ? "shrink" : "expand"
                text: view.fullScreen ? qsTranslate("Shell", "Exit full screen") : qsTranslate("Shell", "Full screen")
                onClicked: view.toggleFullScreen()
            }
        }
        ArchiveScale {
            id: timeline
            objectName: "archiveSeek"
            anchors { bottom: parent.bottom; left: parent.left; right: parent.right }
            height: implicitHeight
            visible: view.archiveAvailable && initialEnd > initialStart && initialStart > 0
                     && (view.archive || view.searchingArchive || (!view.liveRequested && !!view.archiveTime))
            workspace: view.workspace
            registry: view.registry
            pointId: view.pointData.id || ""
            positionMs: view.stamp ? view.stamp.getTime() : initialStart
            blocks: view.playback.spans
            initialStart: view.archive ? view.playback.rangeStart : view.searchStart
            initialEnd: view.archive ? view.playback.rangeEnd : view.searchEnd
            onSelected: ms => {
                listening.stop()
                if (view.archive && ms >= view.playback.rangeStart && ms < view.playback.rangeEnd) view.playback.seek(ms)
                else view.playAround(ms)
            }
        }
    }
}
