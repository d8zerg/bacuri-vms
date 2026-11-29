import QtQuick
import QtQuick.Controls.Basic
import Bacuri.Vms.Client.Ui

ItemDelegate {
    id: tile
    required property int index
    required property bool selected
    signal selectionRequested()

    width: ListView.view.width
    leftPadding: Tokens.space4
    rightPadding: Tokens.space3
    verticalPadding: Tokens.space2
    hoverEnabled: true
    focusPolicy: Qt.StrongFocus
    Accessible.role: Accessible.ListItem
    Accessible.selectable: true
    Accessible.selected: selected
    Accessible.onPressAction: click()

    function moveSelection(step) {
        const list = ListView.view
        const next = index + step
        if (next < 0 || next >= list.count) return
        list.currentIndex = next
        const item = list.currentItem
        if (item) {
            item.selectionRequested()
            item.forceActiveFocus(Qt.TabFocusReason)
        }
    }
    Keys.onUpPressed: moveSelection(-1)
    Keys.onDownPressed: moveSelection(1)
    Keys.onReturnPressed: click()
    Keys.onEnterPressed: click()

    background: Rectangle {
        radius: Tokens.radius
        color: tile.selected ? Tokens.selected : tile.down || tile.hovered ? Tokens.raised : Tokens.surface
        border.color: tile.visualFocus ? Tokens.focus : tile.selected ? Tokens.action : Tokens.line
        border.width: tile.visualFocus || tile.selected ? Tokens.lineFocus : Tokens.lineThin
        Rectangle {
            visible: tile.selected
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            anchors.margins: Tokens.space1
            width: Tokens.lineFocus * 2
            radius: width / 2
            color: Tokens.action
        }
    }
}
