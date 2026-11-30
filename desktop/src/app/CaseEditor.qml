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
    property int bookmarkMaterial: -1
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
    readonly property bool unsaved: formDirty || cases.materialsDirty
    closePolicy: unsaved ? Popup.NoAutoClose : Popup.CloseOnEscape
    function changing(action) { if (unsaved) discard.confirm(action); else action() }
    function viewRecording(point, interval, at) {
        changing(() => {
            recordingRequested(point, interval, at)
            close()
        })
    }
    DiscardDialog { id: discard }
    Shortcut {
        sequence: "Escape"
        enabled: panel.opened && panel.unsaved && !discard.visible && !savePackage.visible
                 && !caseChoice.popup.visible && !assignee.popup.visible && !releaseMode.popup.visible
        onActivated: panel.changing(() => panel.close())
    }
    background: Rectangle { color: Tokens.surface; radius: Tokens.radius; border.color: Tokens.line }

    function intervalText(interval) {
        const start = interval.start.replace("T", " ")
        const end = interval.end.slice(0, 10) === interval.start.slice(0, 10) ? interval.end.slice(11) : interval.end.replace("T", " ")
        return start + " - " + end
    }

    component EntryButton: KitButton {
        id: entry
        required property string detail
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        Layout.preferredWidth: 1
        Accessible.description: detail
        ToolTip.visible: entryTitle.truncated && (hovered || visualFocus)
        ToolTip.delay: 600
        ToolTip.text: text
        contentItem: Column {
            spacing: Tokens.space1
            KitLabel {
                width: parent.width
                id: entryTitle
                text: entry.text
                maximumLineCount: 2
                elide: Text.ElideRight
                font: entry.font
                wrapMode: Text.Wrap
            }
            KitLabel {
                width: parent.width
                text: entry.detail
                typeSize: Tokens.textCaption
                secondary: true
            }
        }
    }

    function show(site, id, cameras, interval, at) {
        caseSite = site
        bookmarkTime = at || ""
        open()
        cases.start(workspace, site, id, cameras || [], interval || {})
    }
    onOpened: caseChoice.forceActiveFocus(Qt.PopupFocusReason)
    onClosed: { discard.close(); cases.close() }

    InvestigationCases {
        id: cases
        objectName: "investigationCases"
        onAccessLost: panel.close()
        onDraftOpened: {
            number.text = cases.current.number || ""
            notes.text = cases.current.notes || ""
            expiry.text = expiry.display(cases.current.expires_at || new Date(Date.now() + 7 * 86400000).toISOString())
            protection.text = ""
            releaseReason.text = ""
            audio.checked = false
            releaseMode.currentIndex = 0
            destination.text = panel.workspace.exports.localPath(panel.workspace.exports.suggestedFile())
            panel.formDirty = false
            panel.releaseError = ""
            panel.bookmarkMaterial = -1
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

    contentItem: ColumnLayout {
        id: body
        Keys.onEscapePressed: event => { event.accepted = true; panel.changing(() => panel.close()) }
        spacing: Tokens.space2
        RowLayout {
            Layout.fillWidth: true
            KitLabel { Layout.fillWidth: true; text: qsTr("Investigation case"); font.bold: true }
            KitButton { text: qsTr("Close"); symbol: "circle-x"; onClicked: panel.changing(() => panel.close()) }
        }
        KitScrollView {
            id: scroll
            objectName: "caseScroll"
            rightPadding: ScrollBar.vertical.implicitWidth
            Layout.minimumWidth: 0
            Layout.minimumHeight: 0
            contentHeight: form.implicitHeight
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.preferredHeight: form.implicitHeight
            contentWidth: availableWidth
            clip: true
            ColumnLayout {
                id: form
                readonly property bool narrow: width < Tokens.scaled(550)
                readonly property real fieldHeight: Math.max(number.implicitHeight, assignee.implicitHeight,
                                                             expiry.implicitHeight, protection.implicitHeight)
                width: scroll.availableWidth
                spacing: Tokens.space2
                GridLayout {
                    columns: 2
                    columnSpacing: Tokens.space2
                    rowSpacing: Tokens.space1
                    Layout.fillWidth: true
                    KitChoice {
                        Layout.minimumWidth: 0
                        id: caseChoice
                        objectName: "caseChoice"
                        Layout.fillWidth: true
                        label: qsTr("Case")
                        symbol: "clipboard-list"
                        enabled: !cases.busy
                        model: [{text: qsTr("New case"), value: ""}].concat(cases.cases.map(c => ({text: c.number, value: c.id})))
                        currentIndex: Math.max(0, model.findIndex(c => c.value === (cases.current.id || "")))
                        onActivated: index => {
                            const id = model[index].value
                            if (id === (cases.current.id || "")) return
                            if (panel.unsaved)
                                currentIndex = Qt.binding(() => Math.max(0, model.findIndex(c => c.value === (cases.current.id || ""))))
                            panel.changing(() => cases.select(id))
                        }
                    }
                    KitButton {
                        text: qsTr("Add selected intervals")
                        symbol: "plus"
                        display: form.narrow ? AbstractButton.IconOnly : AbstractButton.TextBesideIcon
                        enabled: !cases.busy
                        onClicked: cases.addSelection()
                    }
                }
                GridLayout {
                    Layout.fillWidth: true
                    columns: form.narrow ? 1 : 2
                    uniformCellWidths: true
                    rowSpacing: Tokens.space2
                    columnSpacing: Tokens.space2
                    ColumnLayout {
                        Layout.fillWidth: true; Layout.minimumWidth: 0; spacing: Tokens.space1
                        KitLabel { objectName: "caseNumberLabel"; Layout.fillWidth: true; text: number.label; secondary: true; typeSize: Tokens.textCaption }
                        KitField {
                            id: number
                            objectName: "caseNumber"
                            Layout.preferredHeight: form.fieldHeight
                            Layout.fillWidth: true
                            label: qsTr("Case number")
                            placeholderText: label
                            characterLimit: 64
                            onTextEdited: panel.formDirty = true
                        }
                    }
                    ColumnLayout {
                        Layout.fillWidth: true; Layout.minimumWidth: 0; spacing: Tokens.space1
                        KitLabel { Layout.fillWidth: true; text: assignee.label; secondary: true; typeSize: Tokens.textCaption }
                        KitChoice {
                            id: assignee
                            objectName: "caseAssignee"
                            Layout.preferredHeight: form.fieldHeight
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
                    }
                    ColumnLayout {
                        Layout.fillWidth: true; Layout.minimumWidth: 0; spacing: Tokens.space1
                        KitLabel { Layout.fillWidth: true; text: expiry.label; secondary: true; typeSize: Tokens.textCaption }
                        UtcField {
                            id: expiry
                            objectName: "caseExpiry"
                            Layout.preferredHeight: form.fieldHeight
                            Layout.fillWidth: true
                            label: qsTr("Protect until (UTC)")
                            placeholderText: label
                            onTextEdited: panel.formDirty = true
                        }
                    }
                    ColumnLayout {
                        Layout.fillWidth: true; Layout.minimumWidth: 0; spacing: Tokens.space1
                        KitLabel { Layout.fillWidth: true; text: protection.label; secondary: true; typeSize: Tokens.textCaption }
                        KitField {
                            id: protection
                            objectName: "caseProtection"
                            Layout.preferredHeight: form.fieldHeight
                            Layout.fillWidth: true
                            label: qsTr("Protection reason")
                            placeholderText: label
                            characterLimit: 512
                            onTextEdited: panel.formDirty = true
                        }
                    }
                }
                KitLabel { text: qsTr("Notes"); secondary: true; typeSize: Tokens.textCaption }
                ScrollView {
                    id: noteView
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.preferredHeight: Tokens.scaled(76)
                    contentWidth: availableWidth
                    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                    clip: true
                    background: Rectangle {
                        color: Tokens.raised
                        radius: Tokens.radius / 2
                        border.color: notes.activeFocus ? Tokens.focus : Tokens.line
                    }
                    TextArea {
                        id: notes
                        objectName: "caseNotes"
                        wrapMode: TextEdit.Wrap
                        font.pixelSize: Tokens.scaled(Tokens.textBody)
                        padding: Tokens.space2
                        rightPadding: padding + noteView.ScrollBar.vertical.implicitWidth
                        color: Tokens.ink
                        background: null
                        Accessible.name: qsTr("Notes")
                        onTextChanged: if (activeFocus) panel.formDirty = true
                    }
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
                        Layout.minimumWidth: 0
                        Layout.topMargin: Tokens.space2
                        spacing: Tokens.space1
                        RowLayout {
                            Layout.fillWidth: true
                            EntryButton {
                                objectName: "caseMaterial-" + material.index
                                text: panel.workspace.points.lookupAt(material.modelData.point_id, panel.workspace.points.version).name || material.modelData.point_id
                                detail: panel.intervalText(material.modelData.interval)
                                onClicked: {
                                    panel.bookmarkMaterial = material.index
                                    cases.inspect(material.index)
                                }
                            }
                            KitButton {
                                objectName: "caseRecording-" + material.index
                                text: qsTr("Open recording")
                                symbol: "archive"
                                onClicked: panel.viewRecording(material.modelData.point_id, material.modelData.interval,
                                                               material.modelData.interval.start)
                            }
                            KitButton {
                                text: qsTr("Remove material")
                                symbol: "circle-x"
                                enabled: !cases.busy
                                onClicked: { panel.bookmarkMaterial = -1; cases.removeMaterial(material.index) }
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
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                required property var modelData
                                required property int index
                                EntryButton {
                                    objectName: "caseBookmark-" + material.index + "-" + mark.index
                                    text: mark.modelData.name
                                    detail: mark.modelData.at
                                    onClicked: panel.viewRecording(material.modelData.point_id, material.modelData.interval, mark.modelData.at)
                                }
                                KitButton {
                                    objectName: "removeCaseBookmark-" + material.index + "-" + mark.index
                                    text: qsTr("Remove bookmark")
                                    symbol: "circle-x"
                                    onClicked: cases.removeBookmark(material.index, mark.index)
                                }
                            }
                        }
                        Loader {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            active: panel.bookmarkMaterial === material.index
                            visible: active
                            sourceComponent: GridLayout {
                                columns: form.narrow ? 1 : 3
                                rowSpacing: Tokens.space1
                                columnSpacing: Tokens.space2
                                KitField {
                                    id: bookmarkName
                                    objectName: "caseBookmarkName"
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 0
                                    label: qsTr("Bookmark name")
                                    placeholderText: label
                                    characterLimit: 128
                                }
                                UtcField {
                                    id: bookmarkAt
                                    objectName: "caseBookmarkTime"
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 0
                                    label: qsTr("Bookmark time (UTC)")
                                    placeholderText: label
                                    Component.onCompleted: text = display(panel.bookmarkTime || material.modelData.interval.start)
                                }
                                KitButton {
                                    text: qsTr("Add bookmark")
                                    symbol: "bookmark"
                                    enabled: !!bookmarkName.text.trim() && !!bookmarkAt.utc && !cases.busy
                                    onClicked: cases.bookmark(material.index, bookmarkAt.utc, bookmarkName.text)
                                }
                            }
                        }
                    }
                }
                KitButton {
                    objectName: "saveInvestigationCase"
                    text: qsTr("Save case")
                    primary: true
                    enabled: !cases.busy && !!expiry.utc && !!number.text.trim() && !!assignee.currentValue && !!protection.text.trim()
                             && cases.materials.length > 0
                    onClicked: cases.save(number.text, assignee.currentValue, notes.text, expiry.utc, protection.text)
                }
                GridLayout {
                    id: releaseForm
                    Layout.minimumWidth: 0
                    columnSpacing: Tokens.space2
                    Layout.topMargin: Tokens.space2
                    visible: !!cases.current.id
                    Layout.fillWidth: true
                    columns: form.narrow ? 1 : 2
                    uniformCellWidths: true
                    rowSpacing: Tokens.space2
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
                        characterLimit: 512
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
                    AdminCheck {
                        Layout.fillWidth: true
                        id: audio
                        Layout.minimumWidth: 0
                        objectName: "caseReleaseAudio"
                        text: qsTr("Include permitted sound")
                        enabled: !!cases.releaseOptions.audio
                        onEnabledChanged: if (!enabled) checked = false
                    }
                    KitButton {
                        objectName: "queueCaseExport"
                        text: qsTr("Export case")
                        symbol: "file-down"
                        Layout.fillWidth: form.narrow
                        Layout.minimumWidth: 0
                        display: form.narrow ? AbstractButton.TextOnly : AbstractButton.TextBesideIcon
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
