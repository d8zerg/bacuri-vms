pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import Bacuri.Vms.Client.Ui
import org.freedesktop.gstreamer.Qt6GLVideoItem

ColumnLayout {
    id: form
    required property Workspace workspace
    required property MapManagement manager
    required property MapScene scene
    required property var cameras
    required property string initialPoint
    property string point: initialPoint || cameras[0]?.value || ""
    readonly property var marker: scene.markers.find(m => m.point_id === point)
    readonly property string surfaceKey: scene.surface
    readonly property bool floor: !!scene.current.plan
    property bool aiming: false
    property var reference: ({})
    readonly property bool genericPan: !!reference.ptz && reference.space !== "http://www.onvif.org/ver10/tptz/PanTiltSpaces/PositionSpaceDegrees"
    readonly property bool currentCamera: !!marker?.camera && marker.camera.device_id === reference.device_id && (!reference.ptz || (marker.camera.fresh && !marker.camera.moving && marker.camera.space === reference.space && marker.camera.profile === reference.profile && Math.abs(marker.camera.pan - reference.pan) < 0.00001))
    function loadPosition() {
        aiming = false;
        east.text = marker ? String(marker.x) : "";
        north.text = marker ? String(marker.y) : "";
    }
    function startAim() {
        reference = Object.assign({}, marker?.camera || {});
        direction.text = String(marker?.view?.bearing ?? "");
        angle.text = String(marker?.calibration?.hfov ?? reference.hfov ?? "");
        scale.text = String(marker?.calibration?.degrees_per_unit ?? "");
        tele.text = String(marker?.calibration?.tele_hfov ?? "");
        aiming = true;
    }
    function pick(x, y) {
        if (!aiming) {
            east.text = String(Number(x.toFixed(8)));
            north.text = String(Number(y.toFixed(8)));
            return;
        }
        if (!marker || (x === marker.x && y === marker.y))
            return;
        const bearing = manager.landmarkBearing(Qt.point(marker.x, marker.y), Qt.point(x, y), floor ? Qt.size(scene.current.width, scene.current.height) : Qt.size(0, 0));
        direction.text = String(Number(bearing.toFixed(1)));
        reference = Object.assign({}, marker.camera);
    }
    function saveView() {
        const body = {
            point_id: point,
            plan_id: floor ? scene.current.id : null,
            device_id: reference.device_id,
            bearing: direction.value,
            hfov: angle.value
        };
        if (reference.ptz) {
            body.space = reference.space;
            body.reference_pan = reference.pan;
            if (genericPan)
                body.degrees_per_unit = scale.value;
            if (tele.text.trim())
                body.tele_hfov = tele.value;
        }
        manager.calibrate(body);
    }
    onPointChanged: if (east && north)
        loadPosition()
    onSurfaceKeyChanged: if (east && north)
        loadPosition()
    Component.onCompleted: loadPosition()
    spacing: Tokens.space2
    enabled: !manager.busy
    Flow {
        Layout.fillWidth: true
        spacing: Tokens.space2
        KitChoice {
            id: points
            objectName: "editMapPoint"
            label: qsTr("Camera")
            symbol: "cctv"
            model: form.cameras
            currentIndex: model.findIndex(c => c.value === form.point)
            onActivated: form.point = currentValue
        }
        KitSegmentedControl {
            vertical: form.width < Tokens.scaled(275)
            width: Math.min(parent.width, implicitWidth)
            objectName: "placementMode"
            label: qsTr("Edit camera")
            compact: true
            labels: [qsTr("Position"), qsTr("View sector")]
            currentIndex: form.aiming ? 1 : 0
            onSelected: index => {
                if (index === 0)
                    form.loadPosition();
                else
                    form.startAim();
            }
        }
        KitButton {
            id: showLive
            objectName: "viewCalibrationLive"
            visible: form.aiming && !!form.marker?.camera
            text: qsTr("Live")
            symbol: "radio"
            checkable: true
        }
    }
    RowLayout {
        Layout.fillWidth: true
        MapSurface {
            objectName: "placementBoard"
            Layout.preferredWidth: 1
            Layout.fillWidth: true
            Layout.preferredHeight: Tokens.scaled(210)
            scene: form.scene
            point: form.point
            counts: ({})
            picking: true
            draftSector: form.aiming && direction.acceptable && angle.acceptable ? ({
                    bearing: direction.value,
                    hfov: angle.value
                }) : null
            landmarks: !form.aiming && east.acceptable && north.acceptable ? [
                {
                    x: east.value,
                    y: north.value,
                    label: "+"
                }
            ] : []
            onPicked: (x, y) => form.pick(x, y)
        }
        Loader {
            active: form.aiming && showLive.checked && !!form.marker?.camera
            visible: active
            Layout.fillWidth: true
            Layout.preferredWidth: 1
            Layout.preferredHeight: Tokens.scaled(210)
            sourceComponent: Rectangle {
                color: Tokens.video
                clip: true
                LivePreview {
                    id: stream
                    objectName: "calibrationLive"
                    anchors.fill: parent
                    surface: GstGLQt6VideoItem {
                        parent: stream
                        anchors.fill: parent
                        visible: stream.ready
                    }
                    Component.onCompleted: stream.open(form.workspace, form.point, true)
                }
                KitLabel {
                    visible: !stream.ready
                    anchors.centerIn: parent
                    width: parent.width - 2 * Tokens.space2
                    color: Tokens.textOnVideo
                    horizontalAlignment: Text.AlignHCenter
                    text: stream.point ? qsTranslate("MapEventPanel", "Connecting to live video…") : qsTranslate("MapEventPanel", "Live video unavailable")
                }
            }
        }
    }
    KitLabel {
        Layout.fillWidth: true
        secondary: true
        typeSize: Tokens.textCaption
        text: form.aiming ? (form.marker?.camera ? qsTr("Select a landmark in the camera direction or enter the bearing.") : qsTr("Place the camera on this surface first.")) : qsTr("Click the camera position or enter its coordinates.")
    }
    Flow {
        Layout.fillWidth: true
        spacing: Tokens.space2
        visible: !form.aiming
        MapNumber {
            id: east
            objectName: "mapPositionX"
            label: form.floor ? qsTr("X (0-1)") : qsTr("Longitude")
            minimum: form.floor ? 0 : -180
            maximum: form.floor ? 1 : 180
        }
        MapNumber {
            id: north
            objectName: "mapPositionY"
            label: form.floor ? qsTr("Y (0-1)") : qsTr("Latitude")
            minimum: form.floor ? 0 : -85.051129
            maximum: form.floor ? 1 : 85.051129
        }
    }
    Flow {
        Layout.fillWidth: true
        spacing: Tokens.space2
        visible: form.aiming && !!form.marker?.camera
        MapNumber {
            id: direction
            objectName: "mapBearing"
            label: qsTr("Bearing (°)")
            minimum: 0
            maximum: 360
        }
        MapNumber {
            id: angle
            objectName: "mapField"
            label: qsTr("Field of view (°)")
            minimum: 0.1
            maximum: 179.9
        }
        MapNumber {
            id: scale
            visible: form.genericPan
            label: qsTr("Degrees per pan unit")
            minimum: -36000
            maximum: 36000
        }
        MapNumber {
            id: tele
            visible: !!form.reference.ptz
            label: qsTr("Telephoto field (°)")
            minimum: 0.1
            maximum: angle.value
        }
    }
    KitLabel {
        visible: form.aiming && !!form.reference.ptz && !form.currentCamera
        secondary: true
        text: qsTr("Wait for a stationary camera and select the landmark again.")
    }
    KitButton {
        objectName: "saveMapCamera"
        primary: true
        text: form.aiming ? qsTr("Save sector") : qsTr("Save position")
        enabled: !!form.scene.current.id && !!form.point && (form.aiming ? form.currentCamera && direction.acceptable && angle.acceptable && (!form.genericPan || (scale.acceptable && scale.value !== 0)) && (!form.reference.ptz || !tele.text || tele.acceptable) : east.acceptable && north.acceptable && !form.marker?.source_plan_id)
        onClicked: form.aiming ? form.saveView() : form.manager.place(form.floor ? form.scene.current.id : "", form.point, east.value, north.value)
    }
    GridLayout {
        columns: width >= Tokens.scaled(460) ? 3 : 1
        rowSpacing: Tokens.space1
        columnSpacing: Tokens.space2
        visible: !!form.marker && form.scene.supportsNeighbors
        Layout.fillWidth: true
        KitChoice {
            id: neighborDirection
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            objectName: "neighborDirection"
            label: qsTr("Frame direction")
            symbol: "chevron-up"
            model: [
                {text: qsTr("Up"), value: "up"}, {text: qsTr("Right"), value: "right"},
                {text: qsTr("Down"), value: "down"}, {text: qsTr("Left"), value: "left"}
            ]
            currentIndex: 0
            onActivated: neighborTarget.currentIndex = neighborTarget.savedIndex
        }
        KitChoice {
            id: neighborTarget
            objectName: "neighborTarget"
            Layout.fillWidth: true
            label: qsTr("Neighboring camera")
            symbol: "cctv"
            readonly property string savedTarget: form.scene.links.find(link =>
                link.point_id === form.point && link.direction === neighborDirection.currentValue)?.target_point_id || ""
            readonly property int savedIndex: Math.max(0, model.findIndex(camera => camera.value === savedTarget))
            onSavedIndexChanged: currentIndex = savedIndex
            onModelChanged: currentIndex = savedIndex
            model: {
                const placed = form.scene.placedPoints
                return [{text: qsTr("Automatic"), value: ""}].concat(form.cameras.filter(c =>
                    c.value !== form.point && placed.includes(c.value)))
            }
            currentIndex: savedIndex
        }
        KitButton {
            objectName: "saveMapNeighbor"
            symbol: "link-2"
            text: qsTr("Save neighboring camera")
            enabled: neighborTarget.currentIndex >= 0 && neighborTarget.currentValue !== neighborTarget.savedTarget
            onClicked: form.manager.setNeighbor(form.point, neighborDirection.currentValue, neighborTarget.currentValue)
        }
    }
}
