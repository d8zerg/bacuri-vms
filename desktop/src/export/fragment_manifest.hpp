#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <QFile>
#include <optional>

namespace bacuri::vms::client
{
inline constexpr qint64 fragmentTarLimit = (256 + 4 + 1) * 1024 * 1024;
inline constexpr qint64 caseTarLimit = (256 + 4 + 20) * 1024 * 1024;
bool casePackageMatches(QFile& tar, const QString& site, const QString& id, const QJsonObject& release,
                        const QJsonArray& materials);
struct FragmentBounds {
    QString start, end;
};
std::optional<FragmentBounds> recordedBounds(QFile& tar, const QString& site, const QString& point,
                                             const QString& alert, qint64 start, qint64 end);
} // namespace bacuri::vms::client
