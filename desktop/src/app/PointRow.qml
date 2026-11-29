import QtQuick
import QtQuick.Controls.impl
import QtQuick.Layouts
import Bacuri.Vms.Client.Ui

KitButton {
    id: row
    required property var point
    property bool compact: false
    required property int index

    width: ListView.view.width
    objectName: "point-" + point.id
    text: point.name
    checked: ListView.isCurrentItem
    focusIndicator: visualFocus || (checked && ListView.view.activeFocus)
    activeFocusOnTab: false
    Accessible.onPressAction: row.clicked()
    Accessible.role: Accessible.ListItem
    Accessible.description: [connection.text, recording.text, point.alarm ? qsTranslate("Shell", "Alarm") : ""].filter(Boolean).join(", ")
    contentItem: RowLayout {
        spacing: row.compact ? Tokens.space1 : Tokens.space3
        IconLabel {
            icon.source: "qrc:/design/icons/cctv.svg"
            icon.width: Tokens.scaled(22)
            icon.height: Tokens.scaled(22)
            icon.color: Tokens.muted
            Layout.alignment: row.compact ? Qt.AlignVCenter : Qt.AlignTop
            Accessible.ignored: true
        }
        ColumnLayout {
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            spacing: Tokens.space1
            KitLabel {
                Layout.fillWidth: true
                text: row.text
                textFormat: Text.PlainText
                wrapMode: row.compact ? Text.NoWrap : Text.Wrap
                elide: row.compact ? Text.ElideRight : Text.ElideNone
                typeSize: Tokens.textControl
                font.weight: Font.DemiBold
                Accessible.ignored: true
            }
            Flow {
                visible: !row.compact
                Layout.fillWidth: true
                spacing: Tokens.space1
                PointStatus { id: connection; recording: false; value: row.point.connection }
                PointStatus { id: recording; recording: true; value: row.point.recording }
            }
        }
        PointStatus {
            visible: row.compact && row.point.connection !== "online"
            horizontalPadding: Tokens.space1
            compact: true
            recording: false
            value: row.point.connection ?? "unknown"
        }
        PointStatus {
            visible: row.compact && row.point.recording !== "current"
            horizontalPadding: Tokens.space1
            compact: true
            recording: true
            value: row.point.recording ?? "unknown"
        }
        StatusChip {
            visible: row.compact && !!row.point.alarm
            horizontalPadding: Tokens.space1
            compact: true
            text: qsTranslate("Shell", "Alarm")
            symbol: "bell-ring"
            severity: StatusChip.Critical
        }
    }
}
