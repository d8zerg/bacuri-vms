#pragma once

#include "administration/camera_setup.hpp"
#include "export/export_jobs.hpp"
#include "archive/archive_player.hpp"
#include "live/live_preview.hpp"

namespace bacuri::vms::client
{
struct CameraSetupType {
    Q_GADGET
    QML_FOREIGN(CameraSetup)
    QML_NAMED_ELEMENT(CameraSetup)
};
struct ArchivePlayerType {
    Q_GADGET
    QML_FOREIGN(ArchivePlayer)
    QML_NAMED_ELEMENT(ArchivePlayer)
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
} // namespace bacuri::vms::client
