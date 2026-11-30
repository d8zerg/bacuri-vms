pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ScrollView {
    id: view
    readonly property Flickable viewport: contentItem as Flickable
    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

    function revealFocus() {
        const target = Window.window?.activeFocusItem
        if (!visible || !target || !viewport) return
        let ancestor = target
        let field = target
        while (ancestor && ancestor !== viewport.contentItem) {
            if (ancestor instanceof Flickable) field = ancestor
            const group = ancestor.parent
            // Keep a field and its caption together when both fit in the viewport.
            if (group instanceof ColumnLayout && group.visibleChildren.length === 2
                    && group.visibleChildren[0] instanceof Label && group.visibleChildren[1] === ancestor
                    && group.height + 2 * Tokens.space1 <= viewport.height)
                field = group
            ancestor = group
        }
        if (!ancestor || field.height > viewport.height) return
        const top = field.mapToItem(viewport.contentItem, 0, 0).y
        const margin = Tokens.space1
        const bottom = top + field.height + margin
        let next = viewport.contentY
        if (top - margin < next) next = top - margin
        else if (bottom > next + viewport.height) next = bottom - viewport.height
        viewport.contentY = Math.max(viewport.originY, Math.min(next, viewport.originY + viewport.contentHeight - viewport.height))
    }
    onAvailableHeightChanged: Qt.callLater(revealFocus)
    onContentHeightChanged: Qt.callLater(revealFocus)
    onAvailableWidthChanged: Qt.callLater(revealFocus)
    Connections {
        target: view.Window.window
        function onActiveFocusItemChanged() { if (view.visible) Qt.callLater(view.revealFocus) }
    }
}
