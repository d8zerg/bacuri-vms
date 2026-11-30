pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Controls.impl
import QtQuick.Layouts
import Bacuri.Vms.Client.Ui

ColumnLayout {
    id: pane
    required property AlertWork controller
    required property Workspace workspace
    required property string site
    required property string filterAlert
    required property string query
    required property real listHeight
    signal search(string query, string target)
    signal handoverRequested(string station, string id)
    signal openCard(string id, Item opener)
    property string selectedAction
    property string expanded
    ListModel { id: records; dynamicRoles: true }
    function updateRows() {
        const rows = controller.journal
        if (records.count > rows.length || (records.count && records.get(0).entry.id !== rows[0].id)) {
            records.clear()
            selectedAction = ""
            expanded = ""
        }
        for (let i = records.count; i < rows.length; ++i)
            records.append({entry: rows[i]})
    }
    Component.onCompleted: updateRows()
    Connections {
        target: pane.controller
        function onJournalChanged() { pane.updateRows() }
    }
    function submit(target) {
        expanded = ""
        list.positionViewAtBeginning()
        search(field.text,target)
    }
    Flow {
        Layout.fillWidth: true; spacing: Tokens.space2
        KitField {
            id: field; objectName: "alertJournalQuery"; width: Math.min(parent.width,Tokens.scaled(250))
            text: pane.query; label: qsTr("Reason or result"); placeholderText: label; characterLimit: 256
            onAccepted: pane.submit(pane.filterAlert)
        }
        KitButton { objectName: "searchAlertJournal"; text: qsTr("Search"); symbol: "search"; onClicked: pane.submit(pane.filterAlert) }
        KitButton {
            objectName: "clearAlertFilter"; visible: !!pane.filterAlert
            text: qsTr("Clear alert filter"); symbol: "circle-x"; display: AbstractButton.TextBesideIcon
            onClicked: pane.submit("")
        }
    }
    KitLabel {
        Layout.fillWidth: true
        visible: !!pane.controller.journalError || pane.controller.searching || !list.count
        text: pane.controller.journalError ? pane.workspace.describeError(pane.controller.journalError) :
              pane.controller.searching ? qsTr("Searching") : qsTr("No matching actions")
    }
    ListView {
        id: list; objectName: "alertJournalRows"
        Layout.fillWidth: true; Layout.preferredHeight: Math.min(contentHeight,pane.listHeight)
        model: records; clip: true; spacing: Tokens.space2
        ScrollBar.vertical: ScrollBar {}
        Accessible.role: Accessible.List
        Accessible.name: qsTranslate("AlertPage", "Action journal")
        delegate: AlertListItem {
            id: row
            required property var entry
            objectName: "auditDetails-" + entry.id
            readonly property string pointName: pane.workspace.points.lookupAt(entry.point_id || "", pane.workspace.points.version).name || ""
            readonly property bool hasTransition: !!entry.from_state && !!entry.to_state && entry.from_state !== entry.to_state
            readonly property bool hasDetails: hasTransition || !!entry.alert_id || !!entry.service || !!entry.export || !!entry.details?.handover
            readonly property bool expanded: hasDetails && pane.expanded === entry.id
            selected: pane.selectedAction === entry.id
            Accessible.name: [title.text, stamp.text, summary.text].filter(Boolean).join(" · ")
            Accessible.description: !hasDetails ? "" : qsTr("Action details") + " · " +
                                    (expanded ? qsTranslate("AdminDisclosure", "Expanded") : qsTranslate("AdminDisclosure", "Collapsed"))
            onSelectionRequested: {
                if (!selected) pane.expanded = ""
                pane.selectedAction = entry.id
            }
            onClicked: {
                pane.selectedAction = entry.id
                pane.expanded = hasDetails && !expanded ? entry.id : ""
            }
            contentItem: ColumnLayout {
                spacing: Tokens.space1
                RowLayout {
                    Layout.fillWidth: true; spacing: Tokens.space3
                    ColumnLayout {
                        Layout.fillWidth: true; Layout.minimumWidth: 0; spacing: 0
                        KitLabel {
                            id: title; Layout.fillWidth: true; Layout.minimumWidth: 0
                            textFormat: Text.PlainText; font.weight: Font.DemiBold; Accessible.ignored: true
                            text: [row.pointName, AlertLabels.action(row.entry.action)].filter(Boolean).join(" · ")
                        }
                        KitLabel {
                            id: summary; Layout.fillWidth: true; Layout.minimumWidth: 0
                            typeSize: Tokens.textControl; secondary: true; textFormat: Text.PlainText; Accessible.ignored: true
                            text: [row.entry.initiator, AlertLabels.outcome(row.entry.outcome), row.entry.reason].filter(Boolean).join(" · ")
                        }
                    }
                    KitLabel {
                        id: stamp; secondary: true; typeSize: Tokens.textCaption; Accessible.ignored: true
                        text: pane.workspace.alertTime(pane.site,row.entry.recorded_at)
                    }
                    IconLabel {
                        visible: row.hasDetails
                        icon.source: "qrc:/design/icons/" + (row.expanded ? "chevron-down" : "chevron-right") + ".svg"
                        icon.width: Tokens.scaled(16); icon.height: Tokens.scaled(16); icon.color: Tokens.muted
                        Accessible.ignored: true
                    }
                }
                ColumnLayout {
                    visible: row.expanded; Layout.fillWidth: true; spacing: Tokens.space1
                    Rectangle { Layout.fillWidth: true; implicitHeight: Tokens.lineThin; color: Tokens.line }
                    KitLabel { visible: row.hasTransition; Layout.fillWidth: true; textFormat: Text.PlainText; text: [AlertLabels.state(row.entry.from_state),AlertLabels.state(row.entry.to_state)].filter(Boolean).join(" -> ") }
                    KitLabel { visible: !!row.entry.service; Layout.fillWidth: true; textFormat: Text.PlainText; text: [row.entry.service,AlertLabels.action(row.entry.delegated_action),row.entry.expires_at && pane.workspace.alertTime(pane.site,row.entry.expires_at)].filter(Boolean).join(" · ") }
                    KitLabel { visible: !!row.entry.export; Layout.fillWidth: true; textFormat: Text.PlainText; text: row.entry.export ? [AlertLabels.action("export"),row.entry.export.case,row.entry.export.id,pane.workspace.alertTime(pane.site,row.entry.export.interval.start),pane.workspace.alertTime(pane.site,row.entry.export.interval.end)].filter(Boolean).join(" · ") : "" }
                    KitLabel { visible: !!row.entry.details?.case; Layout.fillWidth: true; textFormat: Text.PlainText; text: row.entry.details?.case || "" }
                    KitButton { visible: !!row.entry.details?.handover; text: qsTranslate("ShiftPanel", "Shift handover"); onClicked: pane.handoverRequested(row.entry.details.station,row.entry.details.handover) }
                    KitButton { objectName: "auditAlert-" + row.entry.id; visible: !!row.entry.alert_id; text: qsTr("Open alert"); onClicked: pane.openCard(row.entry.alert_id,this) }
                }
            }
        }
    }
    KitButton {
        objectName: "earlierActions"; visible: pane.controller.more; text: qsTr("Earlier actions"); enabled: !pane.controller.searching
        onClicked: pane.controller.next()
    }
}
