#include "export/fragment_manifest.hpp"
#include <archive.h>
#include <archive_entry.h>
#include <QDateTime>
#include <QTimeZone>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <memory>

namespace bacuri::vms::client
{
namespace
{
QString utc(qint64 us)
{
    const auto seconds = us / 1000000 - (us % 1000000 < 0 ? 1 : 0);
    return QDateTime::fromSecsSinceEpoch(seconds, QTimeZone::utc()).toString("yyyy-MM-dd'T'HH:mm:ss.") +
           QString("%1Z").arg(us - seconds * 1000000, 6, 10, QChar('0'));
}
} // namespace

std::optional<FragmentBounds> recordedBounds(QFile& tar, const QString& site, const QString& point,
                                             const QString& alert, qint64 start, qint64 end)
{
    std::unique_ptr<struct archive, decltype(&archive_read_free)> reader(archive_read_new(), archive_read_free);
    if (tar.size() < 1024 || !tar.seek(tar.size() - 1024) || tar.read(1024) != QByteArray(1024, '\0'))
        return {};
    if (!reader || !tar.seek(0) || archive_read_support_format_tar(reader.get()) != ARCHIVE_OK ||
        archive_read_open_fd(reader.get(), tar.handle(), 65536) != ARCHIVE_OK)
        return {};
    QHash<QString, qint64> members;
    QJsonObject manifest;
    archive_entry* entry{};
    int status{};
    while ((status = archive_read_next_header(reader.get(), &entry)) == ARCHIVE_OK) {
        const QString name = QString::fromUtf8(archive_entry_pathname(entry));
        const auto size = archive_entry_size(entry);
        const auto offset = archive_read_header_position(reader.get());
        if (offset < 0 || size > tar.size() - offset - 512 - 1024)
            return {};
        if (archive_entry_filetype(entry) != AE_IFREG || size <= 0 || name.contains('/') ||
            members.contains(name) || members.size() >= 258)
            return {};
        members.insert(name, size);
        if (name == "manifest.json") {
            if (size > 4 * 1024 * 1024)
                return {};
            QByteArray bytes(size, Qt::Uninitialized);
            if (archive_read_data(reader.get(), bytes.data(), size_t(size)) != size)
                return {};
            manifest = QJsonDocument::fromJson(bytes).object();
        }
    }
    if (status != ARCHIVE_EOF || !members.remove("manifest.sig") || !members.remove("manifest.json") ||
        manifest.value("format") != "bacuri.vms.export.v1" || manifest.value("site_id") != site ||
        manifest.value("point_id") != point || manifest.value("alert_id").toString() != alert ||
        manifest.value("begin_utc_us").toInteger() != start || manifest.value("end_utc_us").toInteger() != end)
        return {};

    FragmentBounds bounds;
    auto cursor = start;
    for (const auto& value : manifest.value("periods").toArray()) {
        const auto period = value.toObject();
        const auto begin = period.value("begin_utc_us").toInteger(),
                   until = period.value("end_utc_us").toInteger();
        if (begin != cursor || until <= begin || until > end)
            return {};
        cursor = until;
        if (period.value("state") == "gap")
            continue;
        const auto file = period.value("file").toString();
        if (period.value("state") != "recorded" || !members.contains(file) ||
            members.take(file) != period.value("size_bytes").toInteger())
            return {};
        if (bounds.start.isEmpty())
            bounds.start = utc(begin);
        bounds.end = utc(until);
    }
    if (cursor != end || bounds.start.isEmpty() || !members.isEmpty())
        return {};
    return bounds;
}
} // namespace bacuri::vms::client
