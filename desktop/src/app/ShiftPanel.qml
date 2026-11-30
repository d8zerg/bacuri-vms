pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import Bacuri.Vms.Client.Ui

AdminDrawer {
    id: drawer
    objectName: "shiftPanel"
    title: qsTr("Shift handover")
    preferredWidth: 500
    property bool historical: false
    signal alertRequested(string site, string id)
    function check() { if (!visible) handover.check() }
    function show(site, station = "", id = "") {
        historical = !!id
        handover.open(site, station, id)
        open()
    }
    function label(kind) {
        return ({open: qsTr("Open alerts"), claim: qsTr("Claimed alerts"), close: qsTr("Closed alerts"),
                 delegate: qsTr("Assignments"), bookmark: qsTr("Bookmarks"), export: qsTr("Exports"),
                 offline: qsTr("Cameras offline")})[kind] || ""
    }
    ShiftHandover {
        id: handover
        objectName: "shiftHandover"
        workspace: drawer.workspace
        onIncoming: { drawer.historical = false; drawer.open() }
    }
    Connections {
        target: drawer.workspace
        function onPointsChanged() { if (drawer.visible) handover.refreshAccess() }
        function onCommandObjectsChanged() { if (drawer.visible) handover.refreshAccess() }
        function onChanged() {
            if (drawer.workspace.state !== Workspace.Ready) {
                handover.clear()
                drawer.close()
            }
        }
    }
    body: Component {
        ColumnLayout {
            id: form
            readonly property var record: handover.record
            readonly property bool pending: !!record.id && !record.accepted_at
            spacing: Tokens.space2
            KitChoice {
                Layout.fillWidth: true
                visible: drawer.workspace.siteIds.length > 1 && !drawer.historical
                label: qsTranslate("InvestigationPage", "Site")
                symbol: "link-2"
                model: drawer.workspace.siteIds.map(id => ({text: id, value: id}))
                currentIndex: drawer.workspace.siteIds.indexOf(handover.site)
                onActivated: { note.clear(); drawer.show(currentValue) }
            }
            KitLabel {
                Layout.fillWidth: true
                visible: !!form.record.id
                textFormat: Text.PlainText
                text: [form.record.sender, drawer.workspace.alertTime(handover.site, form.record.sent_at || "")].filter(Boolean).join(" · ")
            }
            KitLabel {
                Layout.fillWidth: true
                visible: !!form.record.note
                textFormat: Text.PlainText
                text: form.record.note || ""
                wrapMode: Text.Wrap
            }
            KitLabel {
                Layout.fillWidth: true
                visible: !!form.record.accepted_at
                text: qsTr("Accepted by %1").arg(form.record.recipient || "") + " · " +
                      drawer.workspace.alertTime(handover.site, form.record.accepted_at || "")
            }
            KitField {
                id: note
                objectName: "shiftNote"
                Layout.fillWidth: true
                visible: !form.record.local && !form.record.id && !drawer.historical
                characterLimit: 2048
                label: qsTr("Shift note")
                placeholderText: label
                Connections { target: drawer; function onClosed() { note.clear() } }
            }
            KitLabel {
                Layout.fillWidth: true
                visible: !!handover.error
                text: handover.error
                wrapMode: Text.Wrap
            }
            Flow {
                Layout.fillWidth: true
                spacing: Tokens.space2
                KitButton {
                    objectName: "sendShift"
                    visible: !form.record.local && !form.record.id && !drawer.historical
                    enabled: !handover.busy && !handover.error
                    primary: true
                    text: qsTr("Hand over shift")
                    onClicked: handover.submit(note.text)
                }
                KitButton {
                    objectName: "acceptShift"
                    visible: form.pending && !form.record.mine && !drawer.historical
                    enabled: !handover.busy && !handover.error
                    primary: true
                    text: qsTr("Accept shift")
                    onClicked: handover.accept()
                }
                KitButton {
                    visible: !!form.record.accepted_at && !drawer.historical
                    enabled: !handover.busy
                    text: qsTr("Hand over shift")
                    onClicked: { note.clear(); handover.draft() }
                }
                KitButton {
                    visible: !!handover.error && !drawer.historical
                    text: qsTranslate("AdminDrawer", "Refresh")
                    onClicked: drawer.show(handover.site)
                }
            }
            KitLabel {
                Layout.fillWidth: true
                visible: !handover.busy && !handover.error && !form.record.items?.length
                text: qsTr("No shift events")
            }
            Repeater {
                model: ["open", "claim", "close", "delegate", "bookmark", "export", "offline"]
                delegate: ColumnLayout {
                    id: section
                    required property string modelData
                    readonly property var entries: (form.record.items || []).filter(row => row.kind === modelData)
                    Layout.fillWidth: true
                    visible: entries.length > 0
                    spacing: Tokens.space1
                    AdminDisclosure {
                        id: details
                        Layout.maximumWidth: form.width
                        display: form.width < Tokens.scaled(280) ? AbstractButton.TextOnly : AbstractButton.TextBesideIcon
                        text: drawer.label(section.modelData) + " (" + section.entries.length + ")"
                        checked: section.modelData === "open" || section.modelData === "offline"
                    }
                    Repeater {
                        model: details.checked ? section.entries : []
                        delegate: RowLayout {
                            id: line
                            required property var modelData
                            Layout.fillWidth: true
                            KitLabel {
                                Layout.fillWidth: true
                                textFormat: Text.PlainText
                                wrapMode: Text.Wrap
                                text: [drawer.workspace.points.lookupAt(line.modelData.point_id, drawer.workspace.points.version).name,
                                    line.modelData.kind === "delegate" ? line.modelData.object :
                                    line.modelData.kind === "bookmark" ? drawer.workspace.alertTime(handover.site, line.modelData.object) : "",
                                    line.modelData.count > 1 ? "×" + line.modelData.count : ""].filter(Boolean).join(" · ")
                            }
                            KitButton {
                                visible: ["open","claim","close"].includes(line.modelData.kind)
                                text: qsTranslate("AlertJournal", "Open alert")
                                symbol: "chevron-right"
                                onClicked: {
                                    drawer.close()
                                    drawer.alertRequested(handover.site, line.modelData.object)
                                }
                            }
                        }
                    }
                }
            }

        }
    }
}
