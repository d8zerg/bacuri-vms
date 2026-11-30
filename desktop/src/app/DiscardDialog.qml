pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import Bacuri.Vms.Client.Ui

Popup {
    id: dialog
    readonly property bool stackActions: keep.implicitWidth + discard.implicitWidth + Tokens.space2 > availableWidth
    property var pending
    function confirm(action) { pending = action; open() }
    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(parent.width - 2 * Tokens.space3, Tokens.scaled(380))
    padding: Tokens.space3
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape
    onOpened: keep.forceActiveFocus(Qt.TabFocusReason)
    onClosed: pending = null
    background: Rectangle { color: Tokens.surface; radius: Tokens.radius; border.color: Tokens.control }
    contentItem: ColumnLayout {
        Accessible.role: Accessible.Dialog
        Accessible.name: title.text
        spacing: Tokens.space3
        KitLabel { id: title; Layout.fillWidth: true; font.bold: true; text: qsTr("Discard unsaved changes?") }
        Flow {
            Layout.fillWidth: true; spacing: Tokens.space2
            KitWrappingButton {
                id: keep
                objectName: "keepEditing"
                width: dialog.stackActions ? parent.width : implicitWidth
                primary: true
                text: qsTr("Keep editing")
                onClicked: dialog.close()
            }
            KitWrappingButton {
                id: discard
                objectName: "discardChanges"
                width: dialog.stackActions ? parent.width : implicitWidth
                text: qsTr("Discard changes")
                onClicked: { const action = dialog.pending; dialog.close(); if (action) action() }
            }
        }
    }
}
