import QtQuick
import QtQuick.Controls.Basic
import Bacuri.Vms.Client.Ui

CheckBox {
    id: control
    focusPolicy: Qt.StrongFocus
    font.pixelSize: Tokens.scaled(Tokens.textControl)
    palette.windowText: Tokens.ink
    contentItem: Text {
        leftPadding: !control.mirrored && control.indicator ? control.indicator.width + control.spacing : 0
        rightPadding: control.mirrored && control.indicator ? control.indicator.width + control.spacing : 0
        text: control.text
        textFormat: Text.PlainText
        font: control.font
        color: control.enabled ? Tokens.ink : Tokens.muted
        wrapMode: Text.Wrap
        verticalAlignment: Text.AlignVCenter
    }
    Accessible.role: Accessible.CheckBox
    Accessible.name: text
    Accessible.checkable: true
    Accessible.checked: checked
    Accessible.onPressAction: click()
}

