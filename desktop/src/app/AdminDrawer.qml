pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import Bacuri.Vms.Client.Ui
import Bacuri.Vms.Client.Settings

Drawer {
    id: drawer
    required property string title
    required property Component body
    property SiteAdministration controller
    required property Workspace workspace
    property Item initialFocus
    property Item opener
    property real preferredWidth: 440
    function scrollToTop() { scroller.contentItem.contentY = 0 }
    function showFrom(button) {
        opener = button
        open()
    }

    parent: Overlay.overlay
    edge: Qt.RightEdge
    width: Math.min(parent?.width || 0, Tokens.scaled(preferredWidth))
    height: parent?.height || 0
    padding: 0
    modal: true
    focus: true
    dragMargin: 0
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    onOpened: (initialFocus?.visible ? initialFocus : closeButton).forceActiveFocus(Qt.PopupFocusReason)
    onClosed: if (opener?.visible && opener.enabled) opener.forceActiveFocus(Qt.PopupFocusReason)
    enter: Transition { NumberAnimation { property: "position"; duration: Preferences.motion ? Tokens.motionShort : 0; easing.type: Easing.OutCubic } }
    exit: Transition { NumberAnimation { property: "position"; duration: Preferences.motion ? Tokens.motionShort : 0; easing.type: Easing.InCubic } }
    Overlay.modal: Rectangle { color: Qt.rgba(Tokens.ink.r, Tokens.ink.g, Tokens.ink.b, 0.22) }
    background: Rectangle { color: Tokens.surface; border.color: Tokens.line }
    contentItem: Item {
        ColumnLayout {
            anchors.fill: parent
            anchors.margins: Tokens.space4
            spacing: Tokens.space3
            RowLayout {
                Layout.fillWidth: true
                KitLabel { Layout.fillWidth: true; font.bold: true; typeSize: Tokens.textPanelTitle; text: drawer.title }
                KitButton {
                    id: closeButton
                    objectName: "closeAdminDrawer"
                    text: qsTr("Close"); symbol: "circle-x"; onClicked: drawer.close()
                }
            }
            Rectangle { Layout.fillWidth: true; implicitHeight: Tokens.lineThin; color: Tokens.line }
            ScrollView {
                id: scroller
                Layout.fillWidth: true
                Layout.fillHeight: true
                contentWidth: availableWidth
                clip: true
                ColumnLayout {
                    width: scroller.availableWidth
                    spacing: Tokens.space3
                    KitLabel {
                        Layout.fillWidth: true
                        visible: !!drawer.controller?.cause
                        text: visible ? drawer.workspace.describeError(drawer.controller.cause) : ""
                        Accessible.role: Accessible.AlertMessage
                    }
                    KitButton {
                        visible: !!drawer.controller?.cause && !drawer.controller.editable
                        text: qsTr("Refresh"); enabled: !drawer.controller?.busy
                        onClicked: drawer.controller.reload()
                    }
                    Loader {
                        Layout.fillWidth: true
                        active: drawer.visible
                        sourceComponent: drawer.body
                    }
                }
            }
        }
    }
}
