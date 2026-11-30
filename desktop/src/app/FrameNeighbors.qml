pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import Bacuri.Vms.Client.Ui

Item {
    id: navigation
    required property MapScene topology
    required property Workspace workspace
    required property string camera
    required property bool archive
    required property Item focusTarget
    property real bottomInset: 0
    signal switchCamera(string point)
    property var candidates: ({})
    readonly property var directions: ["up", "right", "down", "left"]
    readonly property var icons: ["chevron-up", "chevron-right", "chevron-down", "chevron-left"]
    readonly property var shortcuts: ["Ctrl+Up", "Ctrl+Right", "Ctrl+Down", "Ctrl+Left"]
    readonly property var keys: [Qt.Key_Up, Qt.Key_Right, Qt.Key_Down, Qt.Key_Left]
    function refresh() {
        candidates = visible && topology ? topology.neighbors(camera, archive) : ({})
    }
    function choose(direction) {
        const target = candidates[direction]
        if (visible && target) {
            switchCamera(target)
            focusTarget.forceActiveFocus(Qt.OtherFocusReason)
        }
    }
    onCameraChanged: refresh()
    onArchiveChanged: refresh()
    onVisibleChanged: refresh()
    Component.onCompleted: refresh()
    Connections {
        target: navigation.topology
        function onChanged() { navigation.refresh() }
    }
    Connections {
        target: navigation.workspace.points
        function onRevised() { navigation.refresh() }
    }
    Keys.onPressed: event => {
        if (!visible || event.modifiers !== Qt.ControlModifier) return
        const index = keys.indexOf(event.key)
        const target = index >= 0 ? candidates[directions[index]] : ""
        if (target) {
            event.accepted = true
            if (!event.isAutoRepeat) switchCamera(target)
        }
    }

    Repeater {
        model: navigation.directions.length
        delegate: Item {
            id: edge
            required property int index
            readonly property string direction: navigation.directions[index]
            readonly property bool vertical: index % 2 === 0
            readonly property real thickness: Tokens.scaled(40)
            readonly property string target: navigation.candidates[direction] || ""
            readonly property real usableHeight: navigation.height - navigation.bottomInset
            visible: !!target && navigation.width >= thickness * 2 && usableHeight >= thickness * 2
            width: vertical ? Math.min(navigation.width - 2 * thickness, 2 * thickness) : thickness
            height: vertical ? thickness : Math.min(usableHeight - 2 * thickness, 2 * thickness)
            x: index === 1 ? navigation.width - width : index === 3 ? 0 : (navigation.width - width) / 2
            y: index === 2 ? usableHeight - height : index === 0 ? 0 : (usableHeight - height) / 2
            HoverHandler { id: pointer }
            KitButton {
                id: arrow
                anchors.centerIn: parent
                objectName: "frameNeighbor-" + edge.direction
                symbol: navigation.icons[edge.index]
                shortcutHint: navigation.shortcuts[edge.index]
                text: navigation.workspace.points.lookup(edge.target).name || ""
                opacity: pointer.hovered || hovered || activeFocus ? 1 : 0
                enabled: edge.visible
                Keys.forwardTo: [navigation]
                onClicked: navigation.choose(edge.direction)
            }
        }
    }
}
