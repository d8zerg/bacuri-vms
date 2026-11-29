#include "export/export_jobs.hpp"
#include <QCoreApplication>

namespace bacuri::vms::client
{
using W = WindowCommands;
using S = CommandScope;
using P = ParameterType;

void installExportCommands(CommandRegistry& registry, ContextAccess context, FeatureAccess<ExportJobs> jobs)
{
    registry.add({"exports",
                  "Export jobs",
                  "file-down",
                  {},
                  S::Global,
                  P::None,
                  [context](const W& w) { return context(w).site().signedIn(); },
                  [context](W& w) { context(w).tool("exports", {}); }});
    addCameraCommand(
        registry, context, "export", "Export interval", "file-down", {}, P::Interval, {},
        [context, jobs](W& w, const CommandInput& input) {
            auto& window = context(w);
            auto& queue = jobs(w);
            const auto error = queue.submit(input.point, input.start, input.end, queue.suggestedFile(), {});
            if (error.isEmpty()) {
                window.submitted();
                window.feedback(QCoreApplication::translate("Shell", "Export queued."));
            } else
                window.feedback(error);
        },
        [](const W&, const QVariantMap& point) { return point.value("can_export").toBool(); });
}
} // namespace bacuri::vms::client
