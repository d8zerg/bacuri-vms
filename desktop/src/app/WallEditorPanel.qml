pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import Bacuri.Vms.Client.Ui

AdminDrawer {
    id: panel
    title: qsTr("Layouts")
    objectName: "wallEditor"
    property string site
    property var current: ({})
    property var original: ({})
    property var ordered: []
    property string pendingKey
    property bool editing: false
    signal viewLayout(string key)
    signal deleted(string key)
    function show(layout, opener, initialOrder) {
        editor.clear()
        pendingKey = ""
        current = layout || ({})
        site = current.site || workspace.siteIds[0] || ""
        original = ({})
        ordered = []
        editing = false
        if (initialOrder?.length) startEdit(current, initialOrder)
        workspace.refreshLayouts()
        showFrom(opener)
    }
    function startEdit(layout, order) {
        editor.clear()
        original = canEdit(layout) ? layout.data : ({})
        ordered = (order || layout?.data?.points || []).filter(p => !!p && workspace.points.lookup(p).site_id === site)
        editing = true
    }
    function canEdit(layout) {
        return !!layout?.data?.editable && !layout.data.points.some(p => !p || !workspace.points.lookup(p).id)
    }
    function swap(from, to) {
        if (to < 0 || to >= ordered.length || from === to) return
        const list = ordered.slice()
        list.splice(to, 0, list.splice(from, 1)[0])
        ordered = list
    }
    LayoutEditor {
        id: editor
        objectName: "layoutEditorOperations"
        onSaved: key => panel.pendingKey = key
        onRemoved: {
            const key = "layout/" + panel.site + "/" + panel.original.id
            panel.editing = false
            panel.original = ({})
            panel.deleted(key)
        }
    }
    Connections {
        target: panel.workspace
        function onLayoutsChanged() {
            if (!panel.pendingKey || !panel.workspace.monitorLayouts.some(layout => layout.key === panel.pendingKey)) return
            const key = panel.pendingKey
            panel.pendingKey = ""
            if (!panel.visible) return
            panel.close()
            panel.viewLayout(key)
        }
    }
    body: ColumnLayout {
        spacing: Tokens.space3
        Loader {
            Layout.fillWidth: true
            active: !panel.editing
            sourceComponent: ColumnLayout {
                KitChoice {
                    Layout.fillWidth: true
                    visible: count > 1
                    label: qsTr("Site")
                    symbol: "link-2"
                    model: panel.workspace.siteIds.map(s => ({value: s, text: s}))
                    currentIndex: model.findIndex(row => row.value === panel.site)
                    onActivated: panel.site = currentValue
                }
                Repeater {
                    model: panel.workspace.monitorLayouts.filter(layout => layout.site === panel.site)
                    delegate: RowLayout {
                        required property var modelData
                        Layout.fillWidth: true
                        KitButton {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            text: parent.modelData.name
                            symbol: parent.modelData.data.shared ? "users-round" : "layers"
                            display: AbstractButton.TextBesideIcon
                            onClicked: {
                                panel.close()
                                panel.viewLayout(parent.modelData.key)
                            }
                        }
                        KitButton {
                            symbol: "pencil"
                            text: panel.canEdit(parent.modelData) ? qsTr("Edit layout") : qsTr("Copy layout")
                            onClicked: panel.startEdit(parent.modelData)
                        }
                    }
                }
                KitButton {
                    objectName: "newWallLayout"
                    primary: true
                    text: qsTr("New layout")
                    enabled: !!panel.site
                    onClicked: panel.startEdit(panel.current.temporary ? panel.current : ({}))
                }
            }
        }
        Loader {
            Layout.fillWidth: true
            active: panel.editing
            sourceComponent: ColumnLayout {
                id: form
                property bool confirmDelete: false
                KitField {
                    id: layoutName
                    objectName: "wallLayoutName"
                    Layout.fillWidth: true
                    label: qsTr("Layout name")
                    placeholderText: label
                    characterLimit: 80
                    text: panel.original.name || ""
                }
                CheckBox {
                    id: shared
                    objectName: "wallLayoutShared"
                    visible: panel.workspace.adminSites.includes(panel.site)
                    text: qsTr("Shared layout")
                    checked: panel.original.shared === true
                }
                Repeater {
                    model: panel.ordered
                    delegate: RowLayout {
                        id: camera
                        required property int index
                        required property string modelData
                        Layout.fillWidth: true
                        KitLabel {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            text: panel.workspace.points.lookupAt(camera.modelData, panel.workspace.points.version).name || qsTr("Camera unavailable")
                            wrapMode: Text.NoWrap
                            elide: Text.ElideRight
                        }
                        KitButton {
                            text: qsTr("Move up")
                            symbol: "chevron-up"
                            enabled: camera.index > 0
                            onClicked: panel.swap(camera.index, camera.index - 1)
                        }
                        KitButton {
                            text: qsTr("Move down")
                            symbol: "chevron-down"
                            enabled: camera.index < panel.ordered.length - 1
                            onClicked: panel.swap(camera.index, camera.index + 1)
                        }
                        KitButton {
                            text: qsTr("Remove camera")
                            symbol: "circle-x"
                            onClicked: panel.ordered = panel.ordered.filter(id => id !== camera.modelData)
                        }
                    }
                }
                KitChoice {
                    objectName: "wallAddCamera"
                    Layout.fillWidth: true
                    label: qsTr("Add camera")
                    symbol: "cctv"
                    enabled: panel.ordered.length < 16
                    model: {
                        const points = panel.workspace.points
                        return [{value: "", text: qsTr("Add camera")}].concat(points.forSiteAt(panel.site, points.version)
                            .filter(point => !panel.ordered.includes(point.value)))
                    }
                    currentIndex: 0
                    onActivated: if (currentValue) panel.ordered = panel.ordered.concat([currentValue])
                }
                KitLabel {
                    Layout.fillWidth: true
                    text: editor.error
                    visible: !!text
                    Accessible.role: Accessible.AlertMessage
                }
                Flow {
                    Layout.fillWidth: true
                    spacing: Tokens.space2
                    KitButton {
                        objectName: "saveWallLayout"
                        primary: true
                        text: qsTr("Save")
                        enabled: !editor.busy && !!layoutName.text.trim() && panel.ordered.length > 0
                        onClicked: editor.save(panel.workspace, panel.site, panel.original, layoutName.text,
                                               shared.checked, panel.ordered)
                    }
                    KitButton {
                        text: qsTr("Cancel")
                        enabled: !editor.busy
                        onClicked: panel.editing = false
                    }
                    KitButton {
                        text: qsTr("Delete layout")
                        visible: !!panel.original.id
                        enabled: !editor.busy
                        onClicked: form.confirmDelete = true
                    }
                }
                Flow {
                    Layout.fillWidth: true
                    spacing: Tokens.space2
                    visible: form.confirmDelete
                    KitLabel { text: qsTr("Delete this layout?") }
                    KitButton {
                        text: qsTr("Delete")
                        enabled: !editor.busy
                        onClicked: editor.remove(panel.workspace, panel.site, panel.original)
                    }
                    KitButton { text: qsTr("Cancel"); onClicked: form.confirmDelete = false }
                }
            }
        }
    }
}
