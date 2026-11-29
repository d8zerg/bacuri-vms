pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import Bacuri.Vms.Client.Ui
import org.freedesktop.gstreamer.Qt6GLVideoItem

ColumnLayout {
    id: page
    objectName: "cameraSetupPage"
    required property Workspace workspace
    signal helpRequested(string cause)
    property string site: workspace.adminSites[0] || ""
    property bool onvif: false
    property bool replacing: false
    property bool dirty: false
    property bool searched: false
    property bool newRecording: false
    property bool seenFrame: false
    property bool confirmed: false
    readonly property string activeId: setup.camera.id || ""
    readonly property bool applied: !!activeId && setup.camera.state === "applied" &&
                                     setup.camera.desired_revision === setup.camera.applied_revision
    readonly property bool pointAvailable: {
        workspace.points.version
        return !!setup.camera.point_id && !!workspace.points.lookup(setup.camera.point_id).id
    }
    readonly property bool editable: !setup.busy && !setup.retryPending
    spacing: Tokens.space2
    function clearPlayback() {
        newRecording = false
        seenFrame = false
        confirmed = false
        player.close()
    }
    function edited() {
        dirty = true
        clearPlayback()
    }
    function loadForm() {
        nameField.text = setup.camera.name || ""
        mainField.text = setup.camera.main_url || ""
        subField.text = setup.camera.secondary_url || ""
        account.text = ""
        password.text = ""
        removePassword.checked = false
        onvif = false
        replacing = false
        setup.clearInspection()
        dirty = false
        searched = false
        clearPlayback()
    }
    function profileRows(mainUrl: string): var {
        const profiles = setup.inspection.profiles || []
        const main = profiles.find(p => p.url === mainUrl)
        return profiles.filter(p => !mainUrl || (main && p.url !== mainUrl && p.channel === main.channel)).map(p => ({
            value: p.url, text: [p.channel, p.name, p.codec?.toUpperCase(), p.width && p.height ? p.width + "×" + p.height : ""].filter(Boolean).join(" · ")
        }))
    }
    function streamIssue(issue: string): string {
        if (issue === "certificate_error") return qsTr("Untrusted camera certificate")
        if (issue === "incompatible") return qsTr("Incompatible stream")
        return qsTr("No specific fault reported")
    }
    CameraSetup {
        id: setup
        objectName: "cameraSetup"
        onFormLoaded: page.loadForm()
        onInvalidatePlayback: page.clearPlayback()
        onPreviousReady: (interval, binding) => player.openBound(page.workspace, camera.point_id, interval, binding)
        onRevisionVerified: if (page.newRecording && page.seenFrame) page.confirmed = true
    }
    Component.onCompleted: setup.attach(workspace, site)
    component Field: KitField {
        Layout.fillWidth: true
        placeholderText: label
        onTextEdited: page.edited()
    }
    component Heading: KitLabel {
        Layout.fillWidth: true
        font.weight: Font.DemiBold
        textFormat: Text.PlainText
    }
    KitChoice {
        label: qsTr("Site")
        symbol: "link-2"
        visible: page.workspace.adminSites.length > 1
        Layout.fillWidth: true
        model: page.workspace.adminSites.map(s => ({text: s, value: s}))
        onActivated: {
            page.site = currentValue
            setup.attach(page.workspace, page.site)
            page.loadForm()
        }
    }
    KitChoice {
        id: cameraChoice
        objectName: "setupCameraChoice"
        Layout.fillWidth: true
        enabled: page.editable
        label: qsTr("Camera")
        symbol: "cctv"
        model: [{text: qsTr("Add camera"), value: ""}].concat(setup.cameras.map(c => ({text: c.name, value: c.id})))
        currentIndex: Math.max(0, model.findIndex(row => row.value === page.activeId))
        onActivated: setup.select(currentValue)
    }
    Flickable {
        id: toolbar
        readonly property bool compact: width < Tokens.scaled(660)
        Layout.fillWidth: true
        implicitHeight: actions.implicitHeight + (contentWidth > width ? horizontalBar.height : 0)
        contentWidth: actions.implicitWidth
        contentHeight: actions.implicitHeight
        flickableDirection: Flickable.HorizontalFlick
        boundsBehavior: Flickable.StopAtBounds
        clip: true
        ScrollBar.horizontal: ScrollBar { id: horizontalBar; policy: ScrollBar.AsNeeded }
        Connections {
            target: page.Window.window
            function onActiveFocusItemChanged() {
                const focus = page.Window.window?.activeFocusItem
                if (!focus || toolbar.contentWidth <= toolbar.width) return
                for (let p = focus; p; p = p.parent) {
                    if (p !== actions) continue
                    const x = focus.mapToItem(actions, 0, 0).x
                    if (x < toolbar.contentX) toolbar.contentX = x
                    else if (x + focus.width > toolbar.contentX + toolbar.width)
                        toolbar.contentX = x + focus.width - toolbar.width
                    break
                }
            }
        }
        RowLayout {
            id: actions
            spacing: toolbar.compact ? Tokens.space1 / 2 : Tokens.space2
            KitSegmentedControl {
                vertical: false
                compact: toolbar.compact
                objectName: "cameraChange"
                icons: toolbar.compact ? ["qrc:/design/icons/pencil.svg"] : []
                label: qsTr("Change camera")
                labels: toolbar.compact ? [qsTr("Edit"), qsTr("Replace")] : accessibleLabels
                accessibleLabels: [qsTr("Edit"), qsTr("Replace camera")]
                visible: !!page.activeId
                enabled: page.editable
                currentIndex: page.replacing ? 1 : 0
                onSelected: i => {
                    page.loadForm()
                    page.replacing = i === 1
                    if (page.replacing) {
                        mainField.clear()
                        subField.clear()
                        page.edited()
                    }
                }
            }
            KitSegmentedControl {
                vertical: false
                compact: toolbar.compact
                objectName: "cameraSource"
                label: qsTr("Connection method")
                labels: toolbar.compact ? [qsTr("Manual"), "ONVIF"] : accessibleLabels
                accessibleLabels: [qsTr("Manual entry"), qsTr("ONVIF discovery")]
                currentIndex: page.onvif ? 1 : 0
                enabled: page.editable
                onSelected: i => { page.onvif = i === 1; page.edited() }
            }
            KitButton {
                objectName: "discoverCameras"
                visible: page.onvif
                symbol: "search"
                text: qsTr("Find ONVIF cameras")
                enabled: page.editable
                onClicked: { page.searched = true; setup.discover() }
            }
            KitButton {
                objectName: "inspectCamera"
                visible: page.onvif && device.count > 0
                enabled: page.editable && account.text.length > 0
                horizontalPadding: toolbar.compact ? Tokens.space1 : Tokens.space3
                text: toolbar.compact ? qsTr("Profiles") : qsTr("Read profiles")
                Accessible.name: qsTr("Read profiles")
                onClicked: setup.inspect(device.currentIndex, account.text, password.text)
            }
        }
    }
    GridLayout {
        Layout.fillWidth: true
        columns: page.width >= Tokens.scaled(740) ? 2 : 1
        columnSpacing: Tokens.space3
        rowSpacing: Tokens.space3
        ColumnLayout {
            Layout.fillWidth: true
            Layout.preferredWidth: 420
            Layout.alignment: Qt.AlignTop
            spacing: Tokens.space2
            ColumnLayout {
                Layout.fillWidth: true
                visible: page.onvif
                KitLabel {
                    visible: page.searched && !setup.busy && !setup.devices.length && !setup.cause
                    text: qsTr("No cameras found")
                }
                KitChoice {
                    id: device
                    objectName: "onvifDevice"
                    visible: model.length > 0
                    Layout.fillWidth: true
                    enabled: page.editable
                    label: qsTr("Discovered camera")
                    symbol: "cctv"
                    model: setup.devices.map(d => ({text: d.device_service, value: d.selection}))
                    onActivated: { setup.clearInspection(); page.edited() }
                }
            }
            Field { id: nameField; objectName: "cameraName"; enabled: page.editable; label: qsTr("Camera name"); maximumLength: 256 }
            Field { id: account; objectName: "cameraUser"; enabled: page.editable; label: qsTr("Camera username"); maximumLength: 128; onTextEdited: setup.clearInspection() }
            Field {
                id: password; objectName: "cameraPassword"; enabled: page.editable
                label: qsTr("Camera password"); maximumLength: 1024; echoMode: TextInput.Password; onTextEdited: setup.clearInspection()
            }
            CheckBox {
                id: removePassword
                visible: !!setup.camera.has_credentials && !page.replacing && !account.text && !page.onvif
                enabled: page.editable
                text: qsTr("Remove stored credentials")
                onToggled: page.edited()
            }
            KitLabel {
                visible: page.onvif && !!setup.inspection.model
                Layout.fillWidth: true
                textFormat: Text.PlainText
                text: [setup.inspection.manufacturer, setup.inspection.model, setup.inspection.serial].filter(Boolean).join(" · ")
            }
            Heading { text: qsTr("Main stream") }
            KitChoice {
                id: mainProfile; objectName: "mainProfile"; Layout.fillWidth: true
                visible: page.onvif; enabled: page.editable
                label: qsTr("Main stream"); symbol: "radio"; model: page.profileRows("")
                onActivated: page.edited()
            }
            Field { id: mainField; objectName: "mainUrl"; visible: !page.onvif; enabled: page.editable; label: qsTr("Main RTSP or RTSPS address"); maximumLength: 2048 }
            Heading { text: qsTr("Secondary stream") }
            KitChoice {
                id: subProfile; objectName: "subProfile"; Layout.fillWidth: true
                visible: page.onvif; enabled: page.editable
                label: qsTr("Secondary stream"); symbol: "monitor"; model: page.profileRows(mainProfile.currentValue || "")
                onActivated: page.edited()
            }
            KitLabel {
                visible: page.onvif && !!mainProfile.currentValue && subProfile.count === 0
                Layout.fillWidth: true
                text: qsTr("No compatible secondary profile")
            }
            Field { id: subField; objectName: "secondaryUrl"; visible: !page.onvif; enabled: page.editable; label: qsTr("Secondary RTSP or RTSPS address"); maximumLength: 2048 }
            KitButton {
                objectName: "saveCamera"
                visible: !setup.retryPending
                primary: true
                text: page.replacing ? qsTr("Replace camera") : page.activeId ? qsTr("Save changes") : qsTr("Add camera")
                enabled: page.editable && !setup.conflict && !!nameField.text.trim() &&
                         (page.onvif ? !!mainProfile.currentValue && !!subProfile.currentValue : !!mainField.text && !!subField.text)
                onClicked: setup.save(nameField.text, page.onvif ? mainProfile.currentValue : mainField.text,
                                      page.onvif ? subProfile.currentValue : subField.text, account.text, password.text,
                                      page.onvif, page.replacing, removePassword.visible && removePassword.checked)
            }
            KitButton {
                visible: setup.retryPending && !setup.busy
                text: qsTr("Retry registration")
                onClicked: setup.retryRegistration()
            }
        }
        ColumnLayout {
            Layout.alignment: Qt.AlignTop
            Layout.fillWidth: true
            Layout.preferredWidth: page.activeId || setup.cause ? 360 : 0
            visible: !!page.activeId || !!setup.cause || setup.busy
            spacing: Tokens.space2
            KitLabel { visible: setup.busy; text: qsTr("Contacting site…") }
            Heading {
                visible: !!page.activeId
                text: setup.camera.state === "applied" ? qsTr("Configuration applied") :
                      setup.camera.state === "rejected" ? qsTr("Configuration rejected") : qsTr("Applying configuration")
            }
            KitLabel {
                visible: !!page.activeId
                Layout.fillWidth: true
                text: qsTr("Desired revision %1 · Applied revision %2").arg(setup.camera.desired_revision || "").arg(setup.camera.applied_revision || qsTr("Pending"))
            }
            KitLabel {
                visible: !!setup.camera.apply_failure
                text: setup.camera.apply_failure === "source_unreachable" ? qsTr("Camera unreachable") :
                      setup.camera.apply_failure === "incompatible_profiles" ? qsTr("Incompatible stream") : qsTr("Invalid configuration")
            }
            KitLabel { visible: !!setup.cause; Layout.fillWidth: true; text: setup.cause ? page.workspace.describeError(setup.cause) + " (" + setup.cause + ")" : ""; textFormat: Text.PlainText }
            RowLayout {
                visible: !!setup.cause || !!page.activeId
                KitButton {
                    objectName: "reloadCamera"
                    symbol: "rotate-cw"; text: qsTr("Reload configuration")
                    enabled: page.editable
                    onClicked: setup.reload()
                }
                KitButton { objectName: "streamDiagnostics"; visible: !!page.activeId; enabled: page.editable; symbol: "scan-line"; text: qsTr("Stream diagnostics"); onClicked: setup.diagnostics() }
                KitButton { visible: !!setup.cause || !!setup.issues.main; symbol: "circle-help"; text: qsTr("Help"); onClicked: page.helpRequested(setup.cause) }
            }
            KitLabel {
                Layout.fillWidth: true
                visible: !!setup.issues.main
                text: qsTr("Main stream: %1").arg(page.streamIssue(setup.issues.main || ""))
            }
            KitLabel {
                Layout.fillWidth: true
                visible: !!setup.issues.secondary
                text: qsTr("Secondary stream: %1").arg(page.streamIssue(setup.issues.secondary || ""))
            }
            KitButton {
                objectName: "newCameraRecording"
                text: qsTr("Check new recording")
                visible: !!page.activeId
                enabled: page.pointAvailable && page.applied && page.editable && !page.dirty && !setup.conflict && !!setup.camera.binding_revision
                onClicked: {
                    page.clearPlayback()
                    page.newRecording = true
                    player.openFresh(page.workspace, setup.camera.point_id, setup.camera.binding_revision)
                }
            }
            KitButton {
                objectName: "previousCameraRecording"
                visible: !!page.activeId && setup.camera.binding_revision !== "1"
                enabled: page.pointAvailable && page.editable && !page.dirty
                text: qsTr("Open previous recording")
                onClicked: setup.previous()
            }
            KitLabel {
                Layout.fillWidth: true
                visible: player.playbackState === ArchivePlayer.Loading || player.playbackState === ArchivePlayer.Unavailable
                text: player.playbackState === ArchivePlayer.Loading ? qsTr("Waiting for a complete recorded block…") : player.failure || qsTr("Recording unavailable")
            }
            KitLabel {
                visible: player.playbackState === ArchivePlayer.Paused && !!player.position
                Layout.fillWidth: true
                text: visible ? (page.newRecording ? qsTr("New recording · %1") : qsTr("Previous recording · %1"))
                                .arg(Qt.formatDateTime(player.position, "yyyy-MM-dd hh:mm:ss t")) : ""
            }
            ArchivePlayer {
                id: player
                objectName: "commissioningPlayer"
                Layout.fillWidth: true
                Layout.preferredHeight: visible ? width * 9 / 16 : 0
                visible: playbackState === ArchivePlayer.Loading || playbackState === ArchivePlayer.Playing || playbackState === ArchivePlayer.Paused
                surface: GstGLQt6VideoItem {
                    parent: player
                    width: Math.max(1, player.width)
                    height: Math.max(1, player.height)
                }
                onChanged: {
                    if (playbackState === ArchivePlayer.Playing || playbackState === ArchivePlayer.Paused) {
                        if (page.newRecording) page.seenFrame = true
                        if (playbackState === ArchivePlayer.Playing) player.togglePlayback()
                    } else if (playbackState === ArchivePlayer.Unavailable) {
                        page.seenFrame = false
                        page.confirmed = false
                    }
                }
            }
            KitButton {
                objectName: "confirmRecording"
                visible: page.newRecording
                enabled: page.seenFrame && page.editable && !setup.conflict && !page.confirmed
                primary: enabled
                text: page.confirmed ? qsTr("Recording confirmed") : qsTr("Confirm recording")
                onClicked: setup.verifyRevision()
            }
        }
    }
}
