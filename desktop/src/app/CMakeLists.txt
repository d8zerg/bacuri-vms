pkg_check_modules(XCB REQUIRED IMPORTED_TARGET xcb)
set_source_files_properties(AlertLabels.qml StatusText.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
qt_add_library(bacuri-vms-client-app STATIC)
qt_add_qml_module(bacuri-vms-client-app
    URI Bacuri.Vms.Client.App
    VERSION 1.0
    OUTPUT_DIRECTORY ${qml_dir}/App
    DEPENDENCIES QtQuick QtQml.Models Bacuri.Vms.Client.Ui
    SOURCES
        help_portal.cpp help_portal.hpp
        server_directory.cpp server_directory.hpp
        feature_types.hpp
        window_commands.cpp window_commands.hpp command_actions.cpp shell_commands.cpp view_commands.cpp
        palette_index.cpp palette_index.hpp point_model.cpp point_model.hpp navigation.cpp navigation.hpp
        workspace.cpp workspace_alerts.cpp workspace_layouts.cpp workspace.hpp window_group.cpp window_group.hpp
        layout_editor.cpp layout_editor.hpp wall_layout.cpp wall_layout.hpp
        viewing_history.cpp viewing_history.hpp missed_summary.cpp missed_summary.hpp
        shift_handover.cpp shift_handover.hpp
        investigation_cases.cpp investigation_cases.hpp
    QML_FILES WallView.qml WallEditorPanel.qml InvestigationPage.qml InvestigationCell.qml FramePtz.qml FrameNeighbors.qml NeighborStrip.qml ArchiveScale.qml CameraSetupPage.qml FleetPage.qml MapPage.qml MapAdministration.qml MapPackages.qml MapPlacement.qml MapReference.qml MapNumber.qml MapSurface.qml MapMarker.qml MapEventPanel.qml AlertPage.qml AlertTask.qml AlertCard.qml AlertJournal.qml AlertListItem.qml AlertLabels.qml BatchForm.qml BatchChannels.qml BatchReceipt.qml RecordingForm.qml RecordingEditor.qml SiteAdministrationPage.qml AdminDrawer.qml DiscardDialog.qml AdminDisclosure.qml AdminCheck.qml AccessForms.qml StorageForm.qml NodeForm.qml MaskForm.qml HelpNotice.qml CameraList.qml ServerPicker.qml VideoPlayerView.qml ExportJobCard.qml CommandPanel.qml CameraMenu.qml Shell.qml AppearancePage.qml ShortcutSettings.qml LanguageSwitch.qml PointFilters.qml PointStatus.qml StatusText.qml PointRow.qml
    QML_FILES MissedPanel.qml ShiftPanel.qml OfflineExportWindow.qml CaseEditor.qml VideoRuleForm.qml RuleGeometry.qml
    NO_IMPORT_SCAN
)
target_include_directories(bacuri-vms-client-app PUBLIC .. PRIVATE .)
target_link_libraries(bacuri-vms-client-app PRIVATE PkgConfig::XCB PUBLIC Qt6::DBus Qt6::WebSockets Qt6::Quick Qt6::Concurrent bacuri-vms-client-media bacuri-vms-client-site
    bacuri-vms-client-uiplugin bacuri-vms-client-settings bacuri-vms-client-settingsplugin
    bacuri-vms-client-administration bacuri-vms-client-alerts bacuri-vms-client-maps bacuri-vms-client-mapplugin bacuri-vms-client-live bacuri-vms-client-archive bacuri-vms-client-export)
