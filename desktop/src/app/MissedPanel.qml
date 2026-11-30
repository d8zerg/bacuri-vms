pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Controls.impl
import QtQuick.Layouts
import Bacuri.Vms.Client.Ui

AdminDrawer {
    id: panel
    required property MissedSummary summary
    signal recordingRequested(string point, string at)
    objectName: "missedPanel"
    title: qsTr("Missed events")
    preferredWidth: 520
    function stamp(value, date, fraction) {
        const iso = new Date(value).toISOString()
        return (date ? iso.slice(0, 10) + " " : "") + iso.slice(11, fraction ? 23 : 19)
    }
    body: Component {
        ColumnLayout {
            spacing: Tokens.space2
            KitLabel {
                Layout.fillWidth: true
                visible: !!panel.summary.since
                wrapMode: Text.Wrap
                text: panel.summary.since && panel.summary.until
                    ? panel.stamp(panel.summary.since, true, false) + " - "
                        + panel.stamp(panel.summary.until, panel.summary.since.slice(0,10) !== panel.summary.until.slice(0,10), false) + " UTC" : ""
            }
            BusyIndicator { running: panel.summary.busy; visible: running; Accessible.name: qsTr("Loading events") }
            KitLabel {
                visible: !panel.summary.busy && (panel.summary.error || !panel.summary.rows.length)
                Layout.fillWidth: true
                text: panel.summary.error || qsTr("No missed events")
                wrapMode: Text.Wrap
            }
            KitButton {
                visible: !!panel.summary.error
                text: qsTranslate("AdminDrawer", "Refresh")
                onClicked: panel.summary.search(false)
            }
            ListView {
                id: list
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(contentHeight, Math.max(130, panel.height - Tokens.scaled(245)))
                visible: count > 0
                clip: true
                ScrollBar.vertical: ScrollBar {}
                model: panel.summary.rows
                spacing: Tokens.space1
                delegate: ItemDelegate {
                    id: line
                    required property var modelData
                    width: list.width
                    objectName: "missedEvent-" + modelData.id
                    text: panel.workspace.points.lookupAt(modelData.point, panel.workspace.points.version).name || ""
                    Accessible.name: [text, details.text].join(" · ")
                    contentItem: RowLayout {
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 0
                            KitLabel { Layout.fillWidth: true; textFormat: Text.PlainText; text: line.text; elide: Text.ElideRight; font.bold: true }
                            KitLabel {
                                id: details
                                Layout.fillWidth: true
                                textFormat: Text.PlainText
                                wrapMode: Text.Wrap
                                text: [panel.stamp(line.modelData.at, panel.summary.since.slice(0,10) !== panel.summary.until.slice(0,10), true) + " UTC",
                                       line.modelData.alert ? qsTr("Alert") : qsTr("Camera event"),
                                       !line.modelData.alert && line.modelData.topic.toLowerCase() !== "motion" ? line.modelData.topic : ""].filter(Boolean).join(" · ")
                            }
                        }
                        IconLabel { icon.source: "qrc:/design/icons/chevron-right.svg"; icon.width: Tokens.scaled(18); icon.height: Tokens.scaled(18); icon.color: Tokens.muted; Accessible.ignored: true }
                    }
                    onClicked: { panel.close(); panel.recordingRequested(modelData.point, modelData.at) }
                }
            }
            KitButton {
                objectName: "acknowledgeMissed"
                visible: !panel.summary.busy && !panel.summary.error && !!panel.summary.until
                primary: true
                text: qsTr("Mark as reviewed")
                onClicked: { panel.summary.acknowledge(); panel.close() }
            }
        }
    }
}
