pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import Bacuri.Vms.Client.Ui

Item {
    id: view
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
    readonly property real transportHeight: showPanel ? bar.height : 0
    signal openRecords()
    readonly property alias surface: media
    readonly property Item frame: media.children.length ? media.children[0] : null
    readonly property bool archive: playback.playbackState !== ArchivePlayer.Closed
    readonly property bool showPanel: fullScreen || (siteActions && (archive || archiveAvailable || !!archiveTime || (liveRequested && (fullScreenAvailable || !!liveStream?.ready))))
    readonly property bool showPicture: !!frame || (siteActions && (archive || liveRequested))
    readonly property var stamp: archive && playback.position && !isNaN(playback.position.getTime())
                                 ? playback.position : null
    readonly property string timestamp: stamp ? stamp.toISOString() : (!liveRequested ? archiveTime : "")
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
        property string commandScope: "video"
        anchors { left: parent.left; right: parent.right; top: parent.top }
        height: Math.max(0, view.height - (view.showPanel ? bar.height : 0))
        clip: true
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
        icon.color: Tokens.textOnVideo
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
    Rectangle {
        id: bar
        objectName: "videoTransport"
        Accessible.role: Accessible.ToolBar
        Accessible.name: qsTr("Video controls")
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
        height: row.implicitHeight + 2 * Tokens.space1 + (timeline.visible ? timeline.implicitHeight + ticks.implicitHeight : 0)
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
                readonly property string timeText: view.timestamp.slice(11, 19) + " UTC"
                readonly property string fullTime: view.timestamp.slice(0, 10) + "  " + timeText
                text: showText ? (row.width < Tokens.scaled(520) ? timeText : fullTime) : view.archiveLabel
                Accessible.name: showText ? view.archiveLabel + " · " + fullTime : view.archiveLabel
                Layout.minimumWidth: Tokens.scaled(40)
                onClicked: view.openArchive()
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
            KitLabel {
                visible: view.liveRequested && !!view.liveStream?.ready && !view.archive
                rightPadding: Tokens.space2
                text: qsTr("Live")
                color: Tokens.textOnVideo
                typeSize: Tokens.textControl
            }
            MediaButton {
                objectName: "videoFullScreen"
                visible: view.fullScreenAvailable || view.fullScreen
                symbol: view.fullScreen ? "shrink" : "expand"
                text: view.fullScreen ? qsTranslate("Shell", "Exit full screen") : qsTranslate("Shell", "Full screen")
                onClicked: view.toggleFullScreen()
            }
        }
        Slider {
            id: timeline
            objectName: "archiveSeek"
            visible: view.archive && view.playback.rangeEnd > view.playback.rangeStart
                     && view.playback.playbackState !== ArchivePlayer.Unavailable
            anchors { bottom: ticks.top; left: parent.left; right: parent.right; leftMargin: Tokens.space1; rightMargin: Tokens.space1 }
            height: implicitHeight
            leftPadding: Tokens.space1
            rightPadding: Tokens.space1
            from: view.playback.rangeStart
            to: Math.max(from + 1, view.playback.rangeEnd - 1)
            stepSize: 1
            live: false
            value: view.stamp ? view.stamp.getTime() : from
            Accessible.name: qsTr("Recording timeline")
            Accessible.description: view.timestamp
            onMoved: if (!pressed) view.playback.seek(value)
            onPressedChanged: if (!pressed && visible) view.playback.seek(valueAt(position))
            Keys.onLeftPressed: view.playback.seek(Math.max(from, value - 1000))
            Keys.onRightPressed: view.playback.seek(Math.min(to, value + 1000))
            background: Rectangle {
                x: timeline.leftPadding
                y: (timeline.height - height) / 2
                width: timeline.availableWidth
                height: Tokens.space1
                color: Tokens.control
                Repeater {
                    model: view.playback.spans
                    Rectangle {
                        required property var modelData
                        readonly property real scaleX: parent.width / Math.max(1, view.playback.rangeEnd - timeline.from)
                        x: (modelData.start - timeline.from) * scaleX
                        width: (modelData.end - modelData.start) * scaleX
                        height: parent.height
                        color: Tokens.rind
                    }
                }
            }
            handle: Rectangle {
                implicitWidth: Tokens.scaled(5)
                implicitHeight: Tokens.scaled(16)
                color: Tokens.textOnVideo
                border.color: timeline.visualFocus ? Tokens.focus : Tokens.overlay
                x: timeline.leftPadding + timeline.visualPosition * (timeline.availableWidth - width)
                y: (timeline.height - height) / 2
            }
            ToolTip.visible: pressed || visualFocus
            ToolTip.text: new Date(valueAt(position)).toISOString().slice(11,19) + " UTC"
        }
        RowLayout {
            id: ticks
            visible: timeline.visible
            anchors { bottom: parent.bottom; left: parent.left; right: parent.right; margins: Tokens.space1 }
            Repeater {
                model: 3
                KitLabel {
                    required property int index
                    readonly property real utc: view.playback.rangeStart + index / 2 * (view.playback.rangeEnd - view.playback.rangeStart)
                    visible: index !== 1 || ticks.width >= Tokens.scaled(430)
                    Layout.fillWidth: true
                    horizontalAlignment: index === 0 ? Text.AlignLeft : index === 1 ? Text.AlignHCenter : Text.AlignRight
                    typeSize: Tokens.textCaption
                    color: Tokens.textOnVideo
                    text: new Date(utc).toISOString().slice(11, view.playback.rangeEnd - view.playback.rangeStart < 2000 ? 23 : 19)
                    wrapMode: Text.NoWrap
                    Accessible.ignored: true
                }
            }
        }
    }
}
