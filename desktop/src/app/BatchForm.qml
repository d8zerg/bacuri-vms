pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import Bacuri.Vms.Client.Ui

ColumnLayout {
    id: form
    required property Workspace workspace
    required property string site
    readonly property bool editing: drawer.visible
    readonly property var receipts: (admin.data.receipts || []).slice().sort((a,b) =>
        String(a.after.name).localeCompare(String(b.after.name)) || String(a.item_id).localeCompare(String(b.item_id)))
    readonly property var templates: admin.data["camera-templates"] || []
    readonly property var pending: receipts.filter(r => r.canApply)
    property string pane
    property string templateId
    property var draft: ({})
    property string receiptId
    property bool previewing: false
    property bool staleTemplate: false
    function acknowledged(row) {
        return row.state === "saved" && row.current?.state === "applied" &&
               row.current.desired_revision === row.revision && row.current.applied_revision === row.revision
    }
    function status(row) {
        if (row.error === "revision_conflict" || row.error === "camera_binding_conflict") return qsTr("Version conflict")
        if (row.error === "camera_unavailable") return qsTr("Camera offline")
        if (row.error === "camera_protocol_error") return qsTr("Camera request failed")
        if (row.error) return qsTr("Failed")
        const c = row.current
        if (row.state === "saved" && c) {
            if (c.desired_revision !== row.revision) return qsTr("Newer revision")
            if (c.state === "rejected") return qsTr("Recorder rejected")
            if (c.state === "applied" && c.applied_revision === row.revision) return qsTr("Applied by recorder")
            return qsTr("Waiting for recorder")
        }
        return ({prepared:qsTr("Prepared"), applying:qsTr("Applying"), saved:qsTr("Saved"),
                 failed:qsTr("Failed"), rolling_back:qsTr("Rolling back"), rolled_back:qsTr("Rolled back"),
                 rollback_failed:qsTr("Rollback failed")})[row.state] || row.state
    }
    function show(kind, opener) { pane = kind; drawer.showFrom(opener) }
    function editTemplate(row, opener) {
        draft = row || {id:admin.newId(), name:"", revision:"0", record_quality:"high"}
        show("template", opener)
    }
    SiteAdministration {
        id: admin; objectName: "batchAdministration"
        onSaved: (op,id) => { if (op === "template") { form.templateId = id; drawer.close() } }
        onChanged: if (cause && !editable && form.pane === "template") form.staleTemplate = true
        onLoaded: {
            if (form.staleTemplate) {
                form.staleTemplate = false
                drawer.close()
            }
            if (form.previewing && !admin.channels.some(c => !!c.error)) drawer.close()
            form.previewing = false
        }
    }
    Timer {
        interval: 1500; repeat: true
        running: !admin.cause && (!drawer.visible || form.pane === "receipt") &&
                 form.receipts.some(r => r.current?.state === "applying")
        onTriggered: admin.refreshRecorder()
    }
    Component.onCompleted: admin.open(workspace, site, "batch", "")
    Flow {
        Layout.fillWidth: true; spacing: Tokens.space2
        KitChoice {
            objectName: "batchChoice"; width: Math.min(parent.width, Tokens.scaled(230))
            label: qsTr("Batch"); symbol: "layers"
            model: [{text:qsTr("New batch"), value:""}].concat((admin.data["camera-batches"] || []).map(b => ({text:b.name + " · " + b.count, value:b.id})))
            currentIndex: Math.max(0, model.findIndex(b => b.value === admin.batchId))
            enabled: admin.editable
            onActivated: admin.openBatch(currentValue)
        }
        KitButton { text: qsTr("Select channels"); objectName: "selectBatchChannels"; enabled: admin.editable; onClicked: form.show("channels",this) }
        KitButton { text: qsTr("Templates"); objectName: "batchTemplates"; enabled: admin.editable; onClicked: form.show("templates",this) }
        KitButton { text: qsTr("Refresh"); symbol: "rotate-cw"; enabled: !admin.busy; onClicked: admin.reload() }
    }
    KitLabel { Layout.fillWidth: true; visible: !!admin.cause; text: visible ? form.workspace.describeError(admin.cause) : ""; Accessible.role: Accessible.AlertMessage }
    KitLabel {
        visible: !form.receipts.length && !admin.busy && !admin.cause
        text: qsTr("Select channels to preview their changes.")
    }
    RowLayout {
        visible: form.receipts.length > 0
        KitLabel {
            Layout.minimumWidth: 0; font.bold: true
            text: form.receipts.every(r => r.state === "prepared") ? qsTr("Channels · %1").arg(form.receipts.length) :
                  qsTr("Applied by recorder · %1/%2").arg(form.receipts.filter(form.acknowledged).length).arg(form.receipts.length)
        }
        KitButton {
            objectName: "applyBatch"; enabled: admin.editable && form.pending.length > 0
            text: form.pending.some(r => r.state !== "prepared") ? qsTr("Retry unfinished") : qsTr("Apply batch")
            onClicked: admin.changeBatch("apply",form.pending.map(r => r.item_id))
        }
    }
    Repeater {
        model: form.receipts
        delegate: RowLayout {
            id: entry; required property var modelData
            Layout.fillWidth: true; Layout.maximumWidth: Tokens.scaled(620)
            KitLabel { Layout.fillWidth: true; Layout.minimumWidth: 0; text: entry.modelData.after.name; textFormat: Text.PlainText }
            KitLabel {
                Layout.preferredWidth: Tokens.scaled(155); Layout.minimumWidth: 0
                text: form.status(entry.modelData)
                color: entry.modelData.error || entry.modelData.current?.state === "rejected" ? Tokens.danger :
                       form.acknowledged(entry.modelData) ? Tokens.success : Tokens.muted
            }
            KitButton {
                objectName: "inspect-" + entry.modelData.camera.channel_token; text: qsTr("View changes"); symbol: "chevron-right"
                onClicked: { form.receiptId = entry.modelData.item_id; form.show("receipt",this) }
            }
        }
    }
    AdminDrawer {
        id: drawer; controller: admin; workspace: form.workspace; preferredWidth: 535
        title: form.pane === "channels" ? qsTr("Select channels") : form.pane === "receipt" ? qsTr("Channel changes") : qsTr("Templates")
        body: form.pane === "channels" ? channels : form.pane === "receipt" ? detail : form.pane === "templates" ? list : editor
    }
    Component {
        id: channels
        BatchChannels {
            controller: admin; workspace: form.workspace; site: form.site
            templateId: form.templateId
            onPreview: (selection, templateRow) => {
                form.templateId = templateRow.id
                form.previewing = true
                admin.previewChannels(selection,templateRow.id,templateRow.revision)
            }
            onCreateTemplate: form.editTemplate(null,drawer.opener)
        }
    }
    Component {
        id: detail
        BatchReceipt {
            points: admin.data.points || []
            row: form.receipts.find(r => r.item_id === form.receiptId) || ({})
            statusText: row.error ? form.workspace.describeError(row.error) : row.state ? form.status(row) : ""; enabled: admin.editable
            onRollback: admin.changeBatch("rollback",[form.receiptId])
        }
    }
    Component {
        id: list
        ColumnLayout {
            KitButton { objectName: "addTemplate"; text: qsTr("New template"); onClicked: form.editTemplate(null,drawer.opener) }
            Repeater {
                model: form.templates
                delegate: RowLayout {
                    id: entry; required property var modelData; Layout.fillWidth: true
                    KitLabel { Layout.fillWidth: true; text: entry.modelData.name; textFormat: Text.PlainText }
                    KitLabel { secondary: true; text: qsTr("Revision %1").arg(entry.modelData.revision) }
                    KitButton { text: qsTr("Edit template"); symbol: "pencil"; onClicked: form.editTemplate(entry.modelData,drawer.opener) }
                }
            }
        }
    }
    Component {
        id: editor
        ColumnLayout {
            spacing: Tokens.space2
            KitField { id: name; objectName: "templateName"; label: qsTr("Template name"); placeholderText: label; text: form.draft.name; characterLimit: 128; Layout.fillWidth: true }
            KitLabel { text: quality.label }
            KitChoice {
                id: quality; objectName: "templateQuality"; label: qsTr("Recording stream"); symbol: "cctv"
                model: [{text:qsTr("High resolution"),value:"high"}, {text:qsTr("Low resolution"),value:"low"}]
                currentIndex: form.draft.record_quality === "low" ? 1 : 0
            }
            KitLabel { text: brightness.label }
            KitField {
                id: brightness; objectName: "templateBrightness"; Layout.preferredWidth: Tokens.scaled(150); label: qsTr("Brightness"); placeholderText: qsTr("Keep current")
                text: form.draft.brightness == null ? "" : String(form.draft.brightness)
                validator: DoubleValidator { locale:"C"; notation: DoubleValidator.StandardNotation }
            }
            KitButton {
                objectName: "saveTemplate"; text: qsTr("Save template")
                enabled: admin.editable && !!name.text.trim() && (!brightness.text || brightness.acceptableInput)
                onClicked: {
                    const fields = {expected_revision:form.draft.revision,name:name.text.trim(),record_quality:quality.currentValue}
                    if (brightness.text) fields.brightness = Number(brightness.text)
                    admin.save("template",form.draft.id,fields)
                }
            }
        }
    }
}
