pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Controls.impl
import QtQuick.Dialogs
import QtQuick.Layouts
import Bacuri.Vms.Client.Ui
import org.freedesktop.gstreamer.Qt6GLVideoItem

ApplicationWindow {
    id: win
    objectName: "offlineExportWindow"
    width: 980
    height: 690
    minimumWidth: 590
    minimumHeight: 420
    title: qsTr("Offline export viewer")
    color: Tokens.canvas
    property url bundle
    property url trustedKey

    component FileAction: KitButton {
        id: action
        Layout.minimumWidth: 0
        contentItem: RowLayout {
            spacing: Tokens.space2
            IconLabel { icon: action.icon; display: AbstractButton.IconOnly; Accessible.ignored: true }
            KitLabel {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                font: action.font
                text: action.text
                color: action.foreground
                Accessible.ignored: true
            }
        }
    }

    component FileLabel: KitLabel {
        required property url file
        property string placeholder
        readonly property string path: player.localPath(file)
        text: path ? path.split("/").pop() : placeholder
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        wrapMode: path ? Text.NoWrap : Text.Wrap
        elide: Text.ElideMiddle
        Accessible.description: path
        HoverHandler { id: hover }
        ToolTip.visible: hover.hovered && !!path
        ToolTip.delay: 500
        ToolTip.text: path
    }
    function utc(time: real): string {
        return new Date(time).toISOString().replace("T", " ").replace("Z", " UTC")
    }

    OfflineExport { id: player; objectName: "offlineExportPlayer" }

    FileDialog {
        id: bundleDialog
        title: qsTr("Open export package")
        nameFilters: [qsTr("Export packages (*.tar)")]
        onAccepted: { player.stop(); win.bundle = selectedFile }
    }
    FileDialog {
        id: keyDialog
        title: qsTr("Choose trusted site key")
        nameFilters: [qsTr("JSON files (*.json)")]
        onAccepted: { player.stop(); win.trustedKey = selectedFile }
    }
    onClosing: player.stop()
    Component.onCompleted: player.attach(surface)
    onVisibleChanged: {
        if (visible && bundle.toString() && trustedKey.toString())
            player.open(bundle, trustedKey)
    }

    KitScrollView {
        id: scroll
        objectName: "offlineScroll"
        rightPadding: ScrollBar.vertical.implicitWidth
        anchors.fill: parent
        anchors.margins: Tokens.space3
        clip: true
        contentWidth: availableWidth
        contentHeight: viewer.implicitHeight
        ColumnLayout {
            id: viewer
            width: scroll.availableWidth
            spacing: Tokens.space2
            ColumnLayout {
                id: header
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                spacing: Tokens.space2
                GridLayout {
                    id: files
                    Layout.minimumWidth: 0
                    Layout.fillWidth: true
                    columns: width < Tokens.scaled(460) ? 1 : 2
                    FileAction {
                        Layout.fillWidth: files.columns === 1
                        text: qsTr("Open export package")
                        symbol: "archive"
                        display: AbstractButton.TextBesideIcon
                        enabled: player.status !== "verifying"
                        onClicked: bundleDialog.open()
                    }
                    FileLabel { objectName: "offlineBundleName"; file: win.bundle }
                    FileAction {
                        Layout.fillWidth: files.columns === 1
                        text: qsTr("Choose trusted site key")
                        symbol: "key-round"
                        display: AbstractButton.TextBesideIcon
                        enabled: player.status !== "verifying"
                        onClicked: keyDialog.open()
                    }
                    FileLabel {
                        file: win.trustedKey
                        placeholder: qsTr("Use a key obtained separately from the package.")
                    }
                }
                GridLayout {
                    Layout.fillWidth: true
                    columns: width < Tokens.scaled(440) ? 1 : 2
                    KitButton {
                        text: qsTr("Verify and open")
                        primary: true
                        enabled: !!win.bundle.toString() && !!win.trustedKey.toString() && player.status !== "verifying"
                        onClicked: player.open(win.bundle, win.trustedKey)
                    }
                    KitLabel {
                        Layout.fillWidth: true
                        Accessible.role: Accessible.StatusBar
                        text: player.error || (player.status === "verifying" ? qsTr("Verifying export…")
                            : player.status === "verified" ? qsTr("Signature verified") + " · " + (player.caseNumber || player.point) : "")
                        color: player.error ? Tokens.danger : Tokens.ink
                    }
                }
                KitChoice {
                    objectName: "offlineCaseMaterial"
                    Layout.fillWidth: true
                    visible: !!player.caseNumber
                    label: qsTr("Case material")
                    symbol: "clipboard-list"
                    model: player.materials.map((item, index) => ({text: item.point + " · " + win.utc(item.start), value: index}))
                    currentIndex: player.material
                    onActivated: player.selectMaterial(currentIndex)
                }
            }
            Rectangle {
                Layout.preferredHeight: Math.max(Tokens.scaled(116), scroll.availableHeight - header.implicitHeight - footer.implicitHeight - 2 * viewer.spacing)
                Layout.fillWidth: true
                color: Tokens.surface
                border.color: Tokens.line
                GstGLQt6VideoItem {
                    id: surface
                    anchors.fill: parent
                    anchors.margins: 1
                }
                Rectangle {
                    anchors.fill: surface
                    visible: !player.frame
                    color: Tokens.surface
                }
                KitLabel {
                    anchors.centerIn: parent
                    visible: player.gap
                    text: qsTr("Gap in recording")
                    Accessible.role: Accessible.StatusBar
                }
            }
            ColumnLayout {
                id: footer
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                spacing: Tokens.space2
                Slider {
                    id: timeline
                    Layout.fillWidth: true
                    Accessible.name: qsTr("Export timeline (UTC)")
                    enabled: player.status === "verified"
                    from: player.begin
                    to: player.end || 1
                    Binding on value {
                        when: !timeline.pressed
                        value: player.position
                        restoreMode: Binding.RestoreNone
                    }
                    onMoved: { if (!pressed) player.seek(value) }
                    onPressedChanged: { if (!pressed) player.seek(value) }
                }
                RowLayout {
                    Layout.fillWidth: true
                    KitButton {
                        text: player.playing ? qsTr("Pause playback") : qsTr("Resume playback")
                        symbol: player.playing ? "pause" : "play"
                        enabled: player.status === "verified" && (!player.gap || player.nextAvailable)
                        onClicked: player.toggle()
                    }
                    KitButton {
                        text: qsTr("Next period")
                        symbol: "chevron-right"
                        enabled: player.nextAvailable
                        onClicked: player.next()
                    }
                    KitLabel {
                        Layout.fillWidth: true
                        text: player.status === "verified" ? win.utc(timeline.pressed ? timeline.value : player.position) : ""
                    }
                    KitLabel { text: player.codec === "h265" ? "H.265" : player.codec === "h264" ? "H.264" : "" }
                    KitButton {
                        objectName: "offlineSound"
                        visible: !!player.presentation.audio || player.sound
                        text: player.sound ? qsTr("Mute export sound") : qsTr("Play export sound")
                        checked: player.sound
                        symbol: "headphones"
                        onClicked: player.setSound(!player.sound)
                    }
                }
                KitLabel {
                    Layout.fillWidth: true
                    visible: !!player.caseNumber && !!player.presentation.node
                    text: qsTr("Recording node %1 · Camera %2").arg(player.presentation.node || "").arg(player.presentation.device || "")
                    textFormat: Text.PlainText
                    secondary: true
                }
                KitLabel {
                    Layout.fillWidth: true
                    visible: !!player.caseNumber && !!player.presentation.node
                    text: qsTr("Masks: %1").arg(player.presentation.maskCount || 0) + " · " +
                        (player.presentation.audio ? qsTr("Signed sound %1 - %2").arg(win.utc(player.presentation.audioBegin))
                            .arg(win.utc(player.presentation.audioEnd)) : qsTr("No sound in this period"))
                    secondary: true
                }
            }
        }
    }
}
