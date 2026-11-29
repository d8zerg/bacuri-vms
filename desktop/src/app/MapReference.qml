pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import Bacuri.Vms.Client.Ui

ColumnLayout {
    id: form
    objectName: "referenceForm"
    required property MapManagement manager
    required property MapScene scene
    required property Workspace workspace
    required property string scope
    readonly property string plan: scene.current.plan ? scene.current.id : ""
    readonly property var regions: scene.surfaces.filter(s => !s.plan)
    property int method: 0
    property int activeAnchor: 0
    property var choices: ({})
    readonly property var checked: manager.preview
    readonly property var conflicts: (checked.cameras || []).filter(c => c.existing)
    readonly property var landmarks: method === 0 ? [first, second] : [first]
    function existingSource(camera) {
        const other = scene.surfaces.find(s => s.plan && s.id === camera.existing_plan_id);
        return other ? other.name : qsTr("Manual position");
    }
    function invalidate() {
        if (manager.preview.token)
            manager.discardPreview();
    }
    function loadPlan() {
        if (!first || !second || !building)
            return;
        invalidate();
        const d = scene.current.definition || {};
        method = d.width_m !== undefined ? 1 : 0;
        activeAnchor = 0;
        first.load(d.anchor);
        second.load(d.second);
        metres.text = String(d.width_m ?? "");
        bearing.text = String(d.bearing ?? 0);
        building.text = d.building || "";
    }
    function inspect() {
        let d = {};
        if (method !== 2) {
            d.anchor = first.values;
            if (method === 0)
                d.second = second.values;
            else {
                d.width_m = metres.value;
                d.bearing = bearing.value;
            }
            if (building.text.trim())
                d.building = building.text.trim();
        }
        manager.inspectPlan(plan, d);
    }
    function pick(planSide, x, y) {
        const anchor = activeAnchor === 0 ? first : second;
        anchor.pick(planSide, x, y);
        if (method === 0 && !activeAnchor && first.complete && !second.complete)
            activeAnchor = 1;
    }
    onPlanChanged: loadPlan()
    Component.onCompleted: {
        regionScene.attach(workspace, scope);
        loadPlan();
    }
    MapScene {
        id: regionScene
    }
    Connections {
        target: form.manager
        function onPreviewChanged() {
            form.choices = {};
            const center = form.checked.footprint?.center;
            if (!center)
                return;
            const covers = r => r.bounds?.length === 4 && r.bounds[1] <= center[1] && center[1] <= r.bounds[3] && (r.bounds[0] <= r.bounds[2] ? r.bounds[0] <= center[0] && center[0] <= r.bounds[2] : center[0] >= r.bounds[0] || center[0] <= r.bounds[2]);
            if (!covers(regionScene.current)) {
                const match = form.regions.filter(covers).sort((a, b) => b.max_zoom - a.max_zoom)[0];
                if (match)
                    regionScene.select(match.key);
            }
            Qt.callLater(() => map.fitFootprint());
        }
    }
    component AnchorFields: Flow {
        id: anchor
        required property string key
        readonly property bool complete: px.acceptable && py.acceptable && lng.acceptable && lat.acceptable
        readonly property var values: ({
                x: px.value,
                y: py.value,
                lng: lng.value,
                lat: lat.value
            })
        function load(a) {
            px.text = String(a?.x ?? "");
            py.text = String(a?.y ?? "");
            lng.text = String(a?.lng ?? "");
            lat.text = String(a?.lat ?? "");
        }
        function pick(planSide, x, y) {
            const a = planSide ? px : lng, b = planSide ? py : lat;
            a.text = String(Number(x.toFixed(8)));
            b.text = String(Number(y.toFixed(8)));
        }
        Layout.fillWidth: true
        spacing: Tokens.space2
        MapNumber {
            id: px
            objectName: anchor.key + "x"
            label: "X"
            minimum: 0
            maximum: 1
            onTextChanged: form.invalidate()
        }
        MapNumber {
            id: py
            objectName: anchor.key + "y"
            label: "Y"
            minimum: 0
            maximum: 1
            onTextChanged: form.invalidate()
        }
        MapNumber {
            id: lng
            objectName: anchor.key + "lng"
            label: qsTr("Longitude")
            minimum: -180
            maximum: 180
            onTextChanged: form.invalidate()
        }
        MapNumber {
            id: lat
            objectName: anchor.key + "lat"
            label: qsTr("Latitude")
            minimum: -85.051129
            maximum: 85.051129
            onTextChanged: form.invalidate()
        }
    }
    spacing: Tokens.space2
    enabled: !manager.busy
    KitLabel {
        visible: !form.plan
        text: qsTr("Select a floor plan.")
    }
    ColumnLayout {
        Layout.fillWidth: true
        visible: !!form.plan
        spacing: Tokens.space2
        Flow {
            Layout.fillWidth: true
            spacing: Tokens.space2
            KitSegmentedControl {
                objectName: "referenceMethod"
                label: qsTr("Reference method")
                compact: true
                labels: form.scene.current.definition ? [qsTr("Two landmarks"), qsTr("Known width"), qsTr("Unlink")] : [qsTr("Two landmarks"), qsTr("Known width")]
                currentIndex: form.method
                onSelected: i => {
                    form.invalidate();
                    form.method = i;
                    form.activeAnchor = 0;
                }
            }
            KitSegmentedControl {
                objectName: "activeAnchor"
                visible: form.method === 0
                compact: true
                label: qsTr("Landmark")
                labels: ["A", "B"]
                currentIndex: form.activeAnchor
                onSelected: i => form.activeAnchor = i
            }
            KitChoice {
                visible: form.method !== 2 && form.regions.length > 0
                label: qsTr("Region")
                symbol: "map-pin"
                model: form.regions.map(r => ({
                            text: r.name,
                            value: r.key
                        }))
                currentIndex: model.findIndex(m => m.value === regionScene.surface)
                onActivated: regionScene.select(currentValue)
            }
        }
        KitLabel {
            visible: form.method !== 2
            text: form.regions.length ? qsTr("Mark the same landmark on the floor and on the region map.") : qsTr("Enter the geographic coordinates of the floor landmark.")
            secondary: true
            typeSize: Tokens.textCaption
        }
        GridLayout {
            Layout.fillWidth: true
            visible: form.method !== 2
            columns: width > Tokens.scaled(480) ? 2 : 1
            MapSurface {
                objectName: "referenceFloor"
                Layout.fillWidth: true
                Layout.preferredWidth: 1
                Layout.preferredHeight: Tokens.scaled(175)
                scene: form.scene
                point: ""
                counts: ({})
                picking: true
                landmarks: form.landmarks.map((a, i) => ({
                            x: a.values.x,
                            y: a.values.y,
                            label: i ? "B" : "A"
                        })).filter(p => Number.isFinite(p.x) && Number.isFinite(p.y))
                onPicked: (x, y) => form.pick(true, x, y)
            }
            MapSurface {
                id: map
                objectName: "referenceOverlay"
                Layout.fillWidth: true
                Layout.preferredWidth: 1
                Layout.preferredHeight: Tokens.scaled(175)
                visible: form.regions.length > 0
                scene: regionScene
                point: ""
                counts: ({})
                picking: true
                footprint: form.checked.footprint?.corners || []
                overlayImage: form.scene.asset
                overlayOpacity: opacitySlider.value
                landmarks: {
                    const labels = form.landmarks.map((a, i) => ({
                                x: a.values.lng,
                                y: a.values.lat,
                                label: i ? "B" : "A"
                            })).filter(p => Number.isFinite(p.x) && Number.isFinite(p.y));
                    for (const c of form.checked.cameras || []) {
                        const name = form.workspace.points.lookup(c.point_id).name || c.point_id;
                        labels.push({
                            x: c.projected[0],
                            y: c.projected[1],
                            label: name
                        });
                        if (c.existing)
                            labels.push({
                                x: c.existing[0],
                                y: c.existing[1],
                                label: name + " · " + form.existingSource(c)
                            });
                    }
                    return labels;
                }
                onAvailableChanged: if (available && footprint.length)
                    Qt.callLater(() => map.fitFootprint())
                onPicked: (x, y) => form.pick(false, x, y)
            }
        }
        RowLayout {
            visible: !!form.checked.footprint && map.visible
            KitLabel {
                text: qsTr("Plan opacity")
                typeSize: Tokens.textCaption
            }
            Slider {
                id: opacitySlider
                from: 0
                to: 1
                value: 0.55
                Accessible.name: qsTr("Plan opacity")
            }
        }
        AdminDisclosure {
            id: coordinates
            objectName: "referenceCoordinates"
            visible: form.method !== 2
            text: qsTr("Coordinates and building")
            checked: !form.regions.length
        }
        AnchorFields {
            id: first
            key: "anchorA"
            visible: coordinates.checked && form.method !== 2 && !form.activeAnchor
        }
        AnchorFields {
            id: second
            key: "anchorB"
            visible: coordinates.checked && form.method === 0 && form.activeAnchor === 1
        }
        RowLayout {
            visible: form.method === 1
            MapNumber {
                id: metres
                objectName: "planWidth"
                label: qsTr("Image width (m)")
                minimum: 0.25
                maximum: 40075016.7
                onTextChanged: form.invalidate()
            }
            MapNumber {
                id: bearing
                label: qsTr("Bearing (°)")
                minimum: 0
                maximum: 360
                onTextChanged: form.invalidate()
            }
        }
        KitField {
            id: building
            visible: coordinates.checked && form.method !== 2
            label: qsTr("Building")
            placeholderText: label
            maximumLength: 128
            onTextChanged: form.invalidate()
        }
        KitLabel {
            visible: form.method === 2
            text: qsTr("Preview the removal of the geographic link before saving.")
            secondary: true
        }
        KitLabel {
            visible: !!form.checked.footprint
            text: qsTr("Width %1 m · Bearing %2°").arg(Math.round(form.checked.footprint?.width_m || 0)).arg(Math.round(form.checked.footprint?.bearing || 0))
        }
        Repeater {
            model: form.conflicts
            delegate: RowLayout {
                id: conflict
                required property var modelData
                Layout.fillWidth: true
                KitLabel {
                    Layout.fillWidth: true
                    textFormat: Text.PlainText
                    text: (form.workspace.points.lookup(conflict.modelData.point_id).name || conflict.modelData.point_id) + " · " + Math.round(conflict.modelData.distance_m) + " m"
                }
                KitChoice {
                    objectName: "source-" + conflict.modelData.point_id
                    label: qsTr("Coordinate source")
                    symbol: "map-pin"
                    model: [
                        {
                            text: form.existingSource(conflict.modelData),
                            value: "keep"
                        },
                        {
                            text: qsTr("Use this floor"),
                            value: "plan"
                        }
                    ]
                    currentIndex: model.findIndex(m => m.value === form.choices[conflict.modelData.point_id])
                    displayText: currentIndex >= 0 ? currentText : label
                    onActivated: form.choices = Object.assign({}, form.choices, {
                        [conflict.modelData.point_id]: currentValue
                    })
                }
            }
        }
        RowLayout {
            KitButton {
                objectName: "previewPlan"
                text: qsTr("Preview")
                enabled: form.method === 2 || (first.complete && (form.method === 0 ? second.complete : metres.acceptable && bearing.acceptable))
                onClicked: form.inspect()
            }
            KitButton {
                objectName: "saveReference"
                text: form.method === 2 ? qsTr("Unlink") : qsTr("Save link")
                primary: true
                enabled: !!form.checked.token && form.conflicts.every(c => !!form.choices[c.point_id])
                onClicked: form.manager.savePlan(form.choices)
            }
        }
    }
}
