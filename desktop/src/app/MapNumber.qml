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
    property bool edited: false
    readonly property string validation: Number.isFinite(minimum) && Number.isFinite(maximum) ? qsTr("Enter a number from %1 to %2.").arg(minimum).arg(maximum) : qsTr("Enter a number.")
    readonly property real value: field.text.trim() ? Number(field.text.trim().replace(",", ".")) : NaN
    readonly property bool acceptable: Number.isFinite(value) && value >= minimum && value <= maximum
    spacing: Tokens.space1
    KitLabel {
        Layout.fillWidth: true
        Layout.minimumWidth: 0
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
        Accessible.description: control.edited && text && !control.acceptable ? control.validation : ""
        onTextEdited: control.edited = true
        inputMethodHints: Qt.ImhFormattedNumbersOnly
    }
    KitLabel {
        Layout.fillWidth: true
        visible: control.edited && !!field.text && !control.acceptable
        text: control.validation; color: Tokens.danger; typeSize: Tokens.textCaption
        Accessible.role: Accessible.AlertMessage
    }
}
