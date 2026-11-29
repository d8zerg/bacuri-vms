pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import Bacuri.Vms.Client.Ui

ColumnLayout {
    id: pane
    required property PointFilterModel proxy
    required property bool compact
    required property bool showHeading
    required property bool loading
    required property string currentPoint
    readonly property alias list: list
    readonly property alias filterPanel: filters
    readonly property real minimumListHeight: filters.implicitHeight + heading.implicitHeight + Tokens.scaled(80)
    signal chosen(string id)
    spacing: Tokens.space1

    RowLayout {
        id: heading
        visible: pane.showHeading || pane.loading
        Layout.fillWidth: true
        KitLabel {
            visible: pane.showHeading
            text: pane.compact ? qsTranslate("Shell", "Cameras") : qsTranslate("Shell", "Observation points")
            typeSize: Tokens.textPanelTitle
            font.weight: Font.DemiBold
            Layout.fillWidth: true
        }
        KitLabel {
            visible: pane.loading
            text: qsTranslate("Shell", "Updating observation points…")
            Accessible.role: Accessible.StatusBar
        }
    }
    PointFilters {
        id: filters
        Layout.fillWidth: true
        proxy: pane.proxy
        searchLabel: pane.compact ? qsTr("Find camera") : qsTranslate("PointFilters", "Search by name or ID")
    }
    KitLabel {
        Layout.fillWidth: true
        visible: filters.resultCount === 0
        text: qsTranslate("Shell", "No observation points match these filters.")
        Accessible.role: Accessible.StatusBar
    }
    ListView {
        id: list
        objectName: "pointList"
        model: pane.proxy
        Layout.fillWidth: true
        Layout.fillHeight: true
        Layout.minimumHeight: 0
        clip: true
        activeFocusOnTab: true
        keyNavigationEnabled: true
        spacing: pane.compact ? 0 : Tokens.space1
        Accessible.role: Accessible.List
        Accessible.name: qsTranslate("Shell", "Observation points")
        ScrollBar.vertical: ScrollBar {}
        Keys.onReturnPressed: if (currentIndex >= 0) pane.chosen(pane.proxy.idAt(currentIndex))
        Keys.onEnterPressed: if (currentIndex >= 0) pane.chosen(pane.proxy.idAt(currentIndex))
        delegate: PointRow {
            compact: pane.compact
            checked: pane.compact ? point.id === pane.currentPoint : ListView.isCurrentItem
            focusIndicator: visualFocus || (ListView.isCurrentItem && list.activeFocus)
            onClicked: { list.currentIndex = index; pane.chosen(point.id) }
        }
    }
}
