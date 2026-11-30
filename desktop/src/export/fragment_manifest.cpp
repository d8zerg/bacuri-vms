#include "export/fragment_manifest.hpp"
#include "site/utc_time.hpp"
#include <archive.h>
#include <archive_entry.h>
#include <QDateTime>
#include <QTimeZone>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <limits>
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

bool casePackageMatches(QFile& tar, const QString& site, const QString& id, const QJsonObject& release,
                        const QJsonArray& materials)
{
    std::unique_ptr<struct archive, decltype(&archive_read_free)> reader(archive_read_new(), archive_read_free);
    if (!reader || tar.size() < 1024 || !tar.seek(tar.size() - 1024) || tar.read(1024) != QByteArray(1024, '\0') ||
        !tar.seek(0) || archive_read_support_format_tar(reader.get()) != ARCHIVE_OK ||
        archive_read_open_fd(reader.get(), tar.handle(), 65536) != ARCHIVE_OK)
        return false;
    static const QRegularExpression namePattern(
        R"(\Amaterial-([1-9][0-9]?)(?:/(manifest\.json|manifest\.sig|clip-[1-9][0-9]*\.mp4|audio-[1-9][0-9]*\.wav))?\z)");
    QSet<QString> names;
    QJsonObject manifest;
    archive_entry* entry{};
    int status{};
    while ((status = archive_read_next_header(reader.get(), &entry)) == ARCHIVE_OK) {
        auto name = QString::fromUtf8(archive_entry_pathname(entry));
        const auto size = archive_entry_size(entry);
        const bool directory = archive_entry_filetype(entry) == AE_IFDIR;
        if (directory && name.endsWith('/'))
            name.chop(1);
        if (names.size() >= 32768 || names.contains(name) || archive_entry_hardlink(entry) ||
            archive_entry_symlink(entry) || archive_entry_sparse_count(entry) ||
            (directory ? size != 0 : archive_entry_filetype(entry) != AE_IFREG || size <= 0))
            return false;
        if (name == "manifest.json" || name == "manifest.sig") {
            if (directory || size > 4 * 1024 * 1024)
                return false;
            if (name == "manifest.json") {
                QByteArray bytes(size, Qt::Uninitialized);
                if (archive_read_data(reader.get(), bytes.data(), size_t(size)) != size)
                    return false;
                manifest = QJsonDocument::fromJson(bytes).object();
            }
        } else {
            const auto match = namePattern.match(name);
            if (!match.hasMatch() || match.captured(1).toInt() > materials.size() ||
                directory != match.captured(2).isEmpty())
                return false;
        }
        names.insert(name);
    }
    const auto saved = manifest.value("case").toObject();
    const auto parts = manifest.value("parts").toArray();
    if (status != ARCHIVE_EOF || !names.contains("manifest.sig") ||
        manifest.value("format") != "bacuri.vms.case.v1" || manifest.value("site_id") != site ||
        saved.value("id") != id || saved.value("revision") != release.value("revision") ||
        manifest.value("mode") != release.value("mode") || manifest.value("reason") != release.value("reason") ||
        parts.size() != materials.size())
        return false;
    for (qsizetype i = 0; i < parts.size(); ++i) {
        const auto part = parts.at(i).toObject(), expected = materials.at(i).toObject();
        const auto directory = "material-" + QString::number(i + 1);
        constexpr auto missing = std::numeric_limits<qint64>::min();
        if (part.value("directory") != directory || part.value("point_id") != expected.value("point_id") ||
            part.value("begin_utc_us").toInteger(missing) !=
                micros(expected.value("start").toString()).value_or(0) ||
            part.value("end_utc_us").toInteger(missing) != micros(expected.value("end").toString()).value_or(0) ||
            !names.contains(directory + "/manifest.json") || !names.contains(directory + "/manifest.sig"))
            return false;
    }
    return true;
}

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
