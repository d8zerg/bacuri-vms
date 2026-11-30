pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import Bacuri.Vms.Client.Ui

KitPanel {
    id: picker
    required property Workspace workspace
    property bool settings: false
    property bool manual: false
    property string choice: ""
    property bool invalid: false
    property bool enteringHelpAddress: false
    function requestAddress() {
        enteringHelpAddress = true
        manual = true
        invalid = true
        field.forceActiveFocus(Qt.TabFocusReason)
    }
    function submit(newWindow: bool) {
        enteringHelpAddress = false
        if (settings && !ServerDirectory.validAddress(address)) { invalid = true; return }
        connectTo(address, newWindow)
    }
    signal helpRequested()
    signal connectTo(string address, bool newWindow)
    readonly property var sites: {
        const rows = ServerDirectory.servers.slice()
        if (workspace.address && !rows.some(s => s.value === workspace.address))
            rows.unshift({text: workspace.serverLabel, value: workspace.address})
        return rows
    }
    readonly property int selected: {
        const index = sites.findIndex(s => s.value === (choice || workspace.address))
        return index < 0 ? 0 : index
    }
    readonly property string address: manual ? field.text.trim() : (sites[selected]?.value || "")
    readonly property bool waiting: !settings && workspace.state === Workspace.Authorizing
    contentItem: ColumnLayout {
        spacing: Tokens.space2
        KitLabel {
            visible: picker.settings
            text: qsTr("Servers")
            font.bold: true
        }
        KitLabel {
            visible: !picker.manual && picker.sites.length === 1
            text: picker.sites[0]?.text || ""
            textFormat: Text.PlainText
            Layout.fillWidth: true
            font.weight: Font.DemiBold
        }
        KitChoice {
            objectName: picker.settings ? "settingsServerChoice" : "serverChoice"
            visible: !picker.manual && picker.sites.length > 1
            Layout.fillWidth: true
            symbol: "link-2"
            label: qsTr("Site")
            model: picker.sites
            currentIndex: picker.selected
            onActivated: index => picker.choice = picker.sites[index].value
        }
        KitLabel {
            visible: !picker.manual && picker.sites.length > 0 && text !== picker.sites[picker.selected]?.text
            Layout.fillWidth: true
            secondary: true
            textFormat: Text.PlainText
            text: picker.address.replace(/^https:\/\//, "")
        }
        KitButton {
            objectName: picker.settings ? "settingsManualAddress" : ""
            visible: picker.settings && !picker.manual
            text: qsTr("Enter address manually")
            onClicked: { picker.manual = true; field.forceActiveFocus(Qt.TabFocusReason) }
        }
        KitField {
            id: field
            objectName: picker.settings ? "settingsOrigin" : "origin"
            visible: picker.manual
            Layout.fillWidth: true
            label: qsTr("Site address")
            placeholderText: "https://vms.example:8443"
            readOnly: picker.waiting
            onTextChanged: picker.invalid = false
            onAccepted: {
                if (!text.trim() || picker.waiting) return
                if (picker.enteringHelpAddress) picker.helpRequested()
                else picker.submit(false)
            }
        }
        KitLabel {
            visible: picker.manual && picker.invalid
            text: qsTranslate("bacuri::vms::client::Workspace", "Enter the HTTPS address of the site.")
            Layout.fillWidth: true
            Accessible.role: Accessible.AlertMessage
        }
        Flow {
            visible: !picker.settings || picker.manual || picker.sites.length > 0
            Layout.fillWidth: true
            spacing: Tokens.space2
            KitButton {
                objectName: picker.settings ? "" : "manualAddress"
                visible: !picker.settings && !picker.manual && !picker.waiting
                text: qsTr("Enter address manually")
                onClicked: { picker.manual = true; field.forceActiveFocus(Qt.TabFocusReason) }
            }
            KitButton {
                objectName: picker.settings ? "switchServer" : "siteSignIn"
                visible: !picker.waiting && (picker.manual || picker.sites.length > 0) && (!picker.settings || !picker.workspace.signedIn || picker.address !== picker.workspace.address)
                text: picker.settings ? qsTr("Connect in this window") : qsTr("Sign in")
                enabled: picker.address.length > 0
                primary: true
                onClicked: picker.submit(false)
            }
            KitButton {
                visible: picker.settings && (picker.manual || picker.sites.length > 0)
                objectName: "serverNewWindow"
                text: qsTr("Open in new window")
                enabled: picker.address.length > 0
                onClicked: picker.submit(true)
            }
            KitButton {
                visible: !picker.waiting && picker.manual && picker.sites.length > 0
                text: qsTr("Select site")
                onClicked: { picker.manual = false; picker.enteringHelpAddress = false; picker.invalid = false }
            }
            KitButton {
                objectName: "signInHelp"
                visible: !picker.settings
                text: qsTranslate("Shell", "Help")
                symbol: "circle-help"
                onClicked: picker.helpRequested()
            }
        }
    }
}
