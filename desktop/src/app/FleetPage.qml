pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import Bacuri.Vms.Client.Ui

ColumnLayout {
    id: page
    required property Workspace workspace
    signal helpRequested(string cause)
    property int section: 0
    property string selectedSite
    readonly property string site: workspace.adminSites.includes(selectedSite) ? selectedSite : (workspace.adminSites[0] || "")
    property bool initialized: false
    onSiteChanged: if (initialized) { content.active = false; content.active = true }
    Component.onCompleted: initialized = true
    readonly property bool editing: section !== 0 && !!content.item?.editing
    spacing: Tokens.space2
    KitSegmentedControl {
        objectName: "fleetSections"
        label: qsTr("Camera setup")
        labels: [qsTr("Camera"), qsTr("Batch setup"), qsTr("Recording policies")]
        compact: true
        currentIndex: page.section
        onSelected: index => page.section = index
    }
    KitChoice {
        visible: page.workspace.adminSites.length > 1
        label: qsTr("Site"); symbol: "link-2"
        model: page.workspace.adminSites.map(s => ({text:s, value:s}))
        currentIndex: Math.max(0, model.findIndex(s => s.value === page.site))
        onActivated: page.selectedSite = currentValue
    }
    Loader {
        id: content; Layout.fillWidth: true
        sourceComponent: page.section === 0 ? single : page.section === 1 ? batch : recording
    }
    Component { id: single; CameraSetupPage { workspace: page.workspace; site: page.site; onHelpRequested: cause => page.helpRequested(cause) } }
    Component { id: batch; BatchForm { workspace: page.workspace; site: page.site } }
    Component { id: recording; RecordingForm { workspace: page.workspace; site: page.site } }
}
