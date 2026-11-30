pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Dialogs
import QtQuick.Layouts
import Bacuri.Vms.Client.Ui

ColumnLayout {
    id: page
    required property Workspace workspace
    property var initialPoints: []
    property string initialTime
    property var initialInterval: ({})
    readonly property real archivePosition: comparisonClock.position
    signal exportRequested(string point, var interval)
    signal exportQueued()
    signal casesRequested(string site, var cameras, var interval, string at)
    property string site
    property var selected: []
    property var cameras: []
    property var query: ({})
    property var region: ({})
    property bool drawingRegion: false
    property string error
    readonly property real start: Date.parse(query.interval?.start || "")
    readonly property real end: Date.parse(query.interval?.end || "")
    readonly property bool hasSearch: cameras.length > 0
    readonly property bool canExportGroup: {
        workspace.points.version
        return cameras.length > 0 && cameras.every(id => workspace.points.lookup(id).can_export)
    }
    spacing: Tokens.space2

    function refreshSite() {
        site = workspace.points.lookup(initialPoints[0] || "").site_id || workspace.siteIds[0] || ""
        selected = initialPoints.filter(id => workspace.points.lookup(id).site_id === site).slice(0, 16)
        siteChoice.currentIndex = workspace.siteIds.indexOf(site)
        scene.attach(workspace, site)
    }
    function initialize() {
        refreshSite()
        if (initialInterval.start) {
            from.text = initialInterval.start
            until.text = initialInterval.end
            if (selected.length) search()
            return
        }
        const at = Date.parse(initialTime)
        const now = isFinite(at) ? at + 30000 : Date.now()
        from.text = new Date(now - (isFinite(at) ? 60000 : 300000)).toISOString()
        until.text = new Date(now).toISOString()
        if (selected.length)
            search()
    }
    Component.onCompleted: initialize()

    function openMaterial(point, interval, at) {
        if (!point || workspace.points.lookup(point).site_id !== site) {
            site = workspace.points.lookup(point).site_id || ""
            siteChoice.currentIndex = workspace.siteIds.indexOf(site)
            scene.attach(workspace, site)
        }
        selected = [point]
        from.text = interval.start
        until.text = interval.end
        initialTime = at
        search()
    }

    function setCameras(ids) {
        selected = ids
        drawingRegion = false
    }
    function search() {
        const left = Date.parse(from.text)
        const right = Date.parse(until.text)
        if (!isFinite(left) || !isFinite(right) || right <= left || right - left > 3600000) {
            error = qsTr("Enter a UTC interval of up to one hour.")
            return
        }
        comparisonClock.playing = false
        error = ""
        drawingRegion = false
        query = {interval: {start: from.text.endsWith("Z") ? from.text : new Date(left).toISOString(),
                            end: until.text.endsWith("Z") ? until.text : new Date(right).toISOString()},
                 motion: motion.checked}
        if (plan.currentValue) query.plan = plan.currentValue
        if (metadata.text.trim()) query.event_query = metadata.text.trim()
        if (motion.checked && region.right !== undefined) query.region = region
        cameras = selected.slice()
        comparisonClock.setRange(left, right)
        for (let index = 0; index < cells.count; ++index)
            cells.itemAt(index)?.reload()
        const at = Date.parse(initialTime)
        if (at >= left && at < right) comparisonClock.seek(at)
        initialTime = ""
    }
    function step(direction) {
        const at = comparisonClock.position
        let next = 0
        for (let i = 0; i < cells.count; ++i) {
            const candidate = cells.itemAt(i)?.adjacent(at, direction) || 0
            if (candidate && (!next || direction * candidate < direction * next))
                next = candidate
        }
        if (next) comparisonClock.seek(next)
    }

    MapScene { id: scene; loadAssets: false }
    InvestigationClock { id: comparisonClock }
    FolderDialog {
        id: exportFolder
        objectName: "groupExportFolder"
        title: qsTr("Choose a destination folder")
        currentFolder: page.workspace.exports.suggestedFolder()
        property var points: []
        property var interval: ({})
        onAccepted: {
            page.error = page.workspace.exports.submitGroup(points, interval.start, interval.end, selectedFolder)
            if (!page.error) page.exportQueued()
        }
    }

    Flow {
        id: filters
        Layout.fillWidth: true
        spacing: Tokens.space2

        KitChoice {
            id: siteChoice
            objectName: "investigationSite"
            width: Math.min(filters.width, Tokens.scaled(275))
            model: page.workspace.siteIds.map(id => ({text: id, value: id}))
            label: qsTr("Site")
            symbol: "link-2"
            visible: count > 1
            onActivated: {
                page.site = currentValue
                page.setCameras([])
                page.cameras = []
                comparisonClock.playing = false
                scene.attach(page.workspace, page.site)
            }
        }
        KitButton {
            id: choosePoints
            objectName: "investigationCameras"
            text: qsTr("Cameras (%1)").arg(page.selected.length)
            symbol: "chevron-down"
            display: AbstractButton.TextBesideIcon
            onClicked: pick.open()
            Menu {
                id: pick
                Instantiator {
                    model: {
                        page.workspace.points.version
                        return page.workspace.points.forSite(page.site)
                    }
                    delegate: MenuItem {
                        required property var modelData
                        text: modelData.name
                        checkable: true
                        checked: page.selected.includes(modelData.id)
                        enabled: checked || page.selected.length < 16
                        onTriggered: page.setCameras(checked ? page.selected.concat([modelData.id])
                                                           : page.selected.filter(id => id !== modelData.id))
                    }
                    onObjectAdded: (index, object) => pick.insertItem(index, object)
                    onObjectRemoved: (index, object) => pick.removeItem(object)
                }
            }
        }
        KitField {
            id: from
            objectName: "investigationStart"
            width: Math.min(filters.width, Tokens.scaled(238))
            label: qsTr("Start (UTC)")
            placeholderText: label
        }
        KitField {
            id: until
            objectName: "investigationEnd"
            width: Math.min(filters.width, Tokens.scaled(238))
            label: qsTr("End (UTC)")
            placeholderText: label
        }
        KitChoice {
            id: plan
            width: Math.min(filters.width, Tokens.scaled(180))
            label: qsTr("Floor plan")
            symbol: "map-pin"
            model: [{text: qsTr("All plans"), value: ""}].concat(
                       scene.surfaces.filter(s => s.plan).map(s => ({text: s.name || s.id, value: s.id})))
        }
        KitField {
            id: metadata
            width: Math.min(filters.width, Tokens.scaled(220))
            label: qsTr("Event or rule")
            placeholderText: label
            maximumLength: 128
        }
        CheckBox {
            id: motion
            text: qsTr("Motion")
        }
        KitButton {
            text: qsTr("Select area")
            symbol: "expand"
            display: AbstractButton.TextBesideIcon
            visible: page.hasSearch && motion.checked
            checked: page.drawingRegion
            onClicked: { comparisonClock.playing = false; page.drawingRegion = !page.drawingRegion }
        }
        KitButton {
            text: qsTr("Clear area")
            visible: page.region.right !== undefined && motion.checked
            onClicked: page.region = ({})
        }
        KitButton {
            objectName: "investigationSearch"
            text: qsTr("Search")
            primary: true
            symbol: "search"
            display: AbstractButton.TextBesideIcon
            enabled: page.selected.length > 0
            onClicked: page.search()
        }
        KitButton {
            objectName: "investigationExportGroup"
            text: qsTr("Export selected cameras")
            display: AbstractButton.TextBesideIcon
            symbol: "file-down"
            visible: page.hasSearch
            enabled: page.canExportGroup
            onClicked: {
                exportFolder.points = page.cameras.slice()
                exportFolder.interval = page.query.interval
                exportFolder.open()
            }
        }
        KitButton {
            objectName: "investigationCasesButton"
            text: qsTr("Investigation cases")
            symbol: "clipboard-list"
            display: AbstractButton.TextBesideIcon
            enabled: !!page.site
            onClicked: page.casesRequested(page.site, page.cameras, page.query.interval || {},
                page.hasSearch ? new Date(comparisonClock.position).toISOString() : "")
        }
    }

    KitLabel { visible: !!page.error; text: page.error; Layout.fillWidth: true }

    GridLayout {
        Layout.fillWidth: true
        Layout.fillHeight: true
        Layout.minimumHeight: 0
        columns: Math.max(1, Math.ceil(Math.sqrt(cells.count)))
        rowSpacing: Tokens.space1
        columnSpacing: Tokens.space1

        Repeater {
            id: cells
            model: page.cameras.length
            delegate: InvestigationCell {
                required property int index
                objectName: "investigationCell-" + pointId
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.preferredWidth: 1
                Layout.preferredHeight: 1
                workspace: page.workspace
                pointId: page.cameras[index] || ""
                topology: scene
                onSwitchCamera: point => {
                    const order = page.cameras.slice()
                    order[index] = point
                    page.cameras = order
                }
                clock: comparisonClock
                query: page.query
                interactiveRegion: page.drawingRegion
                onSelectedRegion: area => {
                    page.region = area
                    motion.checked = true
                    page.search()
                }
                onExportRequested: (point, interval) => page.exportRequested(point, interval)
            }
        }
    }

    RowLayout {
        visible: page.hasSearch
        Layout.fillWidth: true
        KitButton {
            objectName: "investigationPlayback"
            symbol: comparisonClock.playing ? "pause" : "play"
            text: comparisonClock.playing ? qsTr("Pause playback") : qsTr("Resume playback")
            onClicked: comparisonClock.playing = !comparisonClock.playing
        }
        KitButton {
            objectName: "investigationPrevious"
            symbol: "arrow-left"
            text: qsTr("Previous frame")
            onClicked: page.step(-1)
        }
        KitButton {
            objectName: "investigationNext"
            symbol: "chevron-right"
            text: qsTr("Next frame")
            onClicked: page.step(1)
        }
        Slider {
            id: rail
            objectName: "investigationTimeline"
            Layout.fillWidth: true
            Accessible.name: qsTr("Common UTC timeline")
            from: 0
            to: Math.max(0, page.end - page.start) || 0
            value: comparisonClock.position - page.start || 0
            onMoved: {
                if (!pressed) comparisonClock.seek(page.start + value)
                else if (!scrub.running) scrub.start()
            }
            onPressedChanged: {
                if (pressed) comparisonClock.playing = false
                else {
                    scrub.stop()
                    comparisonClock.seek(page.start + value)
                }
            }
            Timer {
                id: scrub
                interval: 120
                onTriggered: if (rail.pressed) comparisonClock.preview(page.start + rail.value)
            }
        }
        KitLabel {
            text: comparisonClock.position ? new Date(comparisonClock.position).toISOString().slice(11, 23) + " UTC" : ""
        }
        KitChoice {
            objectName: "investigationRate"
            label: qsTr("Playback speed")
            symbol: "clock"
            model: [0.25, 0.5, 1, 2, 4].map(value => ({text: value + "×", value: value}))
            currentIndex: 2
            onActivated: comparisonClock.rate = currentValue
        }
    }
}
