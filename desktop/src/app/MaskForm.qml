pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import Bacuri.Vms.Client.Ui
import org.freedesktop.gstreamer.Qt6GLVideoItem

ColumnLayout {
    id: form
    objectName: "maskForm"
    required property SiteAdministration controller
    required property Workspace workspace
    required property var selection
    readonly property var policy: (controller.data["privacy-policies"] || []).find(p => p.point_id === point.currentValue) || {}
    property var boxes: policy.regions || []
    readonly property bool editing: coordinates.visible
    onPolicyChanged: boxes = policy.regions || []
    KitChoice {
        id: point; label: qsTr("Observation point"); symbol: "cctv"; Layout.fillWidth: true; Layout.maximumWidth: Tokens.scaled(270)
        model: (form.controller.data.points || []).map(p => ({text:p.name,value:p.id}))
        currentIndex: Math.max(0, model.findIndex(p => p.value === form.selection.point))
        onActivated: form.selection.point = currentValue
    }
    Flow {
        objectName: "maskOutputs"; Layout.fillWidth: true; spacing: Tokens.space2
        Repeater {
            id: outputs
            model: [{key:"live",text:qsTr("Live video")},{key:"archive",text:qsTr("Archive")},{key:"thumbnail",text:qsTr("Thumbnail")},{key:"export",text:qsTr("Export")}]
            AdminCheck { required property var modelData; objectName: "mask-" + modelData.key; text: modelData.text; checked: !!form.policy[modelData.key] }
        }
    }
    KitLabel {
        Layout.fillWidth: true
        text: qsTr("Drag to mask part of the frame. Without regions the selected output is blocked.")
    }
    Rectangle {
        id: frame; objectName: "maskFrame"; Layout.fillWidth: true; Layout.maximumWidth: Math.min(Tokens.scaled(720), Math.max(200, form.Window.height * .47) / ratio)
        readonly property real ratio: reference.frameSize.width > 0 && reference.frameSize.height > 0 ? reference.frameSize.height / reference.frameSize.width : 9/16
        implicitHeight: width * ratio
        color: Tokens.surface; border.color: Tokens.control; clip: true
        LivePreview {
            id: reference
            objectName: "maskReference"
            anchors.fill: parent
            readonly property var camera: {
                return form.workspace.points.lookupAt(point.currentValue || "", form.workspace.points.version)
            }
            readonly property string available: form.visible && camera?.connection === "online" &&
                (camera.can_live ?? camera.can_preview) ? camera.id : ""
            onAvailableChanged: open(form.workspace, available)
            Component.onCompleted: open(form.workspace, available)
            Timer {
                interval: 3000
                repeat: true
                running: !!reference.available && !reference.point
                onTriggered: reference.open(form.workspace, reference.available)
            }
            surface: GstGLQt6VideoItem { parent: reference; anchors.fill: parent; visible: reference.ready }
        }
        KitLabel {
            anchors.centerIn: parent
            visible: !reference.ready
            text: qsTr("Live reference unavailable")
        }
        Repeater {
            model: form.boxes.concat(pad.draft ? [pad.draft] : [])
            Rectangle {
                required property var modelData
                x: modelData.left * frame.width; y: modelData.top * frame.height
                width: (modelData.right-modelData.left)*frame.width; height: (modelData.bottom-modelData.top)*frame.height
                color: Tokens.actionFill; opacity: 0.7; border.color: Tokens.ink
            }
        }
        MouseArea {
            id: pad; anchors.fill: parent; preventStealing: true
            property point origin
            property var draft: null
            onPressed: e => { origin = Qt.point(e.x / width,e.y / height); draft = null }
            function region(x, y) {
                const right = Math.max(0, Math.min(1, x / width))
                const bottom = Math.max(0, Math.min(1, y / height))
                return {left:Math.min(origin.x,right),right:Math.max(origin.x,right),
                        top:Math.min(origin.y,bottom),bottom:Math.max(origin.y,bottom)}
            }
            onPositionChanged: e => { if (pressed) draft = region(e.x,e.y) }
            onReleased: e => {
                const box = region(e.x,e.y)
                if (box.right > box.left && box.bottom > box.top && form.boxes.length < 32)
                    form.boxes = form.boxes.concat([box])
                draft = null
            }
            onCanceled: draft = null
        }
    }

    Flow {
        Layout.fillWidth: true; spacing: Tokens.space2
        KitButton {
            objectName: "saveMask"; primary: true; text: qsTr("Save privacy policy"); enabled: !!point.currentValue && form.controller.editable
            onClicked: {
                const body = {regions: form.boxes}
                for (let i=0; i<outputs.count; i++) body[outputs.itemAt(i).modelData.key] = outputs.itemAt(i).checked
                form.controller.save("privacy",point.currentValue,body)
            }
        }
        KitButton {
            text: qsTr("Enter mask coordinates")
            symbol: "pencil"
            display: form.width < Tokens.scaled(340) ? AbstractButton.IconOnly : AbstractButton.TextBesideIcon
            enabled: !!point.currentValue
            onClicked: coordinates.showFrom(this)
        }
        AdminDisclosure { id: regions; text: qsTr("Regions (%1)").arg(form.boxes.length); visible: form.boxes.length > 0 }
    }
    Repeater {
        model: regions.checked ? form.boxes : []
        RowLayout {
            id: row; required property int index; required property var modelData
            KitLabel { text: [row.modelData.left,row.modelData.top,row.modelData.right,row.modelData.bottom].map(v => Math.round(v*100)+"%").join(" · ") }
            KitButton { text: qsTr("Remove region"); symbol: "minus"; onClicked: form.boxes = form.boxes.filter((_,i) => i !== row.index) }
        }
    }
    AdminDrawer {
        id: coordinates; title: qsTr("Enter mask coordinates"); controller: form.controller; workspace: form.workspace
        body: Component {
            ColumnLayout {
                spacing: Tokens.space3
                Flow {
                    Layout.fillWidth: true; spacing: Tokens.space2
                    Repeater {
                        id: edges
                        model: [qsTr("Left (%)"), qsTr("Top (%)"), qsTr("Right (%)"), qsTr("Bottom (%)")]
                        ColumnLayout {
                            required property string modelData
                            property alias value: coordinate.text
                            property alias valid: coordinate.acceptableInput
                            KitLabel { text: parent.modelData; typeSize: Tokens.textControl }
                            KitField {
                                id: coordinate; Layout.preferredWidth: Tokens.scaled(80); Layout.minimumWidth: 0; label: parent.modelData
                                validator: DoubleValidator { bottom: 0; top: 100; decimals: 3; notation: DoubleValidator.StandardNotation }
                            }
                        }
                    }
                }
                KitButton {
                    text: qsTr("Add region"); primary: true
                    enabled: form.boxes.length < 32 && [0,1,2,3].every(i => edges.itemAt(i)?.valid) &&
                             coordinate(0) < coordinate(2) && coordinate(1) < coordinate(3)
                    function coordinate(i) { return Number.fromLocaleString(Qt.locale(), edges.itemAt(i).value) / 100 }
                    onClicked: {
                        form.boxes = form.boxes.concat([{left:coordinate(0),top:coordinate(1),right:coordinate(2),bottom:coordinate(3)}])
                        coordinates.close()
                    }
                }
            }
        }
    }
}

