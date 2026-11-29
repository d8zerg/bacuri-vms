#pragma once
#include <QFile>
#include <optional>

namespace bacuri::vms::client
{
struct FragmentBounds {
    QString start, end;
};
std::optional<FragmentBounds> recordedBounds(QFile& tar, const QString& site, const QString& point,
                                             const QString& alert, qint64 start, qint64 end);
} // namespace bacuri::vms::client
