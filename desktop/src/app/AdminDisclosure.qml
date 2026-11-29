import QtQuick
import QtQuick.Controls.Basic
import Bacuri.Vms.Client.Ui

KitButton {
    checkable: true
    display: AbstractButton.TextBesideIcon
    symbol: checked ? "chevron-down" : "chevron-right"
    Accessible.description: checked ? qsTr("Expanded") : qsTr("Collapsed")
}

