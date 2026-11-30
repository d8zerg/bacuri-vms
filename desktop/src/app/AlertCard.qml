pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import Bacuri.Vms.Client.Settings
import QtQuick.Layouts
import Bacuri.Vms.Client.Ui

ColumnLayout {
    id: card
    required property AlertWork controller
    required property Workspace workspace
    required property string site
    required property string archiveNotice
    property alias archiveButton: archiveLink
    property bool taskCard: false
    signal taskRequested(string id)
    signal journalRequested()
    signal exportRequested(string point, var interval, string alert)
    function startExport() {
        const id = details.alert_id
        const entry = workspace.alertFeed(site).find(row => row.id === id && row.point_id === details.point_id)
        if (entry?.archive_interval)
            exportRequested(entry.point_id, entry.archive_interval, id)
        else
            controller.exportInterval()
    }
    readonly property var details: controller.card
    readonly property var actions: details.actions || []
    property string observedAt
    function updateTime() {
        const entry = details?.alert_id && workspace?.alertFeed(site).find(row => row.id === details.alert_id && row.point_id === details.point_id)
        observedAt = entry?.observed_at ? workspace.alertTime(site, entry.observed_at) : ""
    }
    Connections {
        target: card.workspace
        function onAlertSnapshotChanged(scope) { if (scope === card.site) card.updateTime() }
    }
    property bool exportAllowed: false
    function updateExportAccess() { exportAllowed = !!workspace?.points.lookup(details?.point_id || "")?.can_export }
    Component.onCompleted: { updateExportAccess(); updateTime() }
    onDetailsChanged: { updateExportAccess(); updateTime() }
    Connections {
        target: card.controller
        property string previous
        function onChanged() {
            if (previous !== card.controller.alert) {
                previous = card.controller.alert
                note.clear()
                card.noteVersion = -1
                recipient.selectedId = ""
            }
        }
    }
    Connections {
        target: card.workspace.points
        function onRevised() { card.updateExportAccess() }
    }
    property int noteVersion: -1
    readonly property bool ready: !!details.alert_id && !controller.busy
    component Line: KitLabel { Layout.fillWidth: true; Layout.minimumWidth: 0; textFormat: Text.PlainText }
    Connections {
        target: card.controller
        function onExportReady(point, interval, alert) { card.exportRequested(point, interval, alert) }
        function onActionDone(action) {
            note.clear()
            card.noteVersion = -1
            if (action === "claim" && Preferences.taskMode && !card.taskCard && card.workspace.supportsCapability(card.site, "alert_tasks"))
                card.taskRequested(card.controller.alert)
        }
    }
    Line { visible: !!card.controller.cause; text: visible ? card.workspace.describeError(card.controller.cause) : ""; color: Tokens.danger; Accessible.role: Accessible.AlertMessage }
    Line { visible: !card.details.alert_id && card.controller.busy; text: qsTr("Loading alert") }
    KitButton { visible: !!card.controller.cause; enabled: !card.controller.busy; text: qsTr("Refresh"); symbol: "rotate-cw"; onClicked: card.controller.refresh() }
    ColumnLayout {
        visible: !!card.details.alert_id; Layout.fillWidth: true; spacing: Tokens.space2
        Line { font.bold: true; text: card.workspace.points.lookupAt(card.details.point_id || "", card.workspace.points.version).name || ""; typeSize: Tokens.textPanelTitle }
        Line { visible: !!card.observedAt; text: card.observedAt; secondary: true }
        Line { text: [card.details.priority === "critical" && qsTranslate("SiteAdministrationPage", "Critical priority"), AlertLabels.state(card.details.state),card.details.owner].filter(Boolean).join(" · ") }
        Line {
            objectName: "alertRuleVersion"
            visible: !!card.details.rule
            text: visible ? qsTr("Rule %1 · %2 · Binding %3").arg(card.details.rule.revision)
                .arg(card.details.rule.source === "local" ? qsTranslate("VideoRuleForm", "Local motion detector") : "ONVIF")
                .arg(card.details.rule.binding) : ""
        }
        Line { visible: !!card.details.procedure; text: card.details.procedure || "" }
        Line { visible: !!card.details.result; text: qsTr("Result: %1").arg(card.details.result || "") }
        Flow {
            Layout.fillWidth: true; spacing: Tokens.space2
            KitButton { objectName: "claimAlert"; visible: card.actions.includes("claim"); enabled: card.ready && !card.controller.retryPending; primary: true; text: AlertLabels.action("claim"); onClicked: card.controller.apply("claim", qsTr("Taken for review"), card.details.version) }
            KitButton {
                objectName: "resumeAlertTask"; text: qsTr("Open task"); symbol: "bell-ring"
                visible: !card.taskCard && Preferences.taskMode && card.actions.includes("defer")
                onClicked: card.taskRequested(card.controller.alert)
            }
            KitButton { visible: !card.taskCard; id: archiveLink; objectName: "alertArchive"; text: qsTr("Event recording"); symbol: "archive"; display: AbstractButton.TextBesideIcon; enabled: card.ready; onClicked: card.controller.archive() }
            KitButton {
                objectName: "alertExport"; text: qsTranslate("Shell", "Export interval"); symbol: "file-down"
                visible: !card.taskCard && card.exportAllowed
                enabled: card.ready; onClicked: card.startExport()
            }
            KitButton { visible: !card.taskCard; objectName: "alertJournalLink"; text: qsTr("Journal for this alert"); symbol: "clipboard-list"; enabled: card.ready; onClicked: card.journalRequested() }
        }
        Line { visible: !!card.archiveNotice; text: card.archiveNotice }
        KitField {
            id: note; objectName: "alertNote"; Layout.fillWidth: true
            visible: card.actions.includes("record_result") || card.actions.includes("close") || !!text
            enabled: !card.controller.retryPending; characterLimit: 1024
            label: qsTr("Result or reason"); placeholderText: label
            onTextEdited: if (card.noteVersion < 0 || !text) card.noteVersion = text ? card.details.version : -1
        }
        KitButton {
            visible: !!note.text && card.noteVersion >= 0 && card.noteVersion !== card.details.version && !card.controller.retryPending
            text: qsTr("Use updated version"); enabled: card.ready
            onClicked: card.noteVersion = card.details.version
        }
        KitChoice {
            id: recipient; objectName: "alertRecipient"; symbol: "users-round"; label: qsTr("Recipient")
            property string selectedId
            visible: card.actions.includes("transfer") && count > 1
            model: [{text:label, value:""}].concat((card.details.recipients || []).map(r => ({text:r.name, value:r.id})))
            currentIndex: Math.max(0, model.findIndex(r => r.value === selectedId))
            onActivated: selectedId = currentValue
        }
        Flow {
            visible: note.visible || card.controller.retryPending
            Layout.fillWidth: true; spacing: Tokens.space2
            KitButton {
                objectName: "falseRuleAlarm"; text: qsTr("Mark as false alarm")
                visible: !!card.details.rule && card.actions.includes("record_result") && !["False alarm", "Ложная тревога"].includes(card.details.result)
                enabled: card.ready && !card.controller.retryPending && !note.text.trim()
                onClicked: card.controller.apply("record_result", qsTr("False alarm"), card.details.version)
            }
            Repeater {
                model: ["record_result","close","defer","transfer"]
                delegate: KitButton {
                    required property string modelData; text: AlertLabels.action(modelData); objectName: "alert-" + modelData
                    visible: card.actions.includes(modelData) && (modelData !== "transfer" || recipient.count > 1); enabled: (modelData !== "transfer" || !!recipient.currentValue) && card.ready && !card.controller.retryPending && !!note.text.trim() && (card.noteVersion < 0 || card.noteVersion === card.details.version)
                    onClicked: card.controller.apply(modelData,note.text,card.noteVersion >= 0 ? card.noteVersion : card.details.version, modelData === "transfer" ? recipient.currentValue : "")
                }
            }
            KitButton { visible: card.controller.retryPending; text: qsTr("Retry sending"); enabled: card.ready; onClicked: card.controller.retry() }
        }
        AdminDisclosure { id: history; text: qsTr("History (%1)").arg(card.details.history?.length || 0); visible: (card.details.history?.length || 0) > 0 }
        Repeater {
            model: history.checked ? card.details.history || [] : []
            delegate: Line {
                required property var modelData
                text: [card.workspace.alertTime(card.site,modelData.recorded_at), modelData.initiator, AlertLabels.action(modelData.action),
                       AlertLabels.outcome(modelData.outcome), modelData.reason].filter(Boolean).join(" · ")
            }
        }
        AdminDisclosure { visible: !card.taskCard; id: delegations; objectName: "alertDelegations"; text: qsTr("Delegations (%1)").arg(card.details.delegations?.length || 0); onToggled: if (!checked) card.controller.conceal() }
        ColumnLayout {
            visible: delegations.checked; Layout.fillWidth: true
            Repeater {
                model: card.details.delegations || []
                delegate: RowLayout {
                    id: grant; required property var modelData; Layout.fillWidth: true
                    Line { text: [grant.modelData.service,AlertLabels.action(grant.modelData.action),card.workspace.alertTime(card.site,grant.modelData.expires_at)].join(" · ") }
                    KitButton { objectName: "revoke-" + grant.modelData.id; text: AlertLabels.action("revoke"); enabled: card.ready; onClicked: card.controller.revoke(grant.modelData.id) }
                }
            }
            Flow {
                Layout.fillWidth: true; spacing: Tokens.space2
                KitField { id: service; objectName: "delegationService"; width: Tokens.scaled(160); label: qsTr("Service"); placeholderText: label; characterLimit: 128 }
                KitChoice {
                    id: action; objectName: "delegationAction"; label: qsTr("Permitted action"); symbol: "key-round"
                    model: ["claim","record_result","close"].map(a => ({text:AlertLabels.action(a),value:a}))
                }
            }
            GridLayout {
                id: delegation
                Layout.fillWidth: true
                columns: width >= Tokens.scaled(420) ? 3 : 2
                columnSpacing: Tokens.space2
                rowSpacing: Tokens.space1
                KitLabel { text: minutes.label; Layout.minimumWidth: 0; Layout.fillWidth: true }
                KitField { id: minutes; objectName: "delegationMinutes"; label: qsTr("Duration (min)"); Layout.preferredWidth: Tokens.scaled(78); text: "15"; validator: IntValidator { bottom: 1; top: 1440 } }
                KitButton { objectName: "issueDelegation"; Layout.columnSpan: delegation.columns === 2 ? 2 : 1; text: AlertLabels.action("delegate"); enabled: card.ready && !!service.text.trim() && minutes.acceptableInput; onClicked: card.controller.issue(service.text,action.currentValue,Number(minutes.text)*60) }
            }
            ColumnLayout {
                Layout.fillWidth: true; visible: !!card.controller.token
                Line { text: qsTr("Service token · available once") }
                KitField { objectName: "issuedToken"; Layout.fillWidth: true; readOnly: true; label: qsTr("Service token"); text: card.controller.token; onActiveFocusChanged: if (activeFocus) selectAll() }
                KitButton { text: qsTr("Hide token"); onClicked: card.controller.conceal() }
            }
        }
    }
}
