pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Dialogs
import QtQuick.Layouts
import Bacuri.Vms.Client.Ui

Popup {
    id: panel
    required property Workspace workspace
    property string caseSite
    readonly property string caseId: visible ? cases.current.id || "" : ""
    property string bookmarkTime
    property bool formDirty: false
    property string releaseError
    signal recordingRequested(string point, var interval, string at)
    signal releaseQueued()

    parent: Overlay.overlay
    width: Math.min(parent.width - 2 * Tokens.space2, Tokens.scaled(820))
    height: Math.min(parent.height - 2 * Tokens.space2, body.implicitHeight + 2 * padding)
    x: Math.round((parent.width - width) / 2)
    y: Math.round((parent.height - height) / 2)
    padding: Tokens.space3
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape
    background: Rectangle { color: Tokens.surface; radius: Tokens.radius; border.color: Tokens.line }

    function show(site, id, cameras, interval, at) {
        caseSite = site
        bookmarkTime = at || ""
        open()
        cases.start(workspace, site, id, cameras || [], interval || {})
    }
    onClosed: cases.close()

    InvestigationCases {
        id: cases
        objectName: "investigationCases"
        onAccessLost: panel.close()
        onDraftOpened: {
            number.text = cases.current.number || ""
            notes.text = cases.current.notes || ""
            expiry.text = cases.current.expires_at || new Date(Date.now() + 7 * 86400000).toISOString()
            protection.text = ""
            releaseReason.text = ""
            audio.checked = false
            releaseMode.currentIndex = 0
            destination.text = panel.workspace.exports.localPath(panel.workspace.exports.suggestedFile())
            panel.formDirty = false
            panel.releaseError = ""
            markEditor.index = -1
        }
    }
    FileDialog {
        id: savePackage
        objectName: "caseExportFile"
        title: qsTr("Save signed case package")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "tar"
        nameFilters: [qsTr("Export packages (*.tar)")]
        onAccepted: destination.text = panel.workspace.exports.localPath(selectedFile)
    }

    ColumnLayout {
        id: body
        anchors.fill: parent
        spacing: Tokens.space2
        RowLayout {
            Layout.fillWidth: true
            KitLabel { Layout.fillWidth: true; text: qsTr("Investigation case"); font.bold: true }
            KitButton { text: qsTr("Close"); symbol: "circle-x"; onClicked: panel.close() }
        }
        RowLayout {
            Layout.fillWidth: true
            KitChoice {
                id: caseChoice
                objectName: "caseChoice"
                Layout.fillWidth: true
                label: qsTr("Case")
                symbol: "clipboard-list"
                enabled: !cases.busy
                model: [{text: qsTr("New case"), value: ""}].concat(cases.cases.map(c => ({text: c.number, value: c.id})))
                currentIndex: Math.max(0, model.findIndex(c => c.value === (cases.current.id || "")))
                onActivated: cases.select(currentValue)
            }
            KitButton {
                text: qsTr("Add selected intervals")
                symbol: "plus"
                display: AbstractButton.TextBesideIcon
                enabled: !cases.busy
                onClicked: cases.addSelection()
            }
        }
        ScrollView {
            id: scroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.preferredHeight: form.implicitHeight
            contentWidth: availableWidth
            clip: true
            ColumnLayout {
                id: form
                width: scroll.availableWidth
                spacing: Tokens.space2
                GridLayout {
                    Layout.fillWidth: true
                    columns: width > Tokens.scaled(570) ? 2 : 1
                    columnSpacing: Tokens.space2
                    KitField {
                        id: number
                        objectName: "caseNumber"
                        Layout.fillWidth: true
                        label: qsTr("Case number")
                        placeholderText: label
                        maximumLength: 64
                        onTextEdited: panel.formDirty = true
                    }
                    KitChoice {
                        id: assignee
                        objectName: "caseAssignee"
                        Layout.fillWidth: true
                        label: qsTr("Assignee")
                        symbol: "user-round"
                        model: cases.recipients.map(r => ({text: r.name, value: r.id}))
                        currentIndex: {
                            const index = model.findIndex(r => r.value === (cases.current.assignee || panel.workspace.userId))
                            return index >= 0 ? index : model.length === 1 ? 0 : -1
                        }
                        onActivated: panel.formDirty = true
                    }
                    KitField {
                        id: expiry
                        objectName: "caseExpiry"
                        Layout.fillWidth: true
                        label: qsTr("Protect until (UTC)")
                        placeholderText: label
                        onTextEdited: panel.formDirty = true
                    }
                    KitField {
                        id: protection
                        objectName: "caseProtection"
                        Layout.fillWidth: true
                        label: qsTr("Protection reason")
                        placeholderText: label
                        maximumLength: 512
                        onTextEdited: panel.formDirty = true
                    }
                }
                KitLabel { text: qsTr("Notes"); secondary: true }
                TextArea {
                    id: notes
                    objectName: "caseNotes"
                    Layout.fillWidth: true
                    Layout.preferredHeight: Tokens.scaled(72)
                    wrapMode: Text.Wrap
                    Accessible.name: qsTr("Notes")
                    color: Tokens.ink
                    placeholderTextColor: Tokens.muted
                    background: Rectangle { color: Tokens.raised; border.color: notes.activeFocus ? Tokens.focus : Tokens.line }
                    onTextChanged: if (activeFocus) panel.formDirty = true
                }
                Repeater {
                    model: cases.materials
                    ColumnLayout {
                        id: material
                        required property var modelData
                        required property int index
                        readonly property var status: cases.materialStatus.index === index ? cases.materialStatus : ({})
                        readonly property var delivery: cases.releaseOptions.materials?.[index] || ({})
                        Layout.fillWidth: true
                        RowLayout {
                            Layout.fillWidth: true
                            KitButton {
                                objectName: "caseMaterial-" + material.index
                                text: (panel.workspace.points.lookup(material.modelData.point_id).name || material.modelData.point_id)
                                    + " · " + material.modelData.interval.start + " - " + material.modelData.interval.end
                                Layout.fillWidth: true
                                onClicked: {
                                    markEditor.index = material.index
                                    bookmarkAt.text = panel.bookmarkTime || material.modelData.interval.start
                                    cases.inspect(material.index)
                                }
                            }
                            KitButton {
                                text: qsTr("Open recording")
                                symbol: "archive"
                                onClicked: {
                                    panel.recordingRequested(material.modelData.point_id, material.modelData.interval,
                                                             material.modelData.interval.start)
                                    panel.close()
                                }
                            }
                            KitButton {
                                text: qsTr("Remove material")
                                symbol: "circle-x"
                                enabled: !cases.busy
                                onClicked: { markEditor.index = -1; cases.removeMaterial(material.index) }
                            }
                        }
                        KitLabel {
                            Layout.fillWidth: true
                            visible: !!material.status.hold
                            text: {
                                const state = material.status.hold
                                const info = state === "active" ? qsTr("Protection active") : state === "expired" ? qsTr("Protection expired")
                                    : state === "unsaved" ? qsTr("Protection pending save") : state === "loading" ? qsTr("Checking protection…")
                                    : qsTr("Protection status unavailable")
                                const archiveState = material.status.archiveError || (material.status.archiveReady
                                    ? material.status.archive.some(row => row.state === "recorded")
                                        ? material.status.archive.every(row => row.state === "recorded") ? qsTr("Recording available") : qsTr("Recording partially available")
                                        : qsTr("Recording unavailable")
                                    : qsTr("Checking archive…"))
                                return [info, material.status.reason, archiveState].filter(Boolean).join(" · ")
                            }
                        }
                        KitLabel {
                            Layout.fillWidth: true
                            visible: !!material.delivery.point_id
                            text: qsTr("Masks: %1 · %2").arg(material.delivery.masks?.length || 0).arg(
                                material.delivery.audio ? qsTr("Sound available") : qsTr("Sound unavailable"))
                            secondary: true
                        }
                        KitLabel {
                            Layout.fillWidth: true
                            visible: !!material.status.hold && (material.delivery.sources?.length || 0) > 0
                            text: (material.delivery.sources || []).map(source => qsTr("Recording node %1 · Camera %2")
                                .arg(source.node_id).arg(source.device_id)).join("\n")
                            secondary: true
                            textFormat: Text.PlainText
                        }
                        KitLabel {
                            Layout.fillWidth: true
                            visible: !!material.status.hold && (material.delivery.masks?.length || 0) > 0
                            text: (material.delivery.masks || []).map(mask =>
                                [mask.left, mask.top, mask.right, mask.bottom].map(v => Math.round(v * 100) + "%").join(" · ")
                            ).join("\n")
                            secondary: true
                        }
                        Repeater {
                            model: material.modelData.bookmarks || []
                            RowLayout {
                                id: mark
                                required property var modelData
                                required property int index
                                KitButton {
                                    text: mark.modelData.name + " · " + mark.modelData.at
                                    symbol: "bookmark"
                                    display: AbstractButton.TextBesideIcon
                                    onClicked: {
                                        panel.recordingRequested(material.modelData.point_id, material.modelData.interval, mark.modelData.at)
                                        panel.close()
                                    }
                                }
                                KitButton {
                                    text: qsTr("Remove bookmark")
                                    symbol: "circle-x"
                                    onClicked: cases.removeBookmark(material.index, mark.index)
                                }
                            }
                        }
                    }
                }
                RowLayout {
                    id: markEditor
                    property int index: -1
                    Layout.fillWidth: true
                    visible: index >= 0 && index < cases.materials.length
                    KitField { id: bookmarkName; Layout.fillWidth: true; label: qsTr("Bookmark name"); placeholderText: label; maximumLength: 128 }
                    KitField { id: bookmarkAt; Layout.fillWidth: true; label: qsTr("Bookmark time (UTC)"); placeholderText: label }
                    KitButton {
                        text: qsTr("Add bookmark")
                        symbol: "bookmark"
                        enabled: !!bookmarkName.text.trim() && !cases.busy
                        onClicked: cases.bookmark(markEditor.index, bookmarkAt.text, bookmarkName.text)
                    }
                }
                KitButton {
                    objectName: "saveInvestigationCase"
                    text: qsTr("Save case")
                    primary: true
                    enabled: !cases.busy && !!number.text.trim() && !!assignee.currentValue && !!protection.text.trim()
                             && cases.materials.length > 0
                    onClicked: cases.save(number.text, assignee.currentValue, notes.text, expiry.text, protection.text)
                }
                GridLayout {
                    id: releaseForm
                    visible: !!cases.current.id
                    Layout.fillWidth: true
                    columns: width > Tokens.scaled(570) ? 2 : 1
                    KitChoice {
                        id: releaseMode
                        objectName: "caseReleaseMode"
                        Layout.fillWidth: true
                        label: qsTr("Export mode")
                        symbol: "file-down"
                        model: [{text: qsTr("Derivative copy"), value: "derivative"}, {text: qsTr("Original"), value: "original"}]
                            .filter(option => !!cases.releaseOptions[option.value])
                        currentIndex: model.length ? 0 : -1
                    }
                    KitField {
                        id: releaseReason
                        objectName: "caseReleaseReason"
                        Layout.fillWidth: true
                        label: qsTr("Release reason")
                        placeholderText: label
                        maximumLength: 512
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        Layout.columnSpan: releaseForm.columns
                        KitField {
                            id: destination
                            objectName: "caseExportDestination"
                            Layout.fillWidth: true
                            label: qsTranslate("CommandPanel", "Destination")
                            placeholderText: label
                        }
                        KitButton {
                            text: qsTranslate("CommandPanel", "Choose destination")
                            symbol: "archive"
                            onClicked: {
                                savePackage.selectedFile = panel.workspace.exports.fileUrl(destination.text)
                                savePackage.open()
                            }
                        }
                    }
                    CheckBox {
                        id: audio
                        objectName: "caseReleaseAudio"
                        text: qsTr("Include permitted sound")
                        enabled: !!cases.releaseOptions.audio
                        onEnabledChanged: if (!enabled) checked = false
                    }
                    KitButton {
                        objectName: "queueCaseExport"
                        text: qsTr("Export case")
                        symbol: "file-down"
                        display: AbstractButton.TextBesideIcon
                        enabled: cases.canExport && !panel.formDirty && !!releaseMode.currentValue &&
                                 !!releaseReason.text.trim() && !!destination.text.trim()
                        onClicked: {
                            panel.releaseError = cases.release(releaseMode.currentValue, releaseReason.text, audio.checked,
                                panel.workspace.exports.fileUrl(destination.text))
                            if (!panel.releaseError) {
                                panel.close()
                                panel.releaseQueued()
                            }
                        }
                    }
                }
                KitLabel {
                    Layout.fillWidth: true
                    visible: !!cases.releaseOptions.revision && !cases.releaseOptions.original && !cases.releaseOptions.derivative
                    text: qsTr("No release mode is available.")
                }
            }
        }
        KitLabel {
            id: message
            Layout.fillWidth: true
            visible: !!text || !!cases.notice
            text: panel.releaseError || cases.notice
            Accessible.role: Accessible.StatusBar
        }
    }
}
