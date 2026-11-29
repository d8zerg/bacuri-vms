#include "archive/archive_commands.hpp"
#include <QCoreApplication>

namespace bacuri::vms::client
{
namespace
{
QString message(const char* source)
{
    return QCoreApplication::translate("Shell", source);
}
} // namespace
ArchiveCommands::ArchiveCommands(WindowContext& context) : context_(context)
{
    connect(&query_, &ArchiveQuery::complete, this, [this](const QVariantList& rows) {
        setTime(at_);
        emit loaded(point_, at_, ArchiveQuery::playable(rows));
    });
    connect(&query_, &ArchiveQuery::failed, this,
            [this](const QString& error) { context_.actionError(error, "archive-playback", {}); });
}
void ArchiveCommands::open(const CommandInput& input, bool showIntervals)
{
    const auto id = input.point;
    const auto from = context_.parseTime(input.start, id);
    if (!from.isValid())
        return;
    const auto point = context_.site().point(id);
    cancel();
    const auto at = from.toUTC().toString(Qt::ISODateWithMs);
    const auto until = input.end.isEmpty() ? from.addSecs(60) : context_.parseTime(input.end, id);
    if (!until.isValid() || until <= from || from.msecsTo(until) > 3600000) {
        context_.feedback(message("Select an interval of up to one hour."));
        return;
    }
    revision_ = point.value("access_revision");
    point_ = id;
    at_ = at;
    auto data = point;
    data["at"] = at;
    data["seek"] = input.argument;
    data["end"] = until.toUTC().toString(Qt::ISODateWithMs);
    if (showIntervals)
        context_.tool("intervals", data);
    query_.start(context_.site(), id, from, until);
}
ArchiveCommands::~ArchiveCommands()
{
    cancel();
}
void ArchiveCommands::setTime(const QString& time)
{
    if (time_ != time) {
        time_ = time;
        emit timeChanged();
    }
}
void ArchiveCommands::verifyAccess()
{
    if (!point_.isEmpty() && (context_.site().point(point_).isEmpty() ||
                              context_.site().point(point_).value("access_revision") != revision_)) {
        clear();
        context_.tool("dismiss", {});
    }
}
void ArchiveCommands::clear()
{
    point_.clear();
    cancel();
    setTime({});
}
void ArchiveCommands::cancel()
{
    query_.cancel();
}
} // namespace bacuri::vms::client
