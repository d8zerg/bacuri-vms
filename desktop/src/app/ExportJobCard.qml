pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import Bacuri.Vms.Client.Ui

Rectangle {
    id: card
    required property var job
    required property string stateLabel
    signal cancel()
    signal retry()
    signal help()
    signal openPackage()
    readonly property bool running: job.state === "running" || job.state === "queued"
    implicitHeight: info.implicitHeight + Tokens.space2 * 2
    color: Tokens.raised
    radius: Tokens.radius
    border.color: Tokens.line
    component Detail: KitLabel {
        Layout.fillWidth: true; Layout.minimumWidth: 0
        textFormat: Text.PlainText
    }
    ColumnLayout {
        id: info
        anchors { top: parent.top; left: parent.left; right: parent.right; margins: Tokens.space2 }
        spacing: Tokens.space1
        RowLayout {
            Layout.fillWidth: true
            Detail { font.bold: true; text: card.job.point }
            KitLabel {
                text: card.stateLabel
                color: card.job.state === "failed" ? Tokens.danger : Tokens.ink
                Accessible.role: Accessible.StatusBar
            }
            KitButton {
                visible: card.running || (card.job.canRetry && ["failed", "cancelled"].includes(card.job.state))
                text: card.running ? qsTranslate("CommandPanel", "Cancel") : qsTranslate("CommandPanel", "Retry")
                symbol: card.running ? "circle-x" : "rotate-cw"
                Accessible.description: card.job.point + " · " + card.job.path
                onClicked: card.running ? card.cancel() : card.retry()
            }
            KitButton {
                visible: card.job.state === "complete"
                text: qsTr("Open package")
                symbol: "archive"
                Accessible.description: card.job.point + " · " + card.job.path
                onClicked: card.openPackage()
            }
        }
        Detail { visible: !!card.job.group; text: qsTr("Export group %1").arg(card.job.group.slice(0, 8)); secondary: true }
        Detail { visible: !card.job.caseId; text: card.job.actualStart ? qsTr("Recorded interval (UTC)") : qsTr("Requested interval (UTC)"); secondary: true }
        Detail {
            visible: !card.job.caseId
            function stamp(value: string): string { return value.replace("T", " ").replace(/(?:\.0+)?Z$/, "").replace(/(\.\d*?[1-9])0+$/, "$1") }
            text: {
                const a = stamp(card.job.actualStart || card.job.start), b = stamp(card.job.actualEnd || card.job.end)
                return a + "  -  " + (a.slice(0, 10) === b.slice(0, 10) ? b.slice(11) : b)
            }
        }
        RowLayout {
            visible: card.job.state === "running"; Layout.fillWidth: true
            ProgressBar {
                Layout.fillWidth: true; indeterminate: card.job.total <= 0
                value: card.job.total > 0 ? card.job.received / card.job.total : 0
                Accessible.name: card.stateLabel
            }
            KitLabel { visible: card.job.total > 0; text: Math.floor(100 * card.job.received / Math.max(1,card.job.total)) + "%" }
        }
        Detail { text: card.job.path; secondary: true; wrapMode: Text.WrapAnywhere }
        RowLayout {
            visible: !!card.job.error; Layout.fillWidth: true
            Detail { text: card.job.error; color: Tokens.danger }
            KitButton { text: qsTranslate("Shell", "Help"); symbol: "circle-help"; onClicked: card.help() }
        }
    }
}
