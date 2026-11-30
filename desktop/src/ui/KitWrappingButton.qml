import QtQuick
import QtQuick.Controls.Basic

KitButton {
    id: control
    display: AbstractButton.TextOnly
    contentItem: KitLabel {
        text: control.text
        font: control.font
        color: control.foreground
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        Accessible.ignored: true
    }
}
