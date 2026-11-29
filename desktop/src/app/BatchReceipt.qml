pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import Bacuri.Vms.Client.Ui

ColumnLayout {
    id: detail
    required property var row
    required property var points
    required property string statusText
    signal rollback()
    function pointName(id) { return points.find(p => p.id === id)?.name || id || qsTr("New point") }
    readonly property var changes: [
        [qsTr("Camera name"), row.before?.name, row.after?.name],
        [qsTr("Observation point"), pointName(row.before?.point_id),pointName(row.current?.point_id || row.after?.point_id)],
        [qsTr("Recording stream"), row.before?.main_url, row.after?.main_url],
        [qsTr("Live stream"), row.before?.secondary_url, row.after?.secondary_url],
        [qsTr("Brightness"), row.image?.value, row.brightness]
    ].filter(pair => pair[2] != null && pair[1] !== pair[2])
    component Cell: KitLabel { Layout.fillWidth: true; Layout.minimumWidth: 0; textFormat: Text.PlainText; wrapMode: Text.WrapAnywhere }
    component Fact: ColumnLayout {
        id: fact
        required property string label
        required property string value
        spacing: 0
        KitLabel { text: fact.label; secondary: true; typeSize: Tokens.textCaption }
        KitLabel { text: fact.value; textFormat: Text.PlainText; font.bold: true }
    }
    KitLabel { font.bold: true; text: detail.row.after?.name || ""; textFormat: Text.PlainText }
    Cell { text: detail.statusText }
    KitLabel { visible: !!detail.row.template; secondary: true; text: detail.row.template ? qsTr("Template · %1 (v%2)").arg(detail.row.template.name).arg(detail.row.template.revision) : ""; textFormat: Text.PlainText }
    KitPanel {
        visible: detail.changes.length > 0; Layout.fillWidth: true; padding: Tokens.space2
        ColumnLayout {
            width: parent.width; spacing: Tokens.space2
            RowLayout {
                Layout.fillWidth: true
                Cell { Layout.preferredWidth: 1; secondary: true; text: qsTr("Before") }
                Cell { Layout.preferredWidth: 1; secondary: true; text: qsTr("After") }
            }
            Repeater {
                model: detail.changes
                delegate: ColumnLayout {
                    id: entry; required property var modelData; Layout.fillWidth: true; spacing: Tokens.space1
                    Cell { text: entry.modelData[0]; font.bold: true; typeSize: Tokens.textControl }
                    RowLayout {
                        Layout.fillWidth: true
                        Cell { Layout.preferredWidth: 1; Layout.alignment: Qt.AlignTop; text: String(entry.modelData[1] ?? ""); secondary: true; typeSize: Tokens.textControl }
                        Cell { Layout.preferredWidth: 1; Layout.alignment: Qt.AlignTop; text: String(entry.modelData[2]); typeSize: Tokens.textControl }
                    }
                }
            }
        }
    }
    Flow {
        Layout.fillWidth: true; spacing: Tokens.space3
        Repeater {
            model: [[qsTr("Original revision"),detail.row.expected_revision],[qsTr("Saved revision"),detail.row.revision],
                    [qsTr("Current revision"),detail.row.current?.desired_revision],[qsTr("Recorder revision"),detail.row.current?.applied_revision]].filter(p => p[1] != null)
            delegate: Fact { required property var modelData; label: modelData[0]; value: String(modelData[1]) }
        }
    }
    AdminDisclosure { id: device; text: qsTr("Device details") }
    ColumnLayout {
        visible: device.checked; Layout.fillWidth: true
        Cell { text: [detail.row.camera?.manufacturer,detail.row.camera?.model,detail.row.camera?.channel_token,detail.row.camera?.firmware,detail.row.camera?.serial].filter(Boolean).join(" · ") }
        Cell { text: [detail.row.camera?.ptz && "PTZ",detail.row.camera?.events && qsTr("Events"),detail.row.image && qsTr("Brightness")].filter(Boolean).join(" · ") }
        Cell { visible: detail.row.observed_brightness != null; text: qsTr("Observed brightness · %1").arg(detail.row.observed_brightness ?? "") }
    }
    KitButton {
        visible: !!detail.row.canRollback; objectName: "rollbackChannel"
        text: detail.row.state === "prepared" ? qsTr("Cancel channel change") : qsTr("Roll back channel")
        onClicked: detail.rollback()
    }
}
