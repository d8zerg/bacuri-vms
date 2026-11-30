#include "administration/site_administration.hpp"

#include <QDateTime>
#include <QJsonArray>
#include <QUuid>

namespace bacuri::vms::client
{
namespace
{
const QMap<QString, QStringList> sections{
    {"alert-policies", {"points"}},
    {"users", {"users"}},
    {"groups", {"points", "resource-groups"}},
    {"grants", {"points", "users", "resource-groups", "grants"}},
    {"identity", {"users", "identity/provider"}},
    {"privacy", {"points", "privacy-policies"}},
    {"audit", {"points", "users", "resource-groups", "audit/search"}},
    {"storage", {"points", "storage/volumes"}},
    {"batch", {"points", "resource-groups", "cameras", "camera-templates", "camera-batches"}},
    {"recording", {"points", "resource-groups", "recording-policies", "storage/volumes"}},
    {"node", {"settings", "probe"}}};
QByteArray tag(const QString& revision)
{
    return '"' + revision.toLatin1() + '"';
}
} // namespace
void SiteAdministration::open(QObject* source, const QString& site, const QString& section, const QString& node)
{
    reply_.cancel();
    if (workspace_)
        disconnect(workspace_, nullptr, this, nullptr);
    workspace_ = qobject_cast<SiteAccess*>(source);
    site_ = site;
    section_ = section;
    operations_.clear();
    drafts_.clear();
    itemErrors_.clear();
    batchId_ = section == "batch" ? newId() : QString{};
    nodePath_ = validMediaId(node) ? "nodes/" + node + "/acceleration" : QString{};
    data_.clear();
    if (workspace_) {
        connect(workspace_, &SiteAccess::accessChanged, this, [this] {
            if (!workspace_->adminSites().contains(site_))
                open(nullptr, {}, {}, {});
        });
        connect(workspace_, &QObject::destroyed, this, [this] { open(nullptr, {}, {}, {}); });
    }
    reload();
}
void SiteAdministration::fail(const QString& code)
{
    cause_ = code;
    emit changed();
}
void SiteAdministration::request(const QString& path, const QByteArray& method, const QJsonObject& body,
                                 const QByteArray& condition, std::function<void(const QJsonDocument&)> done,
                                 std::function<void(const QString&)> rejected)
{
    auto* reply = workspace_ ? workspace_->inventoryRequest(site_, path, method, body, condition) : nullptr;
    if (!reply)
        return fail("forbidden");
    cause_.clear();
    reply_.track(reply, this,
                 [this, done = std::move(done), rejected = std::move(rejected), method](QNetworkReply* completed) {
                     const int status = completed->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                     const auto bytes = completed->read(4 * 1024 * 1024 + 1);
                     if (bytes.size() > 4 * 1024 * 1024)
                         return fail("invalid_request");
                     const auto doc = QJsonDocument::fromJson(bytes);
                     if (completed->error() || status < 200 || status >= 300) {
                         if (method == "GET" && section_ == "node" && staged_.contains("settings") &&
                             status == 503) {
                             readNext();
                             return fail(doc.object().value("code").toString("media_service_unavailable"));
                         }
                         if (status == 401 || status == 403) {
                             loaded_ = false;
                             data_.clear();
                             drafts_.clear();
                             operations_.clear();
                         } else if (rejected && status >= 400) {
                             rejected(doc.object().value("code").toString("invalid_request"));
                             emit changed();
                             return;
                         }
                         if (status == 409 || status == 412 || (!status && method != "GET"))
                             loaded_ = false;
                         return fail(doc.object().value("code").toString(status == 412 ? "revision_conflict"
                                                                                       : "site_unreachable"));
                     }
                     if (doc.isNull() && status != 204)
                         return fail("invalid_request");
                     done(doc);
                     emit changed();
                 });
    emit changed();
}
void SiteAdministration::reload()
{
    if (busy())
        return;
    loaded_ = false;
    cause_.clear();
    staged_.clear();
    revision_.clear();
    nodeSelection_.clear();
    operations_.clear();
    reads_ = sections.value(section_);
    if (section_ == "batch")
        reads_.append("camera-batches/" + batchId_);
    if (section_ == "node" && nodePath_.isEmpty())
        return fail("media_service_unavailable");
    if (reads_.isEmpty() || site_.isEmpty())
        return fail("forbidden");
    readNext();
}
void SiteAdministration::readNext()
{
    if (reads_.isEmpty()) {
        data_ = std::move(staged_);
        loaded_ = true;
        emit loaded();
        emit changed();
        return;
    }
    const QString key = reads_.takeFirst();
    const QString path = section_ != "node" ? key : key == "probe" ? nodePath_ + "/probe" : nodePath_;
    request(path, key == "audit/search" ? "POST" : "GET", {}, {}, [this, key](const auto& doc) {
        const auto row = doc.object();
        if (key.startsWith("camera-batches/") && doc.isArray()) {
            staged_["receipts"] = reconcileBatch(doc.array());
        } else if ((key == "points" || key == "cameras" || key == "camera-batches" || key == "camera-templates") &&
                   doc.isArray())
            staged_[key] = doc.array().toVariantList();
        else if (section_ == "node" || key == "storage/volumes" || key == "recording-policies") {
            if (row.isEmpty())
                return fail("invalid_request");
            staged_[key] = row.toVariantMap();
        } else {
            const auto revision = row.value("revision").toString();
            if (revision.isEmpty() || !row.contains("data"))
                return fail("invalid_request");
            if (!revision_.isEmpty() && revision_ != revision)
                return fail("revision_conflict");
            revision_ = revision;
            staged_[key] = row.value("data").toVariant();
        }
        readNext();
    });
}
void SiteAdministration::save(const QString& op, const QString& id, const QVariantMap& fields)
{
    if (!editable())
        return;
    if (!id.isEmpty() && !validMediaId(id))
        return fail("invalid_request");
    QString path;
    QByteArray method = "PUT", condition = tag(revision_);
    auto body = QJsonObject::fromVariantMap(fields);
    if (section_ == "users" && op == "user") {
        path = "users";
        method = id.isEmpty() ? "POST" : "PATCH";
        if (!id.isEmpty())
            path += "/" + id;
    } else if (section_ == "alert-policies" && op == "alert-policy" && !id.isEmpty()) {
        path = "alert-policies/" + id;
        condition.clear();
    } else if (section_ == "groups" && op == "group") {
        path = "resource-groups";
        if (id.isEmpty())
            method = "POST";
        else
            path += "/" + id;
    } else if (section_ == "grants" && op == "grant") {
        path = "grants/" + (id.isEmpty() ? QUuid::createUuid().toString(QUuid::WithoutBraces) : id);
        if (!id.isEmpty())
            method = "DELETE";
    } else if (section_ == "identity" && op == "provider")
        path = "identity/provider";
    else if (section_ == "identity" && (op == "bind" || op == "unbind") && !id.isEmpty()) {
        path = "users/" + id + "/external-identity";
        if (op == "unbind")
            method = "DELETE";
    } else if (section_ == "privacy" && op == "privacy" && !id.isEmpty())
        path = "privacy-policies/" + id;
    else if (section_ == "storage" && op == "storage") {
        path = "storage/volumes";
        condition.clear();
        body["revision"] = data_.value(path).toMap().value("revision").toString();
    } else if (section_ == "batch" && op == "template" && !id.isEmpty()) {
        path = "camera-templates/" + id;
        condition.clear();
    } else if (section_ == "recording" && !id.isEmpty() && (op == "policy" || op == "removePolicy")) {
        path = "recording-policies/" + id;
        condition.clear();
        if (op == "removePolicy") {
            condition = tag(fields.value("revision").toString());
            method = "DELETE";
        }
    } else if (section_ == "node" && op == "node") {
        if (fields.value("mode") != "cpu_only" &&
            (fields != nodeSelection_ || !data_.value("preview").toMap().value("applicable").toBool()))
            return fail("acceleration_probe_required");
        path = nodePath_;
        condition = tag(data_.value("settings").toMap().value("revision").toString());
    } else
        return fail("invalid_request");
    request(path, method, body, condition, [this, op](const auto& doc) {
        emit saved(
            op, doc.object().value("id").toString(doc.object().value("data").toObject().value("id").toString()));
        reload();
    });
}
double SiteAdministration::projectedDays(int days, int reserve) const
{
    const auto volume = data_.value("storage/volumes").toMap().value("volume").toMap();
    const double rate = volume.value("write_bytes_per_second").toDouble();
    if (rate <= 0 || days < 1 || days > 36500 || reserve < 1 || reserve > 90)
        return -1;
    const auto capacity = volume.value("capacity_bytes").toLongLong();
    return std::min(static_cast<double>(days), capacity * (1.0 - reserve / 100.0) / (rate * 86400.0));
}
QVariantList SiteAdministration::retentionImpact(int days) const
{
    QVariantList result;
    if (days < 1 || days > 36500)
        return result;
    const auto storage = data_.value("storage/volumes").toMap();
    const auto observed = storage.value("observed_at_us", QDateTime::currentMSecsSinceEpoch() * 1000).toLongLong();
    const auto cutoff = observed - days * 86400000000LL;
    for (const auto& point : storage.value("points").toList()) {
        const auto row = point.toMap();
        const auto first = row.value("oldest_us").toLongLong();
        const auto last = std::min(cutoff, row.value("newest_us").toLongLong());
        if (first < last)
            result.append(QVariantMap{{"point", row.value("point")},
                                      {"start", QDateTime::fromMSecsSinceEpoch(first / 1000, QTimeZone::UTC)},
                                      {"end", QDateTime::fromMSecsSinceEpoch(last / 1000, QTimeZone::UTC)}});
    }
    return result;
}
void SiteAdministration::searchAudit(const QString& actor, const QString& from, const QString& until)
{
    if (!editable() || section_ != "audit")
        return;
    const auto start = QDateTime::fromString(from, Qt::ISODate), end = QDateTime::fromString(until, Qt::ISODate);
    if ((!from.isEmpty() && !start.isValid()) || (!until.isEmpty() && !end.isValid()) ||
        (start.isValid() && end.isValid() && start >= end))
        return fail("invalid_request");
    QJsonObject body;
    if (!actor.isEmpty())
        body["actor"] = actor;
    if (start.isValid())
        body["start"] = start.toUTC().toString(Qt::ISODateWithMs);
    if (end.isValid())
        body["end"] = end.toUTC().toString(Qt::ISODateWithMs);
    request("audit/search", "POST", body, {}, [this](const auto& doc) {
        data_["audit/search"] = doc.object().value("data").toArray().toVariantList();
    });
}
void SiteAdministration::probe(const QString& action)
{
    if (!editable() || section_ != "node")
        return;
    auto path = nodePath_ + "/probe";
    QByteArray method = "GET";
    QJsonObject body;
    if (action == "cancel") {
        const auto id = data_.value("probe").toMap().value("job").toMap().value("id").toString();
        if (!validMediaId(id))
            return fail("invalid_request");
        path += "/" + id;
        method = "DELETE";
    } else if (action == "prepare_gpu" || action == "administrator") {
        method = "POST";
        body["reason"] = action;
    } else if (action != "read")
        return fail("invalid_request");
    request(path, method, body, {}, [this](const auto& doc) {
        data_["probe"] = doc.object().toVariantMap();
        nodeSelection_.clear();
        data_.remove("preview");
    });
}
void SiteAdministration::previewNode(const QVariantMap& fields)
{
    if (!editable() || section_ != "node")
        return;
    nodeSelection_.clear();
    data_.remove("preview");
    request(nodePath_ + "/preview", "POST", QJsonObject::fromVariantMap(fields), {},
            [this, fields](const auto& doc) {
                nodeSelection_ = fields;
                data_["preview"] = doc.object().toVariantMap();
            });
}
} // namespace bacuri::vms::client
