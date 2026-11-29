#pragma once
#include <QDateTime>
#include <algorithm>
#include <optional>

namespace bacuri::vms::client
{
// Archive intervals use UTC microseconds. Preserve sub-millisecond bounds when comparing parts.
inline std::optional<qint64> micros(const QString& stamp)
{
    if (!stamp.endsWith('Z'))
        return {};
    const auto base = QDateTime::fromString(stamp.left(19) + "Z", Qt::ISODate);
    if (!base.isValid())
        return {};
    const auto fraction = stamp.mid(19, stamp.size() - 20);
    if (fraction.isEmpty())
        return base.toSecsSinceEpoch() * 1000000;
    bool ok{};
    const auto digits = fraction.mid(1);
    const int us = digits.leftJustified(6, '0').toInt(&ok);
    if (!ok || !fraction.startsWith('.') || digits.isEmpty() || digits.size() > 6 ||
        !std::all_of(digits.begin(), digits.end(), [](QChar c) { return c >= '0' && c <= '9'; }))
        return {};
    return base.toSecsSinceEpoch() * 1000000 + us;
}
} // namespace bacuri::vms::client
