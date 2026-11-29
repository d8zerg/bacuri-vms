#pragma once

#include <QJsonObject>
#include <QUrl>

namespace bacuri::vms::client
{
const QJsonObject& public_site_messages();

// Build a public help link from the configured site and the display preferences of the workstation.
QUrl help_url(const QUrl& site, QStringView language, QStringView theme, QStringView article,
              QStringView cause = {});
bool open_help(const QUrl& site, QStringView language, QStringView theme, QStringView article,
               QStringView cause = {});
} // namespace bacuri::vms::client
