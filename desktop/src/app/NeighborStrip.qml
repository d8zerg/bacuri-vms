pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import Bacuri.Vms.Client.Ui

Rectangle {
    id: strip
    required property FrameNeighbors navigation
    readonly property var directionByPoint: {
        const chosen = {}
        const candidates = navigation.candidates
        for (const link of navigation.topology.links) {
            if (link.point_id === navigation.camera && candidates[link.direction] === link.target_point_id
                    && !chosen[link.target_point_id])
                chosen[link.target_point_id] = link.direction
        }
        for (const direction of navigation.directions) {
            const point = candidates[direction]
            if (point && !chosen[point]) chosen[point] = direction
        }
        return chosen
    }
    visible: Object.keys(directionByPoint).length > 0
    implicitHeight: row.implicitHeight + 2 * Tokens.space1
    color: Tokens.canvas
    Accessible.role: Accessible.ToolBar
    Accessible.name: qsTr("Neighboring cameras")

    RowLayout {
        id: row
        anchors { fill: parent; margins: Tokens.space1 }
        spacing: Tokens.space1
        Repeater {
            model: strip.navigation.directions.length
            delegate: KitButton {
                id: camera
                required property int index
                readonly property string point: strip.navigation.candidates[direction] || ""
                readonly property string direction: strip.navigation.directions[index]
                objectName: "nextCamera-" + direction
                visible: strip.directionByPoint[point] === direction
                Layout.minimumWidth: 0
                Layout.maximumWidth: implicitWidth
                text: {
                    const points = strip.navigation.workspace.points
                    return points.lookupAt(point, points.version).name || ""
                }
                symbol: strip.navigation.icons[index]
                display: AbstractButton.TextBesideIcon
                shortcutHint: strip.navigation.shortcuts[index]
                Accessible.description: shortcutHint
                ToolTip.visible: hovered || visualFocus
                Keys.forwardTo: [strip.navigation]
                onClicked: strip.navigation.choose(direction)
            }
        }
        Item { Layout.fillWidth: true }
    }
}
