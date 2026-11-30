pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Controls.impl
import QtQuick.Layouts
import Bacuri.Vms.Client.Ui

ColumnLayout {
    id: page
    required property Workspace workspace
    required property string initialTarget
    signal taskRequested(string site, string id)
    signal handoverRequested(string site, string station, string id)
    signal exportRequested(string point, var interval, string alert)
    signal play(string point, var interval, string at)
    property string site
    property string selectedAlert
    property var rows: []
    property string status
    property bool journal: false
    property bool editing: drawer.visible && visible
    property bool returnCard: false
    property bool focusArchive: false
    property string archiveNotice
    property string journalTarget
    property string journalQuery
    property bool initialized: false
    readonly property real listHeight: Math.min(Tokens.scaled(470), Math.max(Tokens.scaled(160), (Window.window?.height || 540) * 0.60))
    spacing: Tokens.space2

    function recoveryCard() {
        if (!drawer.visible && !returnCard) return {}
        const point = work.card.point_id || rows.find(row => row.id === selectedAlert)?.point_id
        return point ? {site: site, id: selectedAlert, point: point} : {}
    }
    property string recoveryFocus
    function restoreCardFocus() {
        if (!recoveryFocus || !drawer.opened || work.busy || !work.card.alert_id) return
        const target = page.Window.window.navigation.findTarget(drawer.contentItem, recoveryFocus)
        if (!target?.visible || !target.enabled) return
        target.forceActiveFocus(Qt.OtherFocusReason)
        recoveryFocus = ""
    }
    function restoreCard(id, behind, focusId) {
        recoveryFocus = behind ? "" : focusId
        if (!behind) { showCard(id, tabs); return }
        selectedAlert = id
        returnCard = true
        work.select(id)
    }
    function sync() {
        status = workspace.alertFeedState(site)
        const fresh = workspace.alertFeed(site)
        if (JSON.stringify(rows) === JSON.stringify(fresh)) return
        const index = feed.indexAt(1,feed.contentY + 1)
        const anchor = index > 0 && rows[index] ? rows[index].id : ""
        rows = fresh
        if (anchor) {
            const pos = fresh.findIndex(r => r.id === anchor)
            if (pos >= 0) feed.positionViewAtIndex(pos,ListView.Beginning)
        }
    }
    function openTarget(scope, id) {
        if (!workspace.alertSites.includes(scope)) return
        if (site !== scope) {
            site = scope
            work.attach(workspace,site)
            workspace.watchAlerts(site)
            sync()
            if (journal) work.find("", "")
        }
        if (id) showCard(id, tabs)
    }
    function showCard(id, opener) {
        selectedAlert = id
        if (!journal) {
            const index = rows.findIndex(row => row.id === id)
            if (index >= 0) feed.positionViewAtIndex(index, ListView.Contain)
        }
        focusArchive = false
        archiveNotice = ""
        work.select(id)
        drawer.showFrom(opener)
    }
    function search(query, target) {
        journalQuery = query
        journalTarget = target
        work.find(query,target)
    }
    function openJournal(id) {
        journal = true
        drawer.close()
        page.search("",id)
    }
    function loadTarget() {
        const parts = initialTarget.split("/")
        openTarget(parts[0] || workspace.alertSites[0],parts[1] || "")
    }
    Component.onCompleted: { initialized = true; loadTarget() }
    onInitialTargetChanged: if (initialized && visible) loadTarget()
    onVisibleChanged: if (visible && returnCard) Qt.callLater(() => {
        if (!page.visible || !page.returnCard) return
        page.returnCard = false
        if (work.alert) { page.focusArchive = true; drawer.open(); work.refresh() }
    })
    Connections {
        target: page.workspace
        function onCommandObjectsChanged() { page.sync() }
        function onPointsChanged() { page.sync() }
        function onChanged() {
            if (page.workspace.alertSites.length && !page.workspace.alertSites.includes(page.site))
                page.openTarget(page.workspace.alertSites[0],"")
        }
    }
    AlertWork {
        id: work; objectName: "alertWork"
        onInvalidated: {
            drawer.close(); page.returnCard = false; page.archiveNotice = ""
            page.selectedAlert = ""
            page.journalTarget = ""; page.journalQuery = ""
        }
        onArchiveReady: (point, interval, at) => {
            if (!page.visible || !drawer.visible) return
            page.returnCard = true
            conceal()
            drawer.close()
            page.play(point,interval,at)
        }
        onArchiveStatus: (state,reason) => page.archiveNotice = [AlertLabels.archive(state),AlertLabels.archive(reason)].filter(Boolean).join(" · ")
    }
    Flow {
        Layout.fillWidth: true; spacing: Tokens.space2
        KitSegmentedControl {
            id: tabs; objectName: "alertTabs"; compact: true
            label: qsTr("Alerts"); labels: [qsTr("Feed"), qsTr("Action journal")]
            currentIndex: page.journal ? 1 : 0
            onSelected: i => {
                if (page.journal === (i === 1)) return
                page.journal = i === 1
                if (page.journal && !work.journal.length) page.search(page.journalQuery,page.journalTarget)
            }
        }
        KitChoice {
            visible: page.workspace.alertSites.length > 1
            symbol: "link-2"; label: qsTr("Site")
            model: page.workspace.alertSites.map(s => ({text:s,value:s}))
            currentIndex: model.findIndex(s => s.value === page.site)
            onActivated: page.openTarget(currentValue,"")
        }
    }
    KitLabel {
        visible: !page.journal && (page.status !== "online" || !page.rows.length)
        text: page.status === "denied" ? qsTr("Access denied") : page.status === "reconnecting" ? qsTr("Reconnecting to the alert feed") :
              page.status !== "online" ? qsTr("Loading alerts") : qsTr("No alerts")
        Accessible.role: Accessible.StaticText
    }
    ListView {
        id: feed; objectName: "alertFeed"; visible: !page.journal && count > 0
        Layout.fillWidth: true; Layout.preferredHeight: Math.min(contentHeight,page.listHeight)
        clip: true; spacing: Tokens.space1
        Accessible.role: Accessible.List
        Accessible.name: qsTr("Feed")
        model: page.rows; ScrollBar.vertical: ScrollBar {}
        delegate: AlertListItem {
            id: entry
            required property var modelData
            objectName: "alert-" + modelData.id
            selected: page.selectedAlert === modelData.id
            Accessible.name: [modelData.point_name, kind.text, stateLabel.text, time.text].join(" · ")
            onSelectionRequested: page.selectedAlert = modelData.id
            onClicked: page.showCard(modelData.id,this)
            contentItem: RowLayout {
                spacing: Tokens.space3
                IconLabel {
                    icon.source: "qrc:/design/icons/bell-ring.svg"
                    icon.width: Tokens.scaled(20); icon.height: Tokens.scaled(20); icon.color: Tokens.action
                    Accessible.ignored: true
                }
                ColumnLayout {
                    Layout.fillWidth: true; Layout.minimumWidth: 0; spacing: 0
                    KitLabel {
                        Layout.fillWidth: true; Layout.minimumWidth: 0
                        text: entry.modelData.point_name; textFormat: Text.PlainText; font.weight: Font.DemiBold
                        maximumLineCount: 1; elide: Text.ElideRight; Accessible.ignored: true
                    }
                    KitLabel {
                        id: kind; secondary: true; typeSize: Tokens.textCaption; Accessible.ignored: true
                        text: entry.modelData.type === "motion" ? qsTr("Motion") : entry.modelData.type || ""
                    }
                }
                ColumnLayout {
                    spacing: 0
                    KitLabel {
                        id: stateLabel; Layout.alignment: Qt.AlignRight; typeSize: Tokens.textControl
                        text: [entry.modelData.priority === "critical" && qsTranslate("SiteAdministrationPage","Critical priority"), AlertLabels.state(entry.modelData.work_state || "new")].filter(Boolean).join(" · "); Accessible.ignored: true
                    }
                    KitLabel {
                        id: time; secondary: true; typeSize: Tokens.textCaption
                        text: page.workspace.alertTime(page.site,entry.modelData.observed_at); Accessible.ignored: true
                    }
                }
                IconLabel {
                    icon.source: "qrc:/design/icons/chevron-right.svg"
                    icon.width: Tokens.scaled(16); icon.height: Tokens.scaled(16); icon.color: Tokens.muted
                    Accessible.ignored: true
                }
            }
        }
    }
    AlertJournal {
        visible: page.journal; Layout.fillWidth: true
        controller: work; workspace: page.workspace; site: page.site
        filterAlert: page.journalTarget; query: page.journalQuery; listHeight: page.listHeight
        onSearch: (query,target) => page.search(query,target)
        onHandoverRequested: (station, id) => page.handoverRequested(page.site, station, id)
        onOpenCard: (id,opener) => page.showCard(id,opener)
    }
    AdminDrawer {
        id: drawer; objectName: "alertDrawer"; title: qsTr("Alert"); workspace: page.workspace; preferredWidth: 520
        onOpened: Qt.callLater(page.restoreCardFocus)
        Connections { target: work; function onChanged() { if (page.recoveryFocus) Qt.callLater(page.restoreCardFocus) } }
        onClosed: {
            if (page.returnCard || visible) return
            work.dismiss()
            if (!opener && page.visible && !page.journal && page.selectedAlert) {
                const index = page.rows.findIndex(row => row.id === page.selectedAlert)
                if (index >= 0) {
                    feed.currentIndex = index
                    feed.currentItem?.forceActiveFocus(Qt.PopupFocusReason)
                }
            }
        }
        body: Component {
            AlertCard { Component.onCompleted: drawer.initialFocus = page.focusArchive ? archiveButton : null; controller: work; workspace: page.workspace; site: page.site; archiveNotice: page.archiveNotice; onJournalRequested: page.openJournal(work.alert)
                onTaskRequested: id => { drawer.close(); page.taskRequested(page.site, id) }
                onExportRequested: (point, interval, alert) => { drawer.close(); page.exportRequested(point, interval, alert) }
            }
        }
    }
}
