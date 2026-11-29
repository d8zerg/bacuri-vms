import QtQuick
import QtQuick.Controls.Basic
import Bacuri.Vms.Client.Ui

CheckBox {
    focusPolicy: Qt.StrongFocus
    font.pixelSize: Tokens.scaled(Tokens.textControl)
    palette.windowText: Tokens.ink
    Accessible.role: Accessible.CheckBox
    Accessible.name: text
    Accessible.checkable: true
    Accessible.checked: checked
    Accessible.onPressAction: click()
}

