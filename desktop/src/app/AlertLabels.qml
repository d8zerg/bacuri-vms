pragma Singleton
import QtQml

QtObject {
    function state(s) {
        return ({new:qsTr("New"),in_progress:qsTr("In progress"),closed:qsTr("Closed")})[s] || s || ""
    }
    function action(a) {
        return ({claim:qsTr("Take ownership"),record_result:qsTr("Record result"),close:qsTr("Close alert"),
                 transfer:qsTr("Transfer"),defer:qsTr("Defer"),delegate:qsTr("Issue delegation"),revoke:qsTr("Revoke delegation"),export:qsTr("Export"),
                 camera_control:qsTr("Camera control"),recording_policy:qsTr("Recording policy"),
                 manual_recording:qsTr("Manual recording"),recording_storage:qsTr("Archive storage"),
                 node_acceleration:qsTr("Node acceleration"),archive_hold:qsTr("Archive protection"),
                 bookmark:qsTranslate("Shell", "Bookmark"),shift_sent:qsTranslate("ShiftPanel", "Shift handed over"),
                 shift_accepted:qsTranslate("ShiftPanel", "Shift accepted"),case_change:qsTr("Investigation case")})[a] || a || ""
    }
    function outcome(s) {
        return ({applied:qsTr("Applied"),denied:qsTr("Denied"),conflict:qsTr("Conflict"),
                 dispatched:qsTr("Sent"),unknown:qsTr("Unknown"),rejected:qsTr("Rejected")})[s] || s || ""
    }
    function archive(s) {
        return ({pending_catalog:qsTr("Waiting for the archive catalog"),uncertain_time:qsTr("Event time is uncertain"),
                 gap:qsTr("Recording gap at the event"),unavailable:qsTr("Recording unavailable"),
                 source_offline:qsTr("Source offline"),storage_failure:qsTr("Storage failure"),overload:qsTr("Overload"),
                 keyframe_interval:qsTr("Keyframe interval"),unknown_coverage:qsTr("Coverage unknown"),
                 media_offline:qsTr("Media offline"),corrupt:qsTr("Recording damaged"),outside_retention:qsTr("Outside retention")})[s] || s || ""
    }
}
