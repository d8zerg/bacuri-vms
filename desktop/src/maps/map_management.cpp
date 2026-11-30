#include "maps/map_management.hpp"

#include <QFileInfo>
#include <QJsonArray>
#include <cmath>
#include <numbers>

namespace bacuri::vms::client
{
namespace
{
void cancel(QPointer<QNetworkReply>& pending)
{
    const auto reply = pending;
    pending.clear();
    if (reply)
        reply->abort();
}
QString errorCode(const QNetworkReply& reply, const QJsonObject& data)
{
    return data.value("code").toString(reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 403
                                           ? QStringLiteral("forbidden")
                                           : QStringLiteral("site_unreachable"));
}
} // namespace
MapManagement::MapManagement(QObject* parent) : QObject(parent)
{
    poll_.setInterval(2000);
    inspect_.setSingleShot(true);
    inspect_.setInterval(550);
    connect(&poll_, &QTimer::timeout, this, &MapManagement::refresh);
    connect(&inspect_, &QTimer::timeout, this, &MapManagement::inspectSource);
}
MapManagement::~MapManagement()
{
    cancel(action_);
    cancel(listing_);
}
void MapManagement::attach(QObject* object, const QString& scope)
{
    if (site_)
        disconnect(site_, nullptr, this, nullptr);
    poll_.stop();
    inspect_.stop();
    cancel(action_);
    cancel(listing_);
    file_.close();
    site_ = qobject_cast<SiteAccess*>(object);
    scope_ = scope;
    source_.clear();
    regions_.clear();
    management_.clear();
    progress_ = -1;
    discardPreview();
    emit managementChanged();
    emit sourceChanged();
    finish();
    if (!site_ || scope_.isEmpty())
        return;
    connect(site_, &SiteAccess::accessChanged, this, [this] {
        if (!site_->ready())
            attach(nullptr, {});
    });
    poll_.start();
    refresh();
}
void MapManagement::refresh()
{
    if (listing_ || !site_)
        return;
    auto* reply = site_->inventoryRequest(scope_, "maps/management", "GET");
    if (!reply) {
        attach(nullptr, {});
        return;
    }
    listing_ = reply;
    connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        if (listing_ != reply)
            return;
        listing_.clear();
        const auto data = QJsonDocument::fromJson(reply->isOpen() ? reply->readAll() : QByteArray{}).object();
        if (reply->error()) {
            if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 403)
                attach(nullptr, {});
            notice_ = errorCode(*reply, data);
            emit changed();
        } else if (management_ != data.toVariantMap()) {
            management_ = data.toVariantMap();
            emit managementChanged();
        }
    });
}
bool MapManagement::begin()
{
    if (busy_ || !site_ || !site_->ready())
        return false;
    busy_ = true;
    if (progress_ != -1) {
        progress_ = -1;
        emit sourceChanged();
    }
    notice_.clear();
    emit changed();
    return true;
}
void MapManagement::finish(const QString& message)
{
    busy_ = false;
    file_.close();
    notice_ = message;
    emit changed();
}
void MapManagement::track(QNetworkReply* reply, Completion done, bool chunk)
{
    if (!reply) {
        finish("forbidden");
        return;
    }
    action_ = reply;
    connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
    connect(reply, &QNetworkReply::finished, this, [this, reply, done = std::move(done), chunk] {
        if (action_ != reply)
            return;
        action_.clear();
        const auto data = QJsonDocument::fromJson(reply->isOpen() ? reply->readAll() : QByteArray{}).object();
        if (reply->error()) {
            const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if (chunk && (status == 0 || status == 409 || status >= 500) && ++retries_ <= 3) {
                inspect_.start();
                return;
            }
            finish(errorCode(*reply, data));
            return;
        }
        done(data);
    });
}
void MapManagement::send(const QString& path, const QByteArray& method, const QJsonObject& body, Completion done)
{
    track(site_->inventoryRequest(scope_, "maps/" + path, method, body), std::move(done));
}
void MapManagement::browse(const QString& url)
{
    if (!begin())
        return;
    const QUrl address(url.trimmed());
    if (!address.isValid() || address.scheme() != "https" || address.host().isEmpty() ||
        !address.userInfo().isEmpty()) {
        finish("invalid_request");
        return;
    }
    startSource({{"kind", "online"}, {"url", address.toString()}});
}
void MapManagement::importFile(const QUrl& path)
{
    if (!begin())
        return;
    file_.setFileName(path.toLocalFile());
    if (!path.isLocalFile() || !QFileInfo(file_).isFile() || !file_.open(QIODevice::ReadOnly) ||
        file_.size() <= 0 || file_.size() > (32LL << 30)) {
        finish("invalid_package");
        return;
    }
    uploadSize_ = file_.size();
    startSource({{"kind", "file"}, {"bytes", uploadSize_}});
}
void MapManagement::startSource(const QJsonObject& body)
{
    source_.clear();
    regions_.clear();
    retries_ = 0;
    progress_ = file_.isOpen() ? 0 : -1;
    emit sourceChanged();
    send("sources", "POST", body, [this](const auto& row) {
        source_ = row.value("id").toString();
        if (!validMediaId(source_)) {
            finish("invalid_request");
            return;
        }
        if (file_.isOpen())
            sendChunk(0);
        else
            inspectSource();
    });
}
void MapManagement::inspectSource()
{
    send("sources/" + source_, "GET", {}, [this](const auto& row) {
        const auto state = row.value("state").toString();
        if (state == "ready") {
            regions_ = row.value("regions").toArray().toVariantList();
            emit sourceChanged();
            finish();
        } else if (state == "uploading" && file_.isOpen())
            sendChunk(row.value("received").toInteger(-1));
        else if (state == "pending")
            inspect_.start();
        else
            finish(row.value("error").toString("invalid_package"));
    });
}
void MapManagement::sendChunk(qint64 offset)
{
    if (file_.size() != uploadSize_ || offset < 0 || offset > uploadSize_ || !file_.seek(offset)) {
        finish("invalid_package");
        return;
    }
    if (offset == uploadSize_) {
        inspect_.start();
        return;
    }
    const auto bytes = file_.read(1048576);
    if (bytes.isEmpty()) {
        finish("invalid_package");
        return;
    }
    const auto next = offset + bytes.size();
    track(
        site_->uploadMapChunk(scope_, source_, offset, bytes),
        [this, next](const auto&) {
            retries_ = 0;
            progress_ = int(100 * next / uploadSize_);
            emit sourceChanged();
            sendChunk(next);
        },
        true);
}
void MapManagement::enqueue(const QString& source, const QString& mode, const QStringList& ids)
{
    send("jobs", "POST", {{"source_id", source}, {"mode", mode}, {"regions", QJsonArray::fromStringList(ids)}},
         [this, source](const auto&) {
             if (source == source_) {
                 source_.clear();
                 regions_.clear();
                 emit sourceChanged();
             }
             finish("queued");
             refresh();
         });
}
void MapManagement::queueRegions(const QString& mode, const QStringList& ids)
{
    if (ids.isEmpty() || !validMediaId(source_) || (mode != "install" && mode != "update") || !begin())
        return;
    enqueue(source_, mode, ids);
}
void MapManagement::controlJob(const QString& id)
{
    for (const auto& value : jobs()) {
        const auto job = value.toMap();
        if (job.value("id") != id || !validMediaId(id))
            continue;
        if (!begin())
            return;
        const auto state = job.value("state").toString();
        if (state == "failed")
            enqueue(job.value("source_id").toString(), job.value("mode").toString(),
                    {job.value("region_id").toString()});
        else
            send("jobs/" + id + "/download", "PUT", {{"paused", state != "paused"}}, [this](const auto&) {
                finish();
                refresh();
            });
        return;
    }
}
void MapManagement::written(const QString& newPlan)
{
    discardPreview();
    finish("saved");
    emit saved(newPlan);
}
void MapManagement::addPlan(const QString& name, const QUrl& path)
{
    if (!begin())
        return;
    QFile image(path.toLocalFile());
    if (name.trimmed().isEmpty() || !path.isLocalFile() || !QFileInfo(image).isFile() ||
        image.size() > (4 << 20) || !image.open(QIODevice::ReadOnly)) {
        finish("invalid_request");
        return;
    }
    const auto data = image.read((4 << 20) + 1);
    if (data.size() > (4 << 20) || !data.startsWith(QByteArray::fromHex("89504e470d0a1a0a"))) {
        finish("invalid_request");
        return;
    }
    send("plans", "POST", {{"name", name.trimmed()}, {"png", QString::fromLatin1(data.toBase64())}},
         [this](const auto& row) { written(row.value("id").toString()); });
}
void MapManagement::place(const QString& plan, const QString& point, double x, double y)
{
    if (!std::isfinite(x) || !std::isfinite(y) || !validMediaId(point) || !begin())
        return;
    send("placement", "PUT",
         {{"plan_id", plan.isEmpty() ? QJsonValue::Null : QJsonValue(plan)},
          {"point_id", point},
          {"x", x},
          {"y", y}},
         [this](const auto&) { written(); });
}
double MapManagement::landmarkBearing(const QPointF& origin, const QPointF& target, const QSizeF& planSize) const
{
    constexpr double rad = std::numbers::pi / 180;
    const double longitude = (target.x() - origin.x()) * rad;
    const double latitude = origin.y() * rad, destination = target.y() * rad;
    const double east = planSize.isEmpty() ? std::sin(longitude) * std::cos(destination)
                                           : (target.x() - origin.x()) * planSize.width();
    const double north = planSize.isEmpty() ? std::cos(latitude) * std::sin(destination) -
                                                  std::sin(latitude) * std::cos(destination) * std::cos(longitude)
                                            : (origin.y() - target.y()) * planSize.height();
    return std::fmod(std::atan2(east, north) / rad + 360, 360);
}
void MapManagement::calibrate(const QVariantMap& parameters)
{
    if (!begin())
        return;
    send("calibration", "PUT", QJsonObject::fromVariantMap(parameters), [this](const auto&) { written(); });
}
void MapManagement::setNeighbor(const QString& point, const QString& direction, const QString& target)
{
    if (!begin())
        return;
    send("neighbor", "PUT",
         {{"point_id", point},
          {"direction", direction},
          {"target_point_id", target.isEmpty() ? QJsonValue::Null : QJsonValue(target)}},
         [this](const auto&) { written(); });
}
void MapManagement::discardPreview()
{
    inspected_ = {};
    preview_.clear();
    emit previewChanged();
}
void MapManagement::inspectPlan(const QString& plan, const QVariantMap& definition)
{
    if (!validMediaId(plan) || !begin())
        return;
    discardPreview();
    const QJsonObject body{{"plan_id", plan},
                           {"definition", definition.isEmpty()
                                              ? QJsonValue::Null
                                              : QJsonValue(QJsonObject::fromVariantMap(definition))}};
    send("georeference/preview", "POST", body, [this, body](const auto& row) {
        if (row.value("token").toString().isEmpty()) {
            finish("invalid_request");
            return;
        }
        inspected_ = body;
        preview_ = row.toVariantMap();
        emit previewChanged();
        finish();
    });
}
void MapManagement::savePlan(const QVariantMap& choices)
{
    if (preview_.isEmpty() || !begin())
        return;
    auto body = inspected_;
    body["token"] = preview_.value("token").toString();
    body["choices"] = QJsonObject::fromVariantMap(choices);
    discardPreview();
    send("georeference", "PUT", body, [this](const auto&) { written(); });
}
} // namespace bacuri::vms::client
