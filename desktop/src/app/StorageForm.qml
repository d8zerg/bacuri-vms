pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import Bacuri.Vms.Client.Ui

ColumnLayout {
    id: form
    required property SiteAdministration controller
    required property Workspace workspace
    readonly property var storage: controller.data["storage/volumes"] || {}
    readonly property var volume: storage.volume
    readonly property bool editing: editor.visible
    function size(bytes) { return Qt.locale().formattedDataSize(bytes, 1, Locale.DataSizeIecFormat) }
    function depth(seconds) { return Number(seconds / 86400).toLocaleString(Qt.locale(),"f",1) }
    function policyText(days, reserve) {
        return (days == null ? qsTr("Unlimited") : qsTr("%1 days").arg(days)) + " · " + qsTr("Reserve %1%").arg(reserve)
    }
    component Line: KitLabel { Layout.fillWidth: true; Layout.minimumWidth: 0; textFormat: Text.PlainText }
    component Card: KitPanel {
        Layout.fillWidth: true; Layout.minimumWidth: 0; Layout.preferredWidth: 1
        Layout.fillHeight: true; padding: Tokens.space3
    }
    GridLayout {
        Layout.fillWidth: true
        columns: width >= Tokens.scaled(620) ? 2 : 1
        columnSpacing: Tokens.space3; rowSpacing: Tokens.space2
        Card {
            objectName: "volumeCard"
            ColumnLayout {
                width: parent.width
                Line { text: qsTr("Storage volume"); font.bold: true; typeSize: Tokens.textPanelTitle }
                StatusChip {
                    symbol: "hard-drive"
                    text: !form.volume ? qsTr("Recorder unavailable") : form.volume.state === "recording_stopped" ? qsTr("Recording stopped") :
                          form.volume.state === "low_space" ? qsTr("Low disk space") : qsTr("Volume online")
                    severity: !form.volume || form.volume.state === "recording_stopped" ? StatusChip.Critical :
                              form.volume.state === "low_space" ? StatusChip.Caution : StatusChip.Good
                }
                Line { visible: !!form.volume; text: form.volume ? qsTr("%1 free of %2").arg(form.size(form.volume.available_bytes)).arg(form.size(form.volume.capacity_bytes)) : "" }
                Line { visible: !!form.volume; secondary: true; text: form.volume?.estimated_depth_seconds == null ? qsTr("Insufficient data for a depth forecast") : qsTr("Estimated archive depth: %1 days").arg(form.depth(form.volume.estimated_depth_seconds)) }
            }
        }
        Card {
            objectName: "retentionCard"
            ColumnLayout {
                width: parent.width
                Line { text: qsTr("Retention policy"); font.bold: true; typeSize: Tokens.textPanelTitle }
                Line { text: form.policyText(form.storage.days,form.storage.reserve_percent) }
                Line {
                    visible: !!form.volume
                    secondary: true; typeSize: Tokens.textCaption
                    text: form.volume ? qsTr("Applied: %1").arg(form.policyText(form.volume.retention_days,form.volume.reserve_percent)) : ""
                }
                KitButton {
                    objectName: "editRetention"; text: qsTr("Edit policy"); symbol: "pencil"; display: AbstractButton.TextBesideIcon
                    enabled: form.controller.editable; onClicked: editor.showFrom(this)
                }
            }
        }
    }
    AdminDrawer {
        id: editor; title: qsTr("Retention policy"); controller: form.controller; workspace: form.workspace
        body: Component {
            ColumnLayout {
                id: draft
                readonly property bool valid: days.acceptableInput && reserve.acceptableInput
                readonly property bool changedPolicy: Number(days.text) !== form.storage.days || Number(reserve.text) !== form.storage.reserve_percent
                readonly property bool shortening: days.acceptableInput && (!form.storage.days || Number(days.text) < form.storage.days)
                readonly property var affected: shortening ? form.controller.retentionImpact(Number(days.text)) : []
                spacing: Tokens.space3
                Flow {
                    Layout.fillWidth: true; spacing: Tokens.space3
                    ColumnLayout {
                        KitLabel { text: days.label; typeSize: Tokens.textControl }
                        KitField {
                            id: days; objectName: "retentionDays"; label: qsTr("Retention period (days)")
                            Layout.preferredWidth: Tokens.scaled(105); Layout.minimumWidth: 0
                            text: form.storage.days == null ? "" : String(form.storage.days); placeholderText: qsTr("Unlimited")
                            validator: IntValidator { bottom: 1; top: 36500 }
                        }
                    }
                    ColumnLayout {
                        KitLabel { text: reserve.label; typeSize: Tokens.textControl }
                        KitField {
                            id: reserve; objectName: "retentionReserve"; label: qsTr("Disk reserve (%)")
                            Layout.preferredWidth: Tokens.scaled(82); Layout.minimumWidth: 0
                            text: String(form.storage.reserve_percent || ""); validator: IntValidator { bottom: 1; top: 90 }
                        }
                    }
                }
                Line {
                    readonly property real forecast: form.controller.projectedDays(Number(days.text),Number(reserve.text))
                    visible: draft.valid && draft.changedPolicy && forecast >= 0
                    text: visible ? qsTr("Forecast with these settings: %1 days").arg(forecast.toLocaleString(Qt.locale(),"f",1)) : ""
                }
                Line {
                    visible: draft.shortening; color: draft.affected.length ? Tokens.warning : Tokens.ink
                    text: draft.affected.length ? qsTr("Unprotected recordings in these intervals may be removed:") : qsTr("No catalogued recordings precede the new cutoff.")
                }
                Repeater {
                    model: allPoints.checked ? draft.affected : draft.affected.slice(0, 1)
                    Line {
                        required property var modelData
                        text: ((form.controller.data.points || []).find(p => p.id === modelData.point)?.name || modelData.point) +
                              " · " + Qt.formatDateTime(modelData.start,"yyyy-MM-dd hh:mm:ss t") + " / " + Qt.formatDateTime(modelData.end,"yyyy-MM-dd hh:mm:ss t")
                    }
                }
                AdminDisclosure {
                    id: allPoints
                    visible: draft.affected.length > 1
                    text: qsTr("Affected points (%1)").arg(draft.affected.length)
                }
                Line { visible: days.acceptableInput && form.storage.days != null && Number(days.text) > form.storage.days; text: qsTr("Future recordings can be kept longer. Previously removed recordings stay unavailable.") }
                KitWrappingButton {
                    objectName: "saveRetention"; primary: true
                    Layout.maximumWidth: draft.width
                    Layout.minimumWidth: 0
                    text: draft.shortening ? qsTr("Apply shorter retention") : qsTr("Save storage settings")
                    enabled: form.controller.editable && draft.valid && draft.changedPolicy
                    onClicked: form.controller.save("storage","",{days:Number(days.text),reserve_percent:Number(reserve.text)})
                }
            }
        }
    }
}

