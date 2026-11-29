pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import Bacuri.Vms.Client.Ui

Popup {
    id: notice
    objectName: "helpNotice"
    anchors.centerIn: parent
    width: Math.min(parent.width - 2 * Tokens.space3, Tokens.scaled(420))
    modal: true
    focus: true
    padding: Tokens.space3
    property string message: ""
    property string article: ""
    property string cause: ""
    property bool retry: false
    signal requested()
    function show(text: string, again: bool) {
        message = text
        retry = again
        open()
        action.forceActiveFocus(Qt.TabFocusReason)
        body.Accessible.announce(message)
    }
    background: Rectangle { color: Tokens.surface; radius: Tokens.radius; border.color: Tokens.control }
    contentItem: ColumnLayout {
        id: body
        spacing: Tokens.space3
        Accessible.role: Accessible.Dialog
        Accessible.name: notice.message
        KitLabel { Layout.fillWidth: true; text: notice.message; textFormat: Text.PlainText }
        RowLayout {
            KitButton {
                id: action
                objectName: "noticeHelp"
                text: notice.retry ? qsTranslate("Shell", "Retry") : qsTranslate("Shell", "Help")
                primary: true
                onClicked: { notice.close(); notice.requested() }
            }
            KitButton {
                text: qsTranslate("CommandPanel", "Close")
                onClicked: notice.close()
            }
        }
    }
}
