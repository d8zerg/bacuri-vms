pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import Bacuri.Vms.Client.Ui

KitButton {
    id: pin
    required property var placement
    required property bool selected
    property int newEvents
    objectName: "map-marker-" + placement.point_id
    symbol: "cctv"
    text: placement.name
    checked: selected
    width: Tokens.scaled(34)
    height: width
    z: selected || hovered || activeFocus ? 2 : 1
    Accessible.selectable: true
    Accessible.selected: selected
    ToolTip.text: text
    readonly property var sector: placement.view || ({})
    Canvas {
        id: cone
        anchors.centerIn: parent
        width: Tokens.scaled(112)
        height: width
        z: -1
        visible: pin.sector.bearing !== undefined && pin.sector.hfov !== undefined
        readonly property color tint: pin.sector.state === "stale" ? Tokens.muted : Tokens.info
        onTintChanged: requestPaint()
        Connections {
            target: pin
            function onSectorChanged() {
                cone.requestPaint();
            }
        }
        onPaint: {
            const ctx = getContext("2d");
            ctx.clearRect(0, 0, width, height);
            if (!visible)
                return;
            const r = width / 2 - 2, mid = (pin.sector.bearing - 90) * Math.PI / 180;
            const half = pin.sector.hfov * Math.PI / 360;
            ctx.beginPath();
            ctx.moveTo(width / 2, height / 2);
            ctx.arc(width / 2, height / 2, r, mid - half, mid + half);
            ctx.closePath();
            ctx.fillStyle = Qt.rgba(tint.r, tint.g, tint.b, 0.24);
            ctx.fill();
            ctx.setLineDash(pin.sector.state === "stale" ? [4, 3] : []);
            ctx.strokeStyle = tint;
            ctx.lineWidth = 2;
            ctx.stroke();
        }
    }
    Rectangle {
        anchors.fill: parent
        color: "transparent"
        radius: Tokens.radius / 2
        visible: pin.selected
        border.color: pin.visualFocus ? Tokens.focus : Tokens.action
        border.width: Tokens.lineFocus
        z: 1
    }
    Rectangle {
        z: 2
        visible: pin.newEvents > 0
        anchors.right: parent.right
        anchors.top: parent.top
        width: Math.max(height, countLabel.implicitWidth + Tokens.space1)
        height: Tokens.scaled(17)
        radius: height / 2
        color: Tokens.danger
        KitLabel {
            id: countLabel
            anchors.centerIn: parent
            text: pin.newEvents
            typeSize: Tokens.textCaption
            color: Tokens.surface
            Accessible.ignored: true
        }
    }
}
