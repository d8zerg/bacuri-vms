pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import Bacuri.Vms.Client.Ui

ColumnLayout {
    id: form
    required property Workspace workspace
    required property string site
    readonly property bool editing: editor.visible
    property bool groupMode: false
    property string selectedId
    property var draft: ({})
    readonly property var points: admin.data.points || []
    readonly property var groups: admin.data["resource-groups"] || []
    readonly property var records: admin.data["recording-policies"] || ({})
    readonly property var direct: (records.policies || []).find(p => p.scope === (groupMode ? "group" : "point") && p.target === targetId)
    readonly property var targets: groupMode ? groups : points
    readonly property string targetId: (targets.find(t => t.id === selectedId) || targets[0])?.id || ""
    readonly property var group: groups.find(g => g.id === targetId)
    readonly property var affected: groupMode ? points.filter(p => group?.points.includes(p.id)) : points.filter(p => p.id === targetId)
    readonly property string zone: workspace.siteTimeZone(site)
    readonly property var defaults: ({continuous:true,manual:false,event:false,audio:false,pre:5,post:10,days:null,zone:"UTC",schedule:[]})
    function modes(rule) {
        return [rule.continuous && qsTr("Continuous"), rule.manual && qsTr("Manual"), rule.event && qsTr("Event"), rule.schedule?.length && qsTr("Schedule")].filter(Boolean).join(" · ") || qsTr("Disabled")
    }
    function state(id) {
        const vol = admin.data["storage/volumes"]?.volume
        const code = !vol ? "offline" : vol.state === "recording_stopped" ? vol.state : vol.point_states?.[id]
        return ({unbound:qsTr("No camera bound"),source_offline:qsTr("Source offline"),awaiting_policy:qsTr("Waiting for policy"),
                 selected:qsTr("Recording"),waiting_event:qsTr("Waiting for event"),outside_schedule:qsTr("Outside schedule"),
                 waiting_manual:qsTr("Waiting for manual start"),disabled:qsTr("Disabled"),recording_stopped:qsTr("Recording stopped"),
                 offline:qsTr("Recorder unavailable")})[code] || qsTr("No recorder observation")
    }
    function show(policy) {
        draft = policy
        editor.showFrom(edit)
    }
    SiteAdministration {
        id: admin; objectName: "recordingAdministration"
        onPolicyReady: policy => form.show(policy)
        onSaved: editor.close()
        onLoaded: if (editor.visible) editor.close()
    }
    Timer {
        interval: 5000; repeat: true
        running: !editor.visible && !admin.cause && form.affected.length > 0
        onTriggered: admin.refreshRecorder()
    }
    Component.onCompleted: admin.open(workspace,site,"recording","")
    Flow {
        Layout.fillWidth: true; spacing: Tokens.space2
        KitSegmentedControl {
            vertical: form.width < Tokens.scaled(240)
            width: Math.min(parent.width, implicitWidth)
            objectName: "recordingScope"; label: qsTr("Policy scope"); labels: [qsTr("Camera"),qsTr("Group")]
            compact: true; currentIndex: form.groupMode ? 1 : 0
            onSelected: i => { form.selectedId = ""; form.groupMode = i === 1 }
        }
        KitChoice {
            visible: form.targets.length > 0; width: Math.min(parent.width,Tokens.scaled(235))
            label: qsTr("Policy target"); symbol: form.groupMode ? "users-round" : "cctv"
            model: form.targets.map(t => ({text:t.name,value:t.id}))
            currentIndex: model.findIndex(t => t.value === form.targetId)
            onActivated: form.selectedId = currentValue
        }
        KitButton {
            id: edit; objectName: "editRecordingPolicy"; text: qsTr("Edit policy"); symbol: "pencil"
            enabled: admin.editable && !!form.targetId
            onClicked: {
                if (form.direct) admin.readPolicy(form.direct.id)
                else form.show({id:admin.newId(),scope:form.groupMode ? "group" : "point",target:form.targetId,
                    revision:"0",priority:50,rule:form.records.effective?.[form.targetId]?.rule || Object.assign({},form.defaults,{zone:form.zone || "UTC"})})
            }
        }
        KitButton { text: qsTr("Refresh"); symbol: "rotate-cw"; enabled: !admin.busy; onClicked: admin.reload() }
    }
    KitLabel { visible: !!admin.cause; text: visible ? form.workspace.describeError(admin.cause) : ""; Accessible.role: Accessible.AlertMessage }
    KitLabel { text: qsTr("Site time zone · %1").arg(form.zone || qsTr("Unknown")); secondary: true }
    KitLabel { visible: !form.targetId && admin.editable; text: form.groupMode ? qsTr("No camera groups") : qsTr("No observation points") }
    KitLabel { visible: form.groupMode && !!form.targetId; font.bold: true; text: form.direct ? form.modes(form.direct.rule) : qsTr("No group policy") }
    Repeater {
        model: form.affected
        delegate: ColumnLayout {
            id: entry; required property var modelData
            readonly property var effective: form.records.effective?.[modelData.id]
            readonly property var rule: effective?.rule || form.defaults
            readonly property var origin: (form.records.policies || []).find(p => p.id === effective?.id)
            Layout.fillWidth: true
            RowLayout {
                Layout.fillWidth: true
                KitLabel { Layout.fillWidth: true; font.bold: true; text: entry.modelData.name; textFormat: Text.PlainText }
                KitLabel { text: form.state(entry.modelData.id) }
            }
            KitLabel {
                Layout.fillWidth: true; secondary: true
                text: [form.modes(entry.rule),entry.rule.audio ? qsTr("With audio") : qsTr("Without audio"),
                       entry.rule.event && qsTr("%1 s before / %2 s after").arg(entry.rule.pre).arg(entry.rule.post),
                       entry.rule.schedule?.length && entry.rule.zone,
                       entry.origin?.scope === "group" && form.groups.find(g => g.id === entry.origin.target)?.name].filter(Boolean).join(" · ")
            }
        }
    }
    AdminDrawer {
        id: editor; title: qsTr("Recording policy") + " · " + (form.targets.find(t => t.id === form.targetId)?.name || ""); controller: admin; workspace: form.workspace; preferredWidth: 560
        body: Component { RecordingEditor { controller: admin; policy: form.draft } }
    }
}
