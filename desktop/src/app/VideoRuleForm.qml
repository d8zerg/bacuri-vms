pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import Bacuri.Vms.Client.Ui

ColumnLayout {
    id: form
    required property Workspace workspace
    required property string point
    required property Item surface
    required property size frameSize
    required property var presets
    required property string frameLabel
    required property real referenceTime
    signal openHit(string at)
    property int tab: 0
    property string testedFrom
    property string testedUntil
    readonly property bool dirty: editor.dirty
    DiscardDialog { id: discard }
    readonly property var rule: editor.rule
    spacing: Tokens.space3
    VideoRuleEditor {
        id: editor
        objectName: "videoRuleEditor"
        Component.onCompleted: open(form.workspace, form.point)
    }
    GridLayout {
        Layout.fillWidth: true
        columns: form.width < Tokens.scaled(275) ? 1 : form.width < Tokens.scaled(445) ? 2 : 3
        AdminCheck {
            objectName: "ruleEnabled"
            text: qsTr("Rule enabled")
            enabled: !!editor.revision && !editor.busy
            checked: !!form.rule.enabled
            onClicked: editor.edit({enabled: checked})
        }
        KitLabel {
            Layout.fillWidth: true; Layout.minimumWidth: 0; visible: !!editor.revision || editor.busy; secondary: true
            Accessible.role: Accessible.StatusBar
            text: editor.busy ? qsTr("Waiting for site…") : editor.dirty ? qsTr("Unpublished changes") :
                editor.revision === "0" ? qsTr("Unpublished") : qsTr("Version %1").arg(editor.revision)
        }
        KitButton {
            objectName: "ruleSave"; primary: true
            display: AbstractButton.TextBesideIcon; text: qsTr("Publish")
            enabled: editor.canPublish
            onClicked: editor.save()
        }
    }
    KitLabel {
        Layout.fillWidth: true; visible: !!editor.error
        objectName: "ruleError"; Accessible.role: Accessible.AlertMessage
        color: editor.conflict ? Tokens.warning : Tokens.danger
        text: editor.conflict ? qsTr("A newer version is available. Your draft is still open.") : editor.error
    }
    KitButton {
        objectName: "ruleReload"; visible: editor.conflict || (!!editor.error && !editor.revision)
        enabled: !editor.busy; symbol: "rotate-cw"; display: AbstractButton.TextBesideIcon
        text: qsTr("Load published version"); onClicked: { if (editor.dirty) discard.confirm(() => editor.reload()); else editor.reload() }
    }
    KitSegmentedControl {
        objectName: "ruleTabs"; Layout.fillWidth: true; vertical: form.width < Tokens.scaled(300)
        label: qsTr("Video rule"); labels: [qsTr("Detector"), qsTr("Actions"), qsTr("Test")]
        currentIndex: form.tab; onSelected: index => form.tab = index
    }
    ColumnLayout {
        Layout.fillWidth: true; Layout.minimumWidth: 0; visible: form.tab === 0 && !!editor.revision; enabled: !editor.busy
        spacing: Tokens.space3
        KitChoice {
            objectName: "ruleSource"; Layout.fillWidth: true; Layout.minimumWidth: 0; label: qsTr("Event source"); symbol: "cctv"
            model: [{text:qsTr("Local motion detector"),value:"local"}, {text:qsTr("Camera event (ONVIF)"),value:"onvif"}]
            currentIndex: form.rule.source === "onvif" ? 1 : 0
            onActivated: index => editor.edit({source: model[index].value})
        }
        KitLabel { Layout.fillWidth: true; Layout.minimumWidth: 0; visible: form.rule.source === "local" && !!form.frameLabel; text: form.frameLabel; secondary: true; typeSize: Tokens.textCaption }
        RuleGeometry {
            visible: form.rule.source === "local"; Layout.fillWidth: true; Layout.minimumWidth: 0
            editor: editor; surface: form.surface; frameSize: form.frameSize
        }
        GridLayout {
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            columns: form.width < Tokens.scaled(320) ? 1 : 2
            visible: form.rule.source === "local"
            NumberSetting { keyName: "threshold"; label: qsTr("Motion threshold"); maximum: 255 }
            NumberSetting { keyName: "min_cells"; label: qsTr("Minimum cells"); maximum: 192 }
        }
    }
    component NumberSetting: ColumnLayout {
        id: setting
        required property string keyName
        required property string label
        required property int maximum
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        KitLabel { text: setting.label; Layout.fillWidth: true; Layout.minimumWidth: 0; secondary: true }
        SpinBox {
            objectName: "rule-" + setting.keyName; Layout.fillWidth: true
            palette.base: Tokens.surface; palette.text: Tokens.ink
            palette.button: Tokens.raised; palette.buttonText: Tokens.ink
            palette.highlight: Tokens.actionFill; palette.highlightedText: Tokens.textOnAction
            Accessible.name: setting.label; from: 1; to: setting.maximum; editable: true
            value: Number(form.rule[setting.keyName] || 1)
            onValueModified: editor.edit({[setting.keyName]: value})
        }
    }
    ColumnLayout {
        visible: form.tab === 1 && !!editor.revision; Layout.fillWidth: true; enabled: !editor.busy
        spacing: Tokens.space2
        GridLayout {
            columns: form.width < Tokens.scaled(270) ? 1 : 2
            AdminCheck { text: qsTr("Record video"); checked: !!form.rule.record; onClicked: editor.edit({record: checked}) }
            AdminCheck { text: qsTr("Raise alarm"); checked: !!form.rule.notify; onClicked: editor.edit({notify: checked}) }
        }
        KitLabel {
            Layout.fillWidth: true; color: Tokens.danger
            visible: !editor.hasAction
            text: qsTr("Select a reaction to publish the rule.")
        }
        KitChoice {
            Layout.fillWidth: true; label: qsTr("PTZ preset"); symbol: "move"
            model: {
                const rows = [{text:qsTr("No PTZ command"),value:""}].concat(form.presets.map(p => ({text:p.label, value:p.target})))
                if (form.rule.preset && !rows.some(p => p.value === form.rule.preset))
                    rows.push({text:qsTr("Unavailable preset · %1").arg(form.rule.preset),value:form.rule.preset})
                return rows
            }
            currentIndex: Math.max(0, model.findIndex(p => p.value === form.rule.preset))
            onActivated: editor.edit({preset: currentValue})
        }
        NumberSetting { keyName: "cooldown"; label: qsTr("Minimum interval between alarms (s)"); maximum: 3600 }
        KitLabel { text: qsTr("Schedule time zone"); secondary: true }
        KitField {
            Layout.fillWidth: true; label: qsTr("Schedule time zone"); text: form.rule.zone || ""; maximumLength: 96
            onTextEdited: editor.edit({zone: text})
        }
        KitLabel { text: (form.rule.schedule || []).length ? qsTr("Active periods") : qsTr("Active all week"); secondary: true }
        Repeater {
            model: (form.rule.schedule || []).length
            delegate: RowLayout {
                id: period
                required property int index
                readonly property var periodValue: form.rule.schedule?.[index] || ({})
                Layout.fillWidth: true
                KitLabel {
                    Layout.fillWidth: true
                    text: Qt.locale().dayName((period.periodValue.day || 1) % 7, Locale.ShortFormat) + "  " + form.clock(period.periodValue.start || 0) + " - " + form.clock(period.periodValue.end || 0) + (period.periodValue.end < period.periodValue.start ? " · " + qsTr("Next day") : "")
                }
                KitButton {
                    symbol: "minus"; text: qsTr("Remove period")
                    onClicked: editor.edit({schedule:form.rule.schedule.filter((v,i) => i !== period.index)})
                }
            }
        }
        GridLayout {
            Layout.fillWidth: true; columns: form.width < Tokens.scaled(350) ? 3 : 4
            KitChoice {
                Layout.columnSpan: parent.columns === 3 ? 3 : 1
                id: day; Layout.fillWidth: true; Layout.minimumWidth: 0; label: qsTr("Day of week"); symbol: "clock"
                model: Array.from({length:7}, (_, i) => ({text:Qt.locale().dayName(i === 6 ? 0 : i+1, Locale.ShortFormat),value:i+1}))
            }
            KitField { id: begin; objectName: "rulePeriodStart"; Layout.preferredWidth: Tokens.scaled(72); label: qsTr("Start time"); text: "09:00"; maximumLength: 5 }
            KitField { id: finish; objectName: "rulePeriodEnd"; Layout.preferredWidth: Tokens.scaled(72); label: qsTr("End time"); text: "18:00"; maximumLength: 5 }
            KitButton {
                objectName: "addRulePeriod"; symbol: "plus"; text: qsTr("Add period")
                enabled: (form.rule.schedule || []).length < 56 && form.minutes(begin.text) >= 0
                    && form.minutes(begin.text) < 1440 && form.endMinute(finish.text) > 0
                    && form.endMinute(finish.text) !== form.minutes(begin.text)
                    && !(form.rule.schedule || []).some(p => p.day === day.currentValue && p.start === form.minutes(begin.text) && p.end === form.endMinute(finish.text))
                onClicked: editor.edit({schedule:form.rule.schedule.concat([{day: day.currentValue, start:form.minutes(begin.text), end:form.endMinute(finish.text)}])})
            }
        }
    }
    function clock(n) { return String(Math.floor(n/60)).padStart(2,"0") + ":" + String(n%60).padStart(2,"0") }
    function endMinute(t) { return t === "00:00" ? 1440 : minutes(t) }
    function minutes(t) {
        if (t === "24:00") return 1440
        return /^([01]\d|2[0-3]):[0-5]\d$/.test(t) ? Number(t.slice(0,2))*60 + Number(t.slice(3)) : -1
    }
    ColumnLayout {
        visible: form.tab === 2 && !!editor.revision; Layout.fillWidth: true
        spacing: Tokens.space2
        KitLabel { text: qsTr("Start (UTC)"); secondary: true }
        UtcField { id: from; objectName: "ruleTrialFrom"; Layout.fillWidth: true; enabled: !editor.busy
            label: qsTr("Start (UTC)"); text: display(new Date(form.referenceTime - 60000).toISOString()) }
        KitLabel { text: qsTr("End (UTC)"); secondary: true }
        UtcField { id: until; objectName: "ruleTrialUntil"; Layout.fillWidth: true; enabled: !editor.busy
            label: qsTr("End (UTC)"); text: display(new Date(form.referenceTime + 60000).toISOString()) }
        KitLabel {
            Layout.fillWidth: true
            visible: !from.utc || !until.utc || from.orderKey >= until.orderKey
            color: Tokens.danger
            text: !from.utc || !until.utc ? qsTr("Enter the UTC time as YYYY-MM-DD HH:MM.") : qsTr("End must be later than start.")
        }
        KitButton {
            objectName: "ruleTrialRun"; symbol: "play"; display: AbstractButton.TextBesideIcon; text: qsTr("Test interval")
            enabled: !editor.busy && !!from.utc && !!until.utc && from.orderKey < until.orderKey
            onClicked: { form.testedFrom = from.text; form.testedUntil = until.text; editor.simulate(from.utc, until.utc) }
        }
        ColumnLayout {
            visible: editor.trial.complete !== undefined && from.text === form.testedFrom && until.text === form.testedUntil
            Layout.fillWidth: true
            KitLabel { objectName: "ruleHitCount"; text: qsTr("Matches: %1").arg(editor.trial.hits?.length || 0) }
            KitLabel { visible: editor.trial.complete === false; color: Tokens.warning; font.bold: true
                Accessible.role: Accessible.StatusBar; text: qsTr("Partial coverage") }
            ListView {
                id: hits
                Layout.fillWidth: true; Layout.preferredHeight: Math.min(contentHeight, Tokens.scaled(220))
                clip: true; model: editor.trial.hits || []
                delegate: KitButton {
                    required property string modelData
                    objectName: "ruleHit-" + modelData
                    width: hits.width; text: from.display(modelData) + " UTC"; symbol: "archive"; display: AbstractButton.TextBesideIcon
                    onClicked: form.openHit(modelData)
                }
            }
        }
    }
}
