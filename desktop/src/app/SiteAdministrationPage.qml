pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import Bacuri.Vms.Client.Ui

ColumnLayout {
    id: page
    objectName: "siteAdministrationPage"
    required property Workspace workspace
    property string site: workspace.adminSites[0] || ""
    property string section: "users"
    property var selection: ({})
    readonly property bool editing: !!form.item?.editing
    property bool initialized: false
    spacing: Tokens.space2

    function loadSection() {
        form.active = false
        selection = {}
        admin.open(workspace, site, section, workspace.adminNode(site))
    }
    onSiteChanged: if (initialized) loadSection()
    onSectionChanged: if (initialized) loadSection()
    Component.onCompleted: { initialized = true; loadSection() }
    Connections {
        target: page.workspace
        function onChanged() {
            if (!page.workspace.adminSites.includes(page.site)) page.site = page.workspace.adminSites[0] || ""
        }
    }
    SiteAdministration {
        id: admin
        objectName: "siteAdministration"
        onSaved: (op, id) => {
            if ((op === "user" || op === "group") && id) page.selection[op] = id
        }
        onLoaded: { form.active = false; form.active = true }
    }
    Flow {
        Layout.fillWidth: true
        spacing: Tokens.space2
        KitChoice {
            label: qsTr("Site")
            symbol: "link-2"
            visible: page.workspace.adminSites.length > 1
            width: Math.min(parent.width, Tokens.scaled(210))
            model: page.workspace.adminSites.map(s => ({value: s, text: s}))
            currentIndex: model.findIndex(r => r.value === page.site)
            onActivated: page.site = currentValue
        }
        KitChoice {
            objectName: "adminSection"
            label: qsTr("Administration section")
            symbol: "settings-2"
            width: Math.min(parent.width, Tokens.scaled(248))
            model: [{value:"users",text:qsTr("Users")}, {value:"groups",text:qsTr("Resource groups")},
                    {value:"grants",text:qsTr("Permissions")}, {value:"identity",text:qsTr("Corporate sign-in")},
                    {value:"privacy",text:qsTr("Privacy masks")}, {value:"storage",text:qsTr("Archive storage")},
                    {value:"node",text:qsTr("Node acceleration")}, {value:"audit",text:qsTr("Access audit")}]
            currentIndex: model.findIndex(r => r.value === page.section)
            onActivated: page.section = currentValue
        }
        KitButton { text: qsTr("Refresh"); symbol: "rotate-cw"; enabled: !admin.busy; onClicked: admin.reload() }
    }
    KitLabel {
        Layout.fillWidth: true
        textFormat: Text.PlainText
        visible: !!admin.cause
        text: admin.cause ? page.workspace.describeError(admin.cause) : ""
    }
    Loader {
        id: form
        Layout.fillWidth: true
        active: false
        sourceComponent: page.section === "storage" ? storage : page.section === "node" ? node :
                         page.section === "privacy" ? privacy : access
    }
    Component { id: storage; StorageForm { controller: admin; workspace: page.workspace } }
    Component { id: node; NodeForm { controller: admin; workspace: page.workspace } }
    Component { id: privacy; MaskForm { controller: admin; workspace: page.workspace; selection: page.selection } }
    Component { id: access; AccessForms { controller: admin; workspace: page.workspace; section: page.section; selection: page.selection } }
}
