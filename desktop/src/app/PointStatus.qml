import QtQuick
import Bacuri.Vms.Client.Ui

StatusChip {
    required property string value
    required property bool recording
    readonly property bool unknown: !["online", "offline", "current", "delayed", "stopped"].includes(value)
    property string reason: ""
    readonly property string cause: ({source_offline:qsTr("Source offline"),storage_full:qsTr("Storage full"),
        no_policy:qsTr("No recording policy"),waiting_event:qsTr("Waiting for event"),outside_schedule:qsTr("Outside schedule"),
        waiting_manual:qsTr("Waiting for manual recording"),disabled:qsTr("Recording disabled"),unassigned:qsTr("No recorder assigned"),
        archive_pending:qsTr("Pending catalog"),recorder_unavailable:qsTr("Recorder unavailable")})[reason] || ""
    text: StatusText.describe(value,recording) + (cause ? " · " + cause : "")
    symbol: recording ? (value === "current" ? "hard-drive" : "archive-x")
         : value === "online" ? "link-2" : "unplug"
    severity: unknown ? StatusChip.Neutral : value === "offline" ? StatusChip.Critical
            : value === "delayed" || value === "stopped" ? StatusChip.Caution : StatusChip.Good
}
