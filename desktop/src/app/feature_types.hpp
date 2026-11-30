#pragma once

#include "alerts/alert_work.hpp"
#include "maps/map_scene.hpp"
#include "maps/map_management.hpp"
#include "administration/camera_setup.hpp"
#include "administration/video_rule_editor.hpp"
#include "administration/site_administration.hpp"
#include "export/export_jobs.hpp"
#include "export/offline_export.hpp"
#include "archive/archive_player.hpp"
#include "archive/investigation.hpp"
#include "archive/archive_timeline.hpp"
#include "live/live_preview.hpp"
#include "live/wall_preview.hpp"
#include "live/audio_channel.hpp"

namespace bacuri::vms::client
{
struct MapManagementType {
    Q_GADGET
    QML_FOREIGN(MapManagement)
    QML_NAMED_ELEMENT(MapManagement)
};
struct MapSceneType {
    Q_GADGET
    QML_FOREIGN(MapScene)
    QML_NAMED_ELEMENT(MapScene)
};
struct AlertWorkType {
    Q_GADGET
    QML_FOREIGN(AlertWork)
    QML_NAMED_ELEMENT(AlertWork)
};
struct VideoRuleEditorType {
    Q_GADGET
    QML_FOREIGN(VideoRuleEditor)
    QML_NAMED_ELEMENT(VideoRuleEditor)
};
struct SiteAdministrationType {
    Q_GADGET
    QML_FOREIGN(SiteAdministration)
    QML_NAMED_ELEMENT(SiteAdministration)
};
struct CameraSetupType {
    Q_GADGET
    QML_FOREIGN(CameraSetup)
    QML_NAMED_ELEMENT(CameraSetup)
};
struct ArchiveTimelineType {
    Q_GADGET
    QML_FOREIGN(ArchiveTimeline)
    QML_NAMED_ELEMENT(ArchiveTimeline)
};
struct ArchivePlayerType {
    Q_GADGET
    QML_FOREIGN(ArchivePlayer)
    QML_NAMED_ELEMENT(ArchivePlayer)
};
struct InvestigationTrackType {
    Q_GADGET
    QML_FOREIGN(InvestigationTrack)
    QML_NAMED_ELEMENT(InvestigationTrack)
};
struct InvestigationClockType {
    Q_GADGET
    QML_FOREIGN(InvestigationClock)
    QML_NAMED_ELEMENT(InvestigationClock)
};
struct AudioChannelType {
    Q_GADGET
    QML_FOREIGN(AudioChannel)
    QML_NAMED_ELEMENT(AudioChannel)
};
struct WallPreviewType {
    Q_GADGET
    QML_FOREIGN(WallPreview)
    QML_NAMED_ELEMENT(WallPreview)
};
struct LivePreviewType {
    Q_GADGET
    QML_FOREIGN(LivePreview)
    QML_NAMED_ELEMENT(LivePreview)
};
struct ExportJobsType {
    Q_GADGET
    QML_FOREIGN(ExportJobs)
    QML_ANONYMOUS
};
struct OfflineExportType {
    Q_GADGET
    QML_FOREIGN(OfflineExport)
    QML_NAMED_ELEMENT(OfflineExport)
};
} // namespace bacuri::vms::client
