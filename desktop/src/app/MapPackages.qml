pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtQuick.Dialogs
import Bacuri.Vms.Client.Ui

ColumnLayout {
    id: form
    objectName: "mapPackages"
    required property MapManagement manager
    required property MapScene scene
    required property Workspace workspace
    property bool updating: false
    property var selected: []
    readonly property var options: manager.regions.filter(r => {
        const installed = scene.surfaces.find(s => !s.plan && s.id === r.id);
        return updating ? installed && Date.parse(r.source_time) > Date.parse(installed.source_time) : !installed;
    })
    readonly property int completed: manager.jobs.filter(j => j.state === "installed").length
    function state(s) {
        return ({
                queued: qsTr("Queued"),
                downloading: qsTr("Downloading"),
                installing: qsTr("Installing"),
                paused: qsTr("Paused"),
                retrying: qsTr("Retrying"),
                installed: qsTr("Installed"),
                failed: qsTr("Failed")
            })[s] || s;
    }
    spacing: Tokens.space2
    Connections {
        target: form.manager
        function onSourceChanged() {
            if (!form.manager.regions.length)
                form.selected = [];
        }
    }
    FileDialog {
        id: input
        objectName: "packageFileDialog"
        nameFilters: ["ZIP / MBTiles (*.zip *.mbtiles *.ZIP *.MBTILES)"]
        onAccepted: form.manager.importFile(selectedFile)
    }
    KitSegmentedControl {
        Layout.maximumWidth: form.width
        Layout.minimumWidth: 0
        objectName: "packageMode"
        label: qsTr("Package operation")
        compact: true
        currentIndex: form.updating ? 1 : 0
        labels: [qsTr("Install"), qsTr("Update")]
        enabled: !form.manager.busy
        onSelected: index => {
            form.updating = index === 1;
            form.selected = [];
        }
    }
    RowLayout {
        Layout.fillWidth: true
        spacing: Tokens.space2
        KitField {
            id: address
            Layout.minimumWidth: 0
            objectName: "catalogAddress"
            Layout.fillWidth: true
            label: qsTr("HTTPS catalog")
            placeholderText: form.manager.catalog || label
            enabled: !form.manager.busy
            onAccepted: if (openCatalog.enabled)
                openCatalog.click()
        }
        KitButton {
            id: openCatalog
            objectName: "openMapCatalog"
            text: qsTr("Read catalog")
            symbol: "search"
            enabled: !form.manager.busy && !!(address.text.trim() || form.manager.catalog)
            onClicked: form.manager.browse(address.text.trim() || form.manager.catalog)
        }
    }
    KitButton {
        objectName: "chooseMapPackage"
        text: qsTr("Import file")
        symbol: "file-down"
        display: AbstractButton.TextBesideIcon
        enabled: !form.manager.busy
        onClicked: input.open()
    }
    KitLabel {
        visible: form.manager.busy
        secondary: true
        text: form.manager.progress >= 0 ? qsTr("Upload %1%").arg(form.manager.progress) : qsTr("Contacting site…")
    }
    KitLabel {
        visible: form.manager.regions.length > 0 && !form.options.length
        secondary: true
        text: form.updating ? qsTr("No newer regions") : qsTr("All regions installed")
    }
    KitField {
        id: filter
        Layout.fillWidth: true
        visible: form.options.length > 8
        label: qsTr("Find region")
        placeholderText: label
    }
    ListView {
        id: available
        Layout.fillWidth: true
        Layout.preferredHeight: Math.min(contentHeight, Tokens.scaled(180))
        visible: form.options.length > 0
        clip: true
        ScrollBar.vertical: ScrollBar {}
        model: form.options.filter(r => !filter.visible || (r.name + " " + r.id).toLocaleLowerCase().includes(filter.text.toLocaleLowerCase()))
        delegate: AdminCheck {
            required property var modelData
            width: ListView.view.width
            objectName: "package-" + modelData.id
            text: modelData.name + " · " + Qt.formatDate(new Date(modelData.source_time), Qt.locale().dateFormat(Locale.ShortFormat)) + " · " + (modelData.bytes / 1048576).toLocaleString(Qt.locale(), 'f', 1) + " MiB"
            enabled: !form.manager.busy
            checked: form.selected.includes(modelData.id)
            onClicked: form.selected = form.selected.includes(modelData.id) ? form.selected.filter(id => id !== modelData.id) : [...form.selected, modelData.id]
        }
    }
    KitButton {
        objectName: "queueRegions"
        visible: form.options.length > 0
        primary: true
        text: form.updating ? qsTr("Update selected") : qsTr("Install selected")
        enabled: !form.manager.busy && form.options.some(r => form.selected.includes(r.id))
        onClicked: form.manager.queueRegions(form.updating ? "update" : "install", form.options.filter(r => form.selected.includes(r.id)).map(r => r.id))
    }
    KitLabel {
        visible: form.manager.jobs.length > 0
        text: qsTr("Site queue")
        font.bold: true
    }
    AdminDisclosure {
        id: history
        visible: form.completed > 0
        text: qsTr("Completed (%1)").arg(form.completed)
    }
    ListView {
        Layout.fillWidth: true
        Layout.preferredHeight: Math.min(contentHeight, Tokens.scaled(220))
        spacing: Tokens.space1
        clip: true
        ScrollBar.vertical: ScrollBar {}
        model: form.manager.jobs.filter(j => j.state !== "installed" || history.checked)
        delegate: KitPanel {
            id: job
            required property var modelData
            width: ListView.view.width
            padding: Tokens.space2
            contentItem: RowLayout {
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 0
                    KitLabel {
                        Layout.fillWidth: true
                        text: job.modelData.name
                        textFormat: Text.PlainText
                        font.bold: true
                    }
                    KitLabel {
                        Layout.fillWidth: true
                        typeSize: Tokens.textCaption
                        secondary: true
                        text: [form.state(job.modelData.state), ["paused", "downloading", "retrying"].includes(job.modelData.state) && job.modelData.bytes ? Math.floor(100 * job.modelData.received / job.modelData.bytes) + "%" : "", job.modelData.error ? form.workspace.describeError(job.modelData.error) : ""].filter(Boolean).join(" · ")
                    }
                }
                KitButton {
                    objectName: "jobAction-" + job.modelData.region_id
                    visible: job.modelData.state === "failed" || (job.modelData.online && ["queued", "paused", "retrying", "downloading"].includes(job.modelData.state))
                    enabled: !form.manager.busy
                    text: job.modelData.state === "failed" ? qsTr("Retry") : job.modelData.state === "paused" ? qsTr("Resume") : qsTr("Pause")
                    symbol: job.modelData.state === "failed" ? "rotate-cw" : job.modelData.state === "paused" ? "play" : "pause"
                    onClicked: form.manager.controlJob(job.modelData.id)
                }
            }
        }
    }
}
