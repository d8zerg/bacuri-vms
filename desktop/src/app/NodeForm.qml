pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import Bacuri.Vms.Client.Ui

ColumnLayout {
    id: form
    required property Workspace workspace
    required property SiteAdministration controller
    readonly property var settings: controller.data.settings || {}
    readonly property var probe: controller.data.probe || {}
    readonly property var job: probe.job || {}
    readonly property bool running: ["running","queued","waiting"].includes(job.state)
    property string mode: settings.mode || "cpu_only"
    property var tasks: settings.gpu_tasks || []
    property string reviewed: ""
    readonly property var selection: mode === "manual" ? {mode:mode,gpu_tasks:tasks} : {mode:mode}
    readonly property var assessment: reviewed === JSON.stringify(selection) && controller.data.preview ? controller.data.preview : settings
    readonly property bool fresh: !!probe.result && !probe.stale && !running && (settings.mode !== "cpu_only" || (!!job.prepared_for_gpu && job.state === "completed"))
    readonly property var taskNames: ({live_mask:qsTr("Live mask"),live_profile:qsTr("Live profile"),live_analysis:qsTr("Live analysis"),export:qsTr("Export"),archive_analysis:qsTr("Archive analysis"),keyframe:qsTr("Keyframe"),thumbnail:qsTr("Thumbnail")})
    readonly property var states: ({queued:qsTr("Queued"),running:qsTr("Running"),waiting:qsTr("Waiting"),completed:qsTr("Completed"),cancelled:qsTr("Cancelled"),failed:qsTr("Failed"),pending:qsTr("Pending")})
    readonly property var descriptions: ({
        inventory: qsTr("Detect devices"),
        decode: qsTr("Video decoding"),
        encode: qsTr("Video encoding"),
        inference: qsTr("Model inference"),
        workloads: qsTr("Task measurements"),
        cpu_only: qsTr("CPU only"),
        not_selected: qsTr("Excluded by policy"),
        within_budget: qsTr("Fits the budget"),
        unsupported: qsTr("No verified GPU path"),
        budget_exceeded: qsTr("Budget exceeded"),
        cooldown: qsTr("Waiting before returning to GPU"),
        device_changed: qsTr("Device or driver changed"),
        driver_reset: qsTr("Driver reset"),
        device_lost: qsTr("Device lost"),
        encoder_error: qsTr("Encoder failure"),
        session_limit: qsTr("Encoder session limit"),
        awaiting_release: qsTr("Waiting for a GPU grant to be released"),
        cpu_checkpoint: qsTr("Using CPU until the next checkpoint"),
        budget_available: qsTr("Capacity available"),
        preempted: qsTr("GPU reassigned to a higher-priority task"),
        released: qsTr("GPU released")
    })
    function describe(code) { return descriptions[code] || (code ? workspace.describeError(code) : "") }

    readonly property bool editing: editor.visible
    readonly property var steps: job.steps || []
    readonly property var currentStep: steps.find(s => s.state === "failed" || s.state === "cancelled") ||
        steps.find(s => s.state === "running" || s.state === "waiting") ||
        steps.slice().reverse().find(s => s.state === "completed") || (running ? steps[0] : null)
    readonly property var modes: [{text:qsTr("CPU only"),value:"cpu_only"},
        {text:qsTr("Automatic assignment"),value:"auto"},{text:qsTr("Manual assignment"),value:"manual"}]

    function stepText(step) {
        return step ? describe(step.name) + (step.total ? "  " + step.completed + " / " + step.total : "") : ""
    }
    function totals(plan) {
        const decisions = plan.decisions || []
        const gpu = decisions.filter(d => d.device_id && d.device_id !== "cpu").length
        return decisions.length ? qsTr("GPU: %1 · CPU: %2").arg(gpu).arg(decisions.length - gpu) : ""
    }
    function hardwareCheck(targetMode) {
        controller.probe(running ? "cancel" : targetMode === "cpu_only" ? "administrator" : "prepare_gpu")
    }
    component Line: KitLabel { Layout.fillWidth: true; Layout.minimumWidth: 0; textFormat: Text.PlainText }
    component Card: KitPanel {
        Layout.fillWidth: true; Layout.minimumWidth: 0; Layout.fillHeight: true
        Layout.preferredWidth: 1
        padding: Tokens.space3
    }
    component CardActions: Grid {
        required property Item summary
        required property KitButton action
        required property KitButton disclosure
        readonly property bool fitsRow: action.implicitWidth + (disclosure.visible ? spacing + disclosure.implicitWidth : 0) <= width

        Layout.fillWidth: true
        Layout.minimumWidth: 0
        Layout.topMargin: cards.columns === 2 ? cards.summaryHeight - summary.implicitHeight : 0
        columns: (cards.columns === 2 ? checkActions.fitsRow && assignmentActions.fitsRow : fitsRow) ? 2 : 1
        spacing: Tokens.space1
    }
    component DecisionList: ColumnLayout {
        id: list
        required property var plan
        Layout.fillWidth: true
        Repeater {
            model: list.plan.devices || []
            Line {
                required property var modelData
                text: qsTr("%1 · %2% time available · %3 encoder sessions free").arg((form.probe.result?.devices || []).find(d => d.id === modelData.device_id)?.model || modelData.device_id)
                    .arg(Math.round((1000000-modelData.time_ppm_used)/10000)).arg(modelData.encoder_sessions-modelData.encoder_sessions_used) +
                    (modelData.memory_bytes ? " · " + qsTr("%1 memory free").arg(Qt.locale().formattedDataSize(modelData.memory_bytes-modelData.memory_bytes_used)) : "")
            }
        }
        Repeater {
            model: list.plan.decisions || []
            Line {
                required property var modelData
                text: (form.taskNames[modelData.task] || modelData.task) + " · " + modelData.device_id + " · " + form.describe(modelData.reason) +
                    (modelData.time_ppm == null ? "" : " · " + (modelData.time_ppm/10000).toFixed(1) + "%")
            }
        }
    }
    Timer { interval: 1000; repeat: true; running: form.running; onTriggered: if (form.controller.editable) form.controller.probe("read") }
    GridLayout {
        id: cards
        readonly property real summaryHeight: Math.max(checkSummary.implicitHeight, assignmentSummary.implicitHeight)
        readonly property real buttonHeight: Math.max(checkButton.implicitHeight, configure.implicitHeight,
                                                       history.visible ? history.implicitHeight : 0, assignments.implicitHeight)
        Layout.fillWidth: true
        columns: width >= Tokens.scaled(660) ? 2 : 1
        columnSpacing: Tokens.space3; rowSpacing: Tokens.space2
        Card {
            objectName: "hardwareCheckCard"
            ColumnLayout {
                width: parent.width
                spacing: Tokens.space2
                ColumnLayout {
                    id: checkSummary
                    Layout.fillWidth: true
                    spacing: Tokens.space2
                    Line { font.bold: true; typeSize: Tokens.textPanelTitle; text: qsTr("Hardware check") }
                    StatusChip {
                        text: form.states[form.job.state] || qsTr("Not checked")
                        symbol: form.running ? "rotate-cw" : "clock"
                        severity: form.job.state === "failed" ? StatusChip.Critical : form.job.state === "completed" ? StatusChip.Good : StatusChip.Neutral
                    }
                    Line {
                        objectName: "currentProbeStep"; visible: !!form.currentStep
                        text: form.stepText(form.currentStep)
                    }
                    Line {
                        secondary: true; typeSize: Tokens.textCaption; visible: !!form.probe.result
                        text: (form.probe.stale ? qsTr("Measurement is stale") : qsTr("Last measurement")) + " · " +
                              (form.probe.result?.measured_at ? new Date(form.probe.result.measured_at).toLocaleString(Qt.locale(), Locale.ShortFormat) : "")
                    }
                }
                CardActions {
                    id: checkActions
                    summary: checkSummary
                    action: checkButton
                    disclosure: history
                    KitWrappingButton {
                        id: checkButton
                        objectName: "runHardwareCheck"
                        width: Math.min(implicitWidth, checkActions.width)
                        height: cards.buttonHeight
                        text: form.running ? qsTr("Cancel hardware check") : qsTr("Check hardware")
                        enabled: form.controller.editable
                        onClicked: form.hardwareCheck(form.settings.mode)
                    }
                    AdminDisclosure {
                        id: history
                        objectName: "probeHistory"
                        height: cards.buttonHeight
                        text: qsTr("Steps")
                        visible: form.steps.length > 0
                    }
                }
                ColumnLayout {
                    visible: history.checked; Layout.fillWidth: true
                    Repeater {
                        model: history.checked ? form.steps : []
                        Line { required property var modelData; text: form.stepText(modelData) + " · " + (form.states[modelData.state] || modelData.state) }
                    }
                }
            }
        }
        Card {
            objectName: "assignmentsCard"
            ColumnLayout {
                width: parent.width
                spacing: Tokens.space2
                ColumnLayout {
                    id: assignmentSummary
                    Layout.fillWidth: true
                    spacing: Tokens.space2
                    Line { font.bold: true; typeSize: Tokens.textPanelTitle; text: qsTr("Applied assignments") }
                    Line { text: form.modes.find(m => m.value === form.settings.mode)?.text || "" }
                    Line { text: form.totals(form.settings); visible: !!text; secondary: true }
                    Line { visible: !!form.settings.issue; text: form.describe(form.settings.issue); color: Tokens.warning }
                }
                CardActions {
                    id: assignmentActions
                    summary: assignmentSummary
                    action: configure
                    disclosure: assignments
                    KitButton {
                        id: configure
                        height: cards.buttonHeight
                        objectName: "editAcceleration"; text: qsTr("Configure"); symbol: "settings-2"; display: AbstractButton.TextBesideIcon
                        enabled: form.controller.editable
                        onClicked: {
                            form.mode = form.settings.mode; form.tasks = form.settings.gpu_tasks || []; form.reviewed = ""
                            editor.showFrom(this)
                        }
                    }
                    AdminDisclosure {
                        id: assignments
                        objectName: "assignmentDetails"
                        height: cards.buttonHeight
                        text: qsTr("Details")
                    }
                }
                DecisionList { visible: assignments.checked; plan: assignments.checked ? form.settings : ({}) }
                Repeater {
                    model: assignments.checked ? form.probe.scheduler?.assignments || [] : []
                    Line { required property var modelData; text: qsTr("Running: %1 · %2 · %3").arg(form.taskNames[modelData.task] || modelData.task).arg(modelData.running_device_id || modelData.device_id).arg(form.describe(modelData.reason)) }
                }
            }
        }
    }
    AdminDrawer {
        id: editor
        title: qsTr("Acceleration mode"); workspace: form.workspace; controller: form.controller
        preferredWidth: 544
        body: Component {
            ColumnLayout {
                spacing: Tokens.space3
                KitChoice {
                    objectName: "accelerationMode"
                    Layout.fillWidth: true; Layout.maximumWidth: Tokens.scaled(250)
                    label: qsTr("Acceleration mode"); symbol: "settings-2"; model: form.modes
                    currentIndex: model.findIndex(r => r.value === form.mode)
                    onActivated: {
                        form.mode = currentValue; form.reviewed = ""
                        if (currentValue !== "cpu_only" && form.settings.mode === "cpu_only" && !form.running && !form.fresh)
                            form.controller.probe("prepare_gpu")
                    }
                }
                Flow {
                    objectName: "gpuTasks"; Layout.fillWidth: true; spacing: Tokens.space1
                    visible: form.mode === "manual"
                    Repeater {
                        model: Object.keys(form.taskNames)
                        AdminCheck {
                            required property string modelData
                            objectName: "gpu-" + modelData
                            text: form.taskNames[modelData]; checked: form.tasks.includes(modelData)
                            onClicked: { form.tasks = checked ? form.tasks.concat([modelData]) : form.tasks.filter(t => t !== modelData); form.reviewed = "" }
                        }
                    }
                }
                Line {
                    visible: form.mode !== "cpu_only" && !form.fresh
                    text: form.running ? [form.states[form.job.state], form.stepText(form.currentStep)].filter(Boolean).join(" · ") :
                          (form.probe.stale ? qsTr("Measurement is stale") : qsTr("Hardware check required"))
                }
                KitButton { visible: form.mode !== "cpu_only" && !form.fresh; enabled: form.controller.editable; text: form.running ? qsTr("Cancel hardware check") : qsTr("Check hardware"); onClicked: form.hardwareCheck(form.mode) }
                Line { visible: !!form.assessment.issue; text: form.describe(form.assessment.issue) }
                ColumnLayout {
                    visible: form.assessment !== form.settings
                    Layout.fillWidth: true
                    Line { text: qsTr("Proposed assignments") + " · " + form.totals(form.assessment) }
                    AdminDisclosure { id: proposal; text: qsTr("Details") }
                    DecisionList { visible: proposal.checked; plan: proposal.checked ? form.assessment : ({}) }
                }
                Flow {
                    Layout.fillWidth: true; spacing: Tokens.space2
                    KitButton {
                        text: qsTr("Preview assignments"); visible: form.mode !== "cpu_only"; enabled: form.controller.editable && form.fresh
                        onClicked: { form.reviewed = JSON.stringify(form.selection); form.controller.previewNode(form.selection) }
                    }
                    KitButton {
                        primary: true; text: qsTr("Apply")
                        enabled: form.controller.editable && (form.mode === "cpu_only" ? form.settings.mode !== form.mode :
                                 form.fresh && form.reviewed === JSON.stringify(form.selection) && !!form.controller.data.preview?.applicable)
                        onClicked: form.controller.save("node","",form.selection)
                    }
                }
            }
        }
    }
}

