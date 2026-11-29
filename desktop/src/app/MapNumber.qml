pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import Bacuri.Vms.Client.Ui

ColumnLayout {
    id: control
    required property string label
    property alias text: field.text
    property real minimum: -Infinity
    property real maximum: Infinity
    readonly property real value: field.text.trim() ? Number(field.text.trim().replace(",", ".")) : NaN
    readonly property bool acceptable: Number.isFinite(value) && value >= minimum && value <= maximum
    spacing: Tokens.space1
    KitLabel {
        text: control.label
        secondary: true
        typeSize: Tokens.textCaption
    }
    KitField {
        id: field
        objectName: control.objectName + "Input"
        label: control.label
        Layout.fillWidth: true
        Layout.preferredWidth: Tokens.scaled(100)
        inputMethodHints: Qt.ImhFormattedNumbersOnly
    }
}
