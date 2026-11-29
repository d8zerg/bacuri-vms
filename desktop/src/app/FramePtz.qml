pragma ComponentBehavior: Bound
import QtQuick
import Bacuri.Vms.Client.Ui

MouseArea {
    id: control
    required property WindowCommands registry
    required property var pointData
    readonly property var directions: pointData?.ptz?.commands || []
    enabled: visible && directions.includes("stop") && pointData?.connection === "online"
    acceptedButtons: Qt.LeftButton
    preventStealing: true
    cursorShape: enabled ? Qt.OpenHandCursor : Qt.ArrowCursor
    property point origin
    property string direction: ""
    function release() {
        pulse.stop()
        if (direction) registry.stopMotion()
        direction = ""
    }
    onPressed: mouse => {
        if (mouse.modifiers !== Qt.NoModifier) { mouse.accepted = false; return }
        release()
        origin = Qt.point(mouse.x, mouse.y)
        forceActiveFocus(Qt.MouseFocusReason)
    }
    property string commandScope: "video"
    onPositionChanged: mouse => {
        if (!pressed) return
        const dx = mouse.x - origin.x, dy = mouse.y - origin.y
        if (Math.max(Math.abs(dx), Math.abs(dy)) < Qt.styleHints.startDragDistance) { release(); return }
        const projections = {left:-dx, right:dx, up:-dy, down:dy}
        let next = "", distance = 0
        for (const candidate of directions) {
            if (projections[candidate] > distance) {
                next = candidate
                distance = projections[candidate]
            }
        }
        if (!next) { release(); return }
        if (direction !== next) {
            direction = next
            registry.steerMotion(pointData.id, next)
        }
    }
    onReleased: release()
    onCanceled: release()
    onEnabledChanged: if (!enabled) release()
    onActiveFocusChanged: if (!activeFocus) release()
    onWheel: wheel => {
        const next = wheel.angleDelta.y > 0 ? "zoom_in" : "zoom_out"
        if (pressed || !wheel.angleDelta.y || !directions.includes(next)) { wheel.accepted = false; return }
        direction = next
        registry.steerMotion(pointData.id, next)
        pulse.restart()
    }
    Timer { id: pulse; interval: 170; onTriggered: control.release() }
}
