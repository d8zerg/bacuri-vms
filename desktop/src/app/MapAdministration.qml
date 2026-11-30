pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtQuick.Dialogs
import Bacuri.Vms.Client.Ui

AdminDrawer {
    id: drawer
    required property string scope
    required property MapScene scene
    required property string selectedPoint
    property int section: 0
    readonly property var cameras: {
        return workspace.points.forSiteAt(scope, workspace.points.version)
    }
    title: qsTr("Manage maps")
    preferredWidth: section === 3 ? 740 : 560
    onSectionChanged: if (visible)
        Qt.callLater(scrollToTop)
    onScopeChanged: if (visible) {
        management.attach(null, "");
        close();
    }
    onAboutToShow: management.attach(workspace, scope)
    onClosed: management.attach(null, "")
    MapManagement {
        id: management
        objectName: "mapManagement"
        onSaved: plan => {
            if (plan) {
                drawer.scene.select("plan/" + plan);
                drawer.section = 2;
            }
            drawer.scene.read();
        }
    }
    body: Component {
        ColumnLayout {
            spacing: Tokens.space3
            Flow {
                Layout.fillWidth: true
                spacing: Tokens.space2
                KitSegmentedControl {
                    vertical: drawer.availableWidth < Tokens.scaled(400)
                    width: Math.min(parent.width, implicitWidth)
                    objectName: "mapTools"
                    label: drawer.title
                    compact: true
                    labels: [qsTr("Regions"), qsTr("New floor"), qsTr("Camera"), qsTr("Georeference")]
                    enabled: !management.busy
                    currentIndex: drawer.section
                    onSelected: index => {
                        management.discardPreview();
                        drawer.section = index;
                    }
                }
                KitChoice {
                    id: surfaceChoice
                    objectName: "mapEditSurface"
                    visible: drawer.section >= 2 && model.length > 0
                    enabled: !management.busy
                    label: qsTr("Surface")
                    symbol: "layers"
                    model: drawer.scene.surfaces.filter(s => drawer.section !== 3 || s.plan).map(s => ({
                                text: s.name,
                                value: s.key
                            }))
                    currentIndex: model.findIndex(s => s.value === drawer.scene.surface)
                    displayText: currentIndex >= 0 ? currentText : label
                    onActivated: {
                        management.discardPreview();
                        drawer.scene.select(currentValue);
                    }
                }
            }
            Loader {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                sourceComponent: [packages, newFloor, placement, reference][drawer.section]
            }
            KitLabel {
                Layout.fillWidth: true
                visible: !!management.notice
                Accessible.role: Accessible.AlertMessage
                text: management.notice === "saved" ? qsTr("Saved") : management.notice === "queued" ? qsTr("Queued") : management.notice === "invalid_package" ? qsTr("Invalid map package") : management.notice === "georeference_changed" ? qsTr("The map changed. Preview it again before saving.") : management.notice ? drawer.workspace.describeError(management.notice) : ""
            }
        }
    }
    Component {
        id: packages
        MapPackages {
            manager: management
            scene: drawer.scene
            workspace: drawer.workspace
        }
    }
    Component {
        id: placement
        MapPlacement {
            workspace: drawer.workspace
            manager: management
            scene: drawer.scene
            cameras: drawer.cameras
            initialPoint: drawer.selectedPoint
        }
    }
    Component {
        id: reference
        MapReference {
            manager: management
            scene: drawer.scene
            workspace: drawer.workspace
            scope: drawer.scope
        }
    }
    Component {
        id: newFloor
        ColumnLayout {
            id: form
            objectName: "newMapFloor"
            property url file
            enabled: !management.busy
            FileDialog {
                id: png
                objectName: "floorFileDialog"
                nameFilters: ["PNG (*.png *.PNG)"]
                onAccepted: form.file = selectedFile
            }
            KitField {
                id: name
                objectName: "mapPlanName"
                label: qsTr("Floor name")
                placeholderText: label
                characterLimit: 128
                Layout.preferredWidth: Tokens.scaled(230)
            }
            RowLayout {
                KitButton {
                    objectName: "chooseFloorFile"
                    text: qsTr("Choose PNG")
                    symbol: "file-down"
                    display: AbstractButton.TextBesideIcon
                    onClicked: png.open()
                }
                KitLabel {
                    Layout.fillWidth: true
                    elide: Text.ElideMiddle
                    maximumLineCount: 1
                    textFormat: Text.PlainText
                    text: decodeURIComponent(form.file.toString().split("/").pop())
                }
            }
            KitButton {
                objectName: "addMapFloor"
                text: qsTr("Add floor")
                primary: true
                enabled: !!name.text.trim() && !!form.file.toString()
                onClicked: management.addPlan(name.text, form.file)
            }
        }
    }
}
