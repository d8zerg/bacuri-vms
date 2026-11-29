pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import Bacuri.Vms.Client.Ui
import org.freedesktop.gstreamer.Qt6GLVideoItem

KitPanel {
    id: panel
    required property Workspace workspace
    required property string site
    required property var marker
    required property var events
    required property string eventId
    required property bool viewing
    required property string feedState
    signal closeRequested
    signal selectEvent(string id)
    signal monitor(string point, string event, string site, bool live, var interval, string at)
    readonly property string point: marker?.point_id || ""
    property string mode: ""
    property string archiveState
    property string reason
    property var interval: ({})
    property string at
    padding: Tokens.space3
    function stop() {
        resolver.dismiss();
        archive.close();
        live.close();
        mode = "";
        archiveState = "";
        reason = "";
        at = "";
        interval = ({});
    }
    function preview(which) {
        stop();
        if (!viewing || !point)
            return;
        mode = which;
        if (which === "live")
            live.open(workspace, point, true);
        else if (eventId)
            resolver.archiveForPoint(eventId, point);
    }
    property string resumeMode
    onViewingChanged: {
        if (!viewing) {
            resumeMode = mode;
            stop();
        } else if (point && resumeMode) {
            const previous = resumeMode;
            resumeMode = "";
            preview(previous);
        }
    }
    AlertWork {
        id: resolver
        onArchiveReady: (point, span, stamp) => {
            if (!panel.viewing || panel.mode !== "archive" || point !== panel.point)
                return;
            panel.archiveState = "ready";
            panel.at = stamp;
            panel.interval = span;
            archive.openAt(panel.workspace, point, span, stamp);
        }
        onArchiveStatus: (state, cause) => {
            panel.archiveState = state;
            panel.reason = cause;
        }
        onInvalidated: panel.stop()
    }
    onSiteChanged: resolver.attach(workspace, site)
    Component.onCompleted: resolver.attach(workspace, site)
    Timer {
        interval: 2000
        repeat: true
        running: panel.viewing && panel.mode === "archive" && panel.archiveState === "pending_catalog"
        onTriggered: if (!resolver.busy)
            resolver.archiveForPoint(panel.eventId, panel.point)
    }
    contentItem: ColumnLayout {
        spacing: Tokens.space2
        RowLayout {
            Layout.fillWidth: true
            KitLabel {
                Layout.fillWidth: true
                font.weight: Font.DemiBold
                typeSize: Tokens.textPanelTitle
                textFormat: Text.PlainText
                text: panel.marker?.name || ""
            }
            KitButton {
                objectName: "mapClosePanel"
                symbol: "circle-x"
                text: qsTr("Close")
                onClicked: panel.closeRequested()
            }
        }
        KitLabel {
            id: orientation
            objectName: "mapOrientation"
            Layout.fillWidth: true
            secondary: true
            typeSize: Tokens.textControl
            readonly property var view: panel.marker?.view || ({})
            text: [({
                        fixed: qsTr("Fixed direction"),
                        live: qsTr("Current measurement"),
                        stale: qsTr("Stale measurement")
                    })[view.state] || qsTr("Direction unknown"), view.bearing !== undefined && qsTr("Bearing %1°").arg(Math.round(view.bearing)), view.hfov !== undefined && qsTr("Field of view %1°").arg(Math.round(view.hfov)), view.estimated && qsTr("Estimated"), view.observed_at && panel.workspace.alertTime(panel.site, view.observed_at)].filter(Boolean).join(" · ")
        }
        Flow {
            Layout.fillWidth: true
            spacing: Tokens.space1
            KitButton {
                objectName: "mapLive"
                text: qsTr("Live")
                symbol: "radio"
                display: AbstractButton.TextBesideIcon
                checked: panel.mode === "live"
                onClicked: panel.preview("live")
            }
            KitButton {
                objectName: "mapArchive"
                text: qsTr("Event recording")
                symbol: "archive"
                enabled: !!panel.eventId
                checked: panel.mode === "archive"
                onClicked: panel.preview("archive")
            }
            KitButton {
                objectName: "mapMonitor"
                text: qsTr("Open in monitoring")
                symbol: "monitor"
                onClicked: {
                    forceActiveFocus(Qt.OtherFocusReason);
                    panel.monitor(panel.point, panel.eventId, panel.site, panel.mode === "live" || !panel.eventId, panel.interval, panel.at);
                }
            }
        }
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(width * 9 / 16, Tokens.scaled(230))
            visible: panel.mode !== ""
            color: Tokens.video
            clip: true
            LivePreview {
                id: live
                objectName: "mapLivePlayer"
                anchors.fill: parent
                preferMain: false
                surface: GstGLQt6VideoItem {
                    parent: live
                    anchors.fill: parent
                    visible: live.ready
                }
            }
            ArchivePlayer {
                id: archive
                objectName: "mapArchivePlayer"
                anchors.fill: parent
                surface: GstGLQt6VideoItem {
                    parent: archive
                    anchors.fill: parent
                    visible: archive.playbackState === ArchivePlayer.Playing || archive.playbackState === ArchivePlayer.Paused
                }
            }
            KitLabel {
                objectName: "mapMediaStatus"
                anchors.centerIn: parent
                width: parent.width - 2 * Tokens.space2
                horizontalAlignment: Text.AlignHCenter
                color: Tokens.textOnVideo
                text: panel.mode === "live" ? (live.ready ? "" : live.point ? qsTr("Connecting to live video…") : qsTr("Live video unavailable")) : resolver.cause ? panel.workspace.describeError(resolver.cause) : panel.archiveState && panel.archiveState !== "ready" ? [AlertLabels.archive(panel.archiveState), AlertLabels.archive(panel.reason)].filter(Boolean).join(" · ") : archive.playbackState === ArchivePlayer.Unavailable ? archive.failure || qsTr("Recording unavailable") : archive.playbackState === ArchivePlayer.Loading || resolver.busy ? qsTr("Loading recording…") : ""
            }
            KitButton {
                anchors.bottom: parent.bottom
                anchors.left: parent.left
                anchors.margins: Tokens.space1
                visible: archive.playbackState === ArchivePlayer.Paused || archive.playbackState === ArchivePlayer.Playing || archive.playbackState === ArchivePlayer.Finished
                symbol: archive.playbackState === ArchivePlayer.Playing ? "pause" : "play"
                text: archive.playbackState === ArchivePlayer.Playing ? qsTr("Pause") : qsTr("Play")
                onClicked: archive.togglePlayback()
            }
        }
        KitLabel {
            font.weight: Font.DemiBold
            text: qsTr("Camera events")
        }
        KitLabel {
            visible: panel.feedState !== "online" || !panel.events.length
            secondary: true
            text: panel.feedState === "denied" ? qsTranslate("AlertPage", "Access denied") : panel.feedState === "reconnecting" ? qsTranslate("AlertPage", "Reconnecting to the alert feed") : panel.feedState !== "online" ? qsTranslate("AlertPage", "Loading alerts") : qsTr("No events")
        }
        ListView {
            id: list
            objectName: "mapEvents"
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(contentHeight, Tokens.scaled(176))
            visible: count > 0
            clip: true
            spacing: Tokens.space1
            model: panel.events
            ScrollBar.vertical: ScrollBar {}
            delegate: AlertListItem {
                id: eventTile
                required property var modelData
                objectName: "map-event-" + modelData.id
                selected: panel.eventId === modelData.id
                text: [modelData.type === "motion" ? qsTranslate("AlertPage", "Motion") : modelData.type, panel.workspace.alertTime(panel.site, modelData.observed_at), AlertLabels.state(modelData.work_state || "new")].filter(Boolean).join(" · ")
                Accessible.name: text
                onSelectionRequested: panel.selectEvent(modelData.id)
                onClicked: panel.selectEvent(modelData.id)
                contentItem: KitLabel {
                    text: eventTile.text
                    typeSize: Tokens.textControl
                }
            }
        }
        Item {
            Layout.fillHeight: true
        }
    }
}
