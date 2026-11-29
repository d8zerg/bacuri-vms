pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import Bacuri.Vms.Client.Ui

ColumnLayout {
    id: form
    required property SiteAdministration controller
    required property var policy
    property var windows: policy.rule.schedule.slice()
    property var daySelection: []
    property var editingPeriod: null
    property bool confirming: false
    readonly property var week: [qsTr("Mon"),qsTr("Tue"),qsTr("Wed"),qsTr("Thu"),qsTr("Fri"),qsTr("Sat"),qsTr("Sun")]
    function clockText(value) { return String(Math.floor(value/60)).padStart(2,"0") + ":" + String(value%60).padStart(2,"0") }
    function minutes(text) { const parts = text.split(":"); return Number(parts[0])*60 + Number(parts[1]) }
    function periods() {
        const groups = []
        for (const w of windows) {
            let p = groups.find(p => p.start === w.start && p.end === w.end)
            if (!p) { p = {start:w.start,end:w.end,days:[]}; groups.push(p) }
            p.days.push(w.day)
        }
        return groups
    }
    component NumberField: ColumnLayout {
        id: box
        property alias label: input.label
        property alias text: input.text
        property alias low: range.bottom
        property alias high: range.top
        property alias valid: input.acceptableInput
        property alias placeholder: input.placeholderText
        KitLabel { text: box.label; typeSize: Tokens.textCaption }
        KitField {
            id: input; label: ""; Layout.preferredWidth: Tokens.scaled(95)
            validator: IntValidator { id: range }
        }
    }
    Flow {
        Layout.fillWidth: true; spacing: Tokens.space2
        AdminCheck { id: continuous; objectName: "policyContinuous"; text: qsTr("Continuous"); checked: form.policy.rule.continuous }
        AdminCheck { id: manual; text: qsTr("Manual"); checked: form.policy.rule.manual }
        AdminCheck { id: eventMode; objectName: "policyEvent"; text: qsTr("Event"); checked: form.policy.rule.event }
        AdminCheck { id: audio; objectName: "policyAudio"; text: qsTr("Audio"); checked: form.policy.rule.audio }
    }
    Flow {
        Layout.fillWidth: true; spacing: Tokens.space3
        NumberField { id: pre; visible: eventMode.checked; label: qsTr("Before event (s)"); low: 0; high: 30; text: String(form.policy.rule.pre) }
        NumberField { id: post; visible: eventMode.checked; label: qsTr("After event (s)"); low: 1; high: 300; text: String(form.policy.rule.post) }
        NumberField { id: priority; visible: form.policy.scope === "group"; label: qsTr("Priority"); low: 0; high: 100; text: String(form.policy.priority) }
        NumberField { id: retention; label: qsTr("Retention (days)"); low: 1; high: 36500; text: String(form.policy.rule.days ?? ""); placeholder: qsTr("Site default") }
    }
    AdminDisclosure { id: schedule; objectName: "policySchedule"; text: qsTr("Weekly schedule (%1)").arg(form.windows.length); checked: form.windows.length > 0 }
    ColumnLayout {
        visible: schedule.checked; Layout.fillWidth: true
        KitLabel { text: zone.label }
        KitField { id: zone; label: qsTr("Schedule time zone"); objectName: "policyZone"; text: form.policy.rule.zone; maximumLength: 96 }
        Repeater {
            model: form.periods()
            delegate: RowLayout {
                id: period; required property var modelData; Layout.fillWidth: true
                KitLabel { Layout.fillWidth: true; text: period.modelData.days.map(d => form.week[d-1]).join(", ") + "  " + form.clockText(period.modelData.start) + " - " + form.clockText(period.modelData.end) }
                KitButton {
                    objectName: "editInterval-" + period.modelData.start; text: qsTr("Edit interval"); symbol: "pencil"
                    onClicked: {
                        form.editingPeriod = period.modelData
                        form.daySelection = period.modelData.days.slice()
                        start.text = form.clockText(period.modelData.start)
                        end.text = form.clockText(period.modelData.end)
                    }
                }
                KitButton { enabled: !form.editingPeriod; symbol: "circle-x"; text: qsTr("Remove interval"); onClicked: form.windows = form.windows.filter(w => w.start !== period.modelData.start || w.end !== period.modelData.end) }
            }
        }
        Flow {
            Layout.fillWidth: true; spacing: Tokens.space1
            Repeater {
                model: form.week
                delegate: KitButton {
                    checkable: true; horizontalPadding: Tokens.space2
                    required property int index; required property string modelData; text: modelData; objectName: "scheduleDay" + index
                    checked: form.daySelection.includes(index+1)
                    onToggled: form.daySelection = checked ? form.daySelection.concat([index+1]) : form.daySelection.filter(d => d !== index+1)
                }
            }
        }
        Flow {
            Layout.fillWidth: true; spacing: Tokens.space2
            KitField { id: start; label: qsTr("Start time"); objectName: "scheduleStart"; text: "09:00"; width: Tokens.scaled(85); validator: RegularExpressionValidator { regularExpression: /([01][0-9]|2[0-3]):[0-5][0-9]/ } }
            KitField { id: end; label: qsTr("End time"); objectName: "scheduleEnd"; text: "18:00"; width: Tokens.scaled(85); validator: RegularExpressionValidator { regularExpression: /(([01][0-9]|2[0-3]):[0-5][0-9]|24:00)/ } }
            KitButton {
                objectName: "addScheduleInterval"; text: form.editingPeriod ? qsTr("Update interval") : qsTr("Add interval")
                enabled: start.acceptableInput && end.acceptableInput && form.minutes(start.text) !== (form.minutes(end.text) || 1440) && form.daySelection.length > 0 && form.windows.length - (form.editingPeriod?.days.length || 0) + form.daySelection.length <= 56
                onClicked: {
                    const a = form.minutes(start.text), b = form.minutes(end.text) || 1440
                    const old = form.editingPeriod
                    const kept = form.windows.filter(w => !old || w.start !== old.start || w.end !== old.end)
                    const rows = form.daySelection.filter(d => !kept.some(w => w.day === d && w.start === a && w.end === b))
                    form.windows = kept.concat(rows.map(day => ({day:day,start:a,end:b})))
                    form.editingPeriod = null
                    form.daySelection = []
                }
            }
            KitButton {
                visible: !!form.editingPeriod; symbol: "circle-x"; text: qsTr("Cancel")
                onClicked: { form.editingPeriod = null; form.daySelection = [] }
            }
        }
    }
    Flow {
        Layout.fillWidth: true; spacing: Tokens.space2
        KitButton {
            objectName: "saveRecordingPolicy"; text: qsTr("Save policy")
            enabled: form.controller.editable && zone.text.trim() && priority.valid && (!eventMode.checked || (pre.valid && post.valid)) && (!retention.text || retention.valid) && !form.daySelection.length && !form.editingPeriod
            onClicked: form.controller.save("policy",form.policy.id,{
                scope:form.policy.scope,target:form.policy.target,priority:Number(priority.text),revision:form.policy.revision,
                rule:{continuous:continuous.checked,manual:manual.checked,event:eventMode.checked,audio:audio.checked,
                    zone:zone.text.trim(),schedule:form.windows,pre:eventMode.checked ? Number(pre.text) : form.policy.rule.pre,
                    post:eventMode.checked ? Number(post.text) : form.policy.rule.post,days:retention.text ? Number(retention.text) : null}})
        }
        KitButton {
            visible: form.policy.revision !== "0"; enabled: form.controller.editable; objectName: "deleteRecordingPolicy"
            text: form.confirming ? qsTr("Confirm deletion") : qsTr("Delete policy")
            onClicked: { if (form.confirming) form.controller.save("removePolicy",form.policy.id,{revision:form.policy.revision}); else form.confirming = true }
        }
    }
}
