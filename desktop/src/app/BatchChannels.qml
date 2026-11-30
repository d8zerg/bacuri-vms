pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import Bacuri.Vms.Client.Ui

ColumnLayout {
    id: form
    required property SiteAdministration controller
    required property Workspace workspace
    required property string site
    required property string templateId
    signal preview(var selection, var templateRow)
    signal createTemplate()
    property var edits: ({})
    property bool searched: false
    property string groupId
    readonly property var groups: controller.data["resource-groups"] || []
    readonly property var templates: controller.data["camera-templates"] || []
    readonly property var group: groups.find(g => g.id === groupId)
    readonly property var visibleChannels: controller.channels.filter(c => !group || group.points.includes(c.point))
    readonly property var picked: visibleChannels.filter(c => c.compatible && edits[c.id]?.selected !== false)
    function edit(id,field,value) {
        const e = Object.assign({},edits)
        e[id] = Object.assign({},e[id] || {})
        e[id][field] = value
        edits = e
    }
    CameraSetup {
        id: discovery; objectName: "batchDiscovery"
        onInspectionChanged: if (inspection.selection) {
            form.controller.addChannels(inspection, user.text, password.text)
            password.clear()
        }
    }
    Component.onCompleted: discovery.attach(workspace,site)
    KitButton { text: qsTr("Find ONVIF cameras"); symbol: "search"; display: AbstractButton.TextBesideIcon; objectName: "batchDiscover"; enabled: !discovery.busy && form.controller.editable; onClicked: { form.searched = true; discovery.discover() } }
    KitLabel { visible: !!discovery.cause; text: visible ? form.workspace.describeError(discovery.cause) : "" }
    KitLabel { visible: form.searched && !discovery.busy && !discovery.cause && !discovery.devices.length; text: qsTr("No cameras found") }
    KitChoice {
        id: device; visible: discovery.devices.length > 0; Layout.fillWidth: true
        label: qsTr("Device"); symbol: "cctv"; enabled: !discovery.busy
        model: discovery.devices.map((d,i) => ({text:d.device_service, value:i}))
    }
    Flow {
        visible: device.visible; Layout.fillWidth: true; spacing: Tokens.space2
        KitField { id: user; objectName: "batchUsername"; enabled: !discovery.busy; label: qsTr("Username"); placeholderText: label; width: Tokens.scaled(140) }
        KitField { id: password; objectName: "batchPassword"; enabled: !discovery.busy; label: qsTr("Password"); placeholderText: label; echoMode: TextInput.Password; width: Tokens.scaled(140) }
        KitButton { text: qsTr("Read channels"); objectName: "inspectChannels"; enabled: !discovery.busy && form.controller.editable && device.currentIndex >= 0; onClicked: discovery.inspect(device.currentIndex,user.text,password.text) }
    }
    KitChoice {
        objectName: "channelGroup"; visible: form.groups.length > 0; label: qsTr("Group"); symbol: "users-round"
        model: [{text:qsTr("All channels"),value:""}].concat(form.groups.map(g => ({text:g.name,value:g.id})))
        onActivated: form.groupId = currentValue
    }
    Repeater {
        model: form.visibleChannels
        delegate: ColumnLayout {
            id: entry; required property var modelData; Layout.fillWidth: true; spacing: 0
            RowLayout {
                Layout.fillWidth: true
                AdminCheck {
                    Layout.fillWidth: true; text: entry.modelData.name; enabled: entry.modelData.compatible
                    checked: enabled && form.edits[entry.modelData.id]?.selected !== false
                    onToggled: form.edit(entry.modelData.id,"selected",checked)
                }
                KitLabel { text: [entry.modelData.ptz && "PTZ",entry.modelData.events && qsTr("Events")].filter(Boolean).join(" · "); secondary: true }
                AdminDisclosure { id: options; display: AbstractButton.IconOnly; text: qsTr("Channel") + " · " + entry.modelData.name }
            }
            KitLabel { visible: !entry.modelData.compatible || !!entry.modelData.error; text: !entry.modelData.compatible ? qsTr("Two stream profiles required") : entry.modelData.error ? form.workspace.describeError(entry.modelData.error) : "" }
            Flow {
                visible: options.checked; Layout.fillWidth: true; spacing: Tokens.space2
                KitField {
                    label: qsTr("Camera name"); characterLimit: 256
                    text: form.edits[entry.modelData.id]?.name ?? entry.modelData.name
                    onTextEdited: form.edit(entry.modelData.id,"name",text)
                }
                KitChoice {
                    label: qsTr("Observation point"); symbol: "map-pin"; enabled: !entry.modelData.point
                    model: [{text:qsTr("New point"),value:""}].concat((form.controller.data.points || []).filter(p => p.id === entry.modelData.point || !(form.controller.data.cameras || []).some(c => c.point_id === p.id)).map(p => ({text:p.name,value:p.id})))
                    currentIndex: Math.max(0,model.findIndex(p => p.value === (form.edits[entry.modelData.id]?.point ?? entry.modelData.point)))
                    onActivated: form.edit(entry.modelData.id,"point",currentValue)
                }
            }
        }
    }
    KitLabel { text: qsTr("Camera template"); font.bold: true }
    KitChoice {
        id: templateChoice; visible: form.templates.length > 0
        label: qsTr("Camera template"); symbol: "clipboard-list"
        model: form.templates.map(t => ({text:t.name + " · " + t.revision,value:t.id}))
        currentIndex: Math.max(0,model.findIndex(t => t.value === form.templateId))
    }
    KitButton { visible: !form.templates.length; text: qsTr("New template"); onClicked: form.createTemplate() }
    KitButton {
        objectName: "previewChannels"; text: qsTr("Preview changes (%1)").arg(form.picked.length)
        enabled: form.controller.editable && !discovery.busy && form.picked.length > 0 && templateChoice.currentIndex >= 0 && form.templates.length > 0
        onClicked: form.preview(form.picked.map(c => Object.assign({},c,form.edits[c.id] || {})),form.templates[templateChoice.currentIndex])
    }
}
