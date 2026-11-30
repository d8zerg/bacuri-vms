#include "maps/map_scene.hpp"
#include <QJsonArray>
#include <QJsonDocument>
#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace bacuri::vms::client
{
namespace
{
void cancel(QPointer<QNetworkReply>& pending)
{
    if (auto* reply = pending.data()) {
        pending.clear();
        reply->abort();
    }
}

bool success(const QNetworkReply& reply, const char* type)
{
    return !reply.error() && reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200 &&
           reply.header(QNetworkRequest::ContentTypeHeader).toString().section(';', 0, 0).trimmed() == type;
}
} // namespace
MapScene::MapScene(QObject* parent) : QObject(parent)
{
    poll_.setInterval(3000);
    connect(&poll_, &QTimer::timeout, this, &MapScene::read);
}
MapScene::~MapScene()
{
    cancel(request_);
    cancel(resource_);
}
void MapScene::clearAsset()
{
    cancel(resource_);
    tiles_.reset();
    assetKey_.clear();
    asset_.clear();
}
void MapScene::invalidate()
{
    cancel(request_);
    clearAsset();
    surfaces_.clear();
    placements_.clear();
    links_.clear();
    placed_.clear();
    supportsNeighbors_ = false;
    current_.clear();
    markers_.clear();
    status_ = "loading";
    emit changed();
    emit linksChanged();
}
void MapScene::attach(QObject* object, const QString& scope)
{
    if (site_)
        disconnect(site_, nullptr, this, nullptr);
    surface_.clear();
    scope_ = scope;
    site_ = qobject_cast<SiteAccess*>(object);
    invalidate();
    poll_.stop();
    if (!site_ || scope_.isEmpty())
        return;
    connect(site_, &SiteAccess::accessChanged, this, [this] {
        if (!site_->ready())
            invalidate();
    });
    connect(site_, &SiteAccess::alertScopeInvalidated, this, [this](const QString& changedScope) {
        if (changedScope == scope_) {
            invalidate();
            read();
        }
    });
    connect(site_, &SiteAccess::pointsChanged, this, [this] {
        for (const auto& value : placements_) {
            if (site_->point(value.toMap().value("point_id").toString()).value("site_id") != scope_) {
                invalidate();
                break;
            }
        }
        read();
    });
    poll_.start();
    read();
}
void MapScene::read()
{
    if (request_ || !site_ || !site_->ready())
        return;
    auto* reply = site_->mapRequest(scope_, {});
    if (!reply) {
        invalidate();
        return;
    }
    request_ = reply;
    connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        if (request_ != reply)
            return;
        request_.clear();
        if (success(*reply, "application/json")) {
            const auto json = QJsonDocument::fromJson(reply->readAll()).object();
            if (json["regions"].isArray() && json["plans"].isArray() && json["placements"].isArray()) {
                applyScene(json);
                return;
            }
        }
        invalidate();
        status_ = "scene_unavailable";
        emit changed();
    });
}
void MapScene::applyScene(const QJsonObject& scene)
{
    QVariantList surfaces;
    for (const auto& kind : {QStringLiteral("region"), QStringLiteral("plan")}) {
        for (const auto& value : scene.value(kind + "s").toArray()) {
            auto row = value.toObject().toVariantMap();
            const auto id = row.value("id").toString();
            if (id.isEmpty() || !validMediaId(kind == "plan" ? id : row.value("revision").toString()))
                continue;
            row["key"] = kind + "/" + id;
            row["plan"] = kind == "plan";
            surfaces.append(row);
        }
    }
    auto placements = scene["placements"].toArray().toVariantList();
    auto links = scene["neighbors"].toArray().toVariantList();
    QSet<QString> placed;
    for (const auto& row : placements)
        placed.insert(row.toMap().value("point_id").toString());
    const bool linksUpdated = links_ != links || placed_ != placed;
    const bool supportsNeighbors = scene["neighbors"].isArray();
    const bool topologyChanged = surfaces_ != surfaces || placements_ != placements || links_ != links ||
                                 supportsNeighbors_ != supportsNeighbors;
    surfaces_ = std::move(surfaces);
    placements_ = std::move(placements);
    links_ = std::move(links);
    placed_ = std::move(placed);
    supportsNeighbors_ = supportsNeighbors;
    if (surface_.isEmpty() && !surfaces_.isEmpty())
        surface_ = surfaces_.first().toMap().value("key").toString();
    updateSurface(topologyChanged);
    if (linksUpdated)
        emit linksChanged();
}

QString MapScene::manualNeighbor(const QString& point, const QString& direction) const
{
    for (const auto& value : links_) {
        const auto link = value.toMap();
        if (link.value("point_id") == point && link.value("direction") == direction)
            return link.value("target_point_id").toString();
    }
    return {};
}

QVariantMap MapScene::neighbors(const QString& point, bool archive) const
{
    if (!site_ || !site_->ready() || !placed_.contains(point) || site_->point(point).value("site_id") != scope_)
        return {};
    const auto allowed = [this, archive](const QString& id) {
        const auto row = site_->point(id);
        return row.value("site_id") == scope_ &&
               (archive || row.value("can_live", row.value("can_preview")).toBool());
    };
    QVariantList origins, geographic;
    for (const auto& value : placements_) {
        const auto placement = value.toMap();
        const auto id = placement.value("point_id").toString();
        if (id != point)
            continue;
        (placement.value("plan_id").isNull() ? geographic : origins).append(placement);
    }
    if (origins.isEmpty())
        origins = std::move(geographic);

    const QStringList directions{"up", "right", "down", "left"};
    QVariantMap result;
    for (const auto& direction : directions) {
        const auto target = manualNeighbor(point, direction);
        if (!target.isEmpty() && placed_.contains(target) && allowed(target))
            result[direction] = target;
    }

    constexpr double rad = std::numbers::pi / 180;
    QVariantMap automatic;
    QMap<QString, double> scores;
    for (const auto& value : origins) {
        const auto origin = value.toMap();
        const auto plan = origin.value("plan_id").toString();
        auto sector = origin.value("view").toMap();
        if (archive || sector.value("state") == "stale" || !sector.contains("bearing")) {
            const auto reference = origin.value("reference_view").toMap();
            if (!reference.isEmpty() || sector.value("state") != "fixed")
                sector = reference;
        }
        if (!sector.contains("bearing"))
            continue;
        double width = 1, height = 1;
        if (!plan.isEmpty()) {
            for (const auto& entry : surfaces_) {
                const auto surface = entry.toMap();
                if (surface.value("key") == "plan/" + plan) {
                    width = surface.value("width").toDouble();
                    height = surface.value("height").toDouble();
                    break;
                }
            }
            if (width <= 0 || height <= 0)
                continue;
        }
        const double x = origin.value("x").toDouble(), y = origin.value("y").toDouble();
        const double forward = std::clamp(sector.value("hfov", 90).toDouble() / 2, 25., 65.);
        for (const auto& candidate : placements_) {
            const auto target = candidate.toMap();
            const auto id = target.value("point_id").toString();
            if (id == point || target.value("plan_id").toString() != plan || !allowed(id))
                continue;
            double east = target.value("x").toDouble() - x;
            double north = target.value("y").toDouble() - y;
            if (plan.isEmpty()) {
                east = std::remainder(east, 360.) * std::cos((y + north / 2) * rad);
            } else {
                east *= width;
                north *= -height;
            }
            const double distance = std::hypot(east, north);
            if (distance < 1e-8)
                continue;
            const double angle =
                std::remainder(std::atan2(east, north) / rad - sector.value("bearing").toDouble(), 360.);
            const double absolute = std::abs(angle);
            const int index = absolute <= forward ? 0 : absolute >= 135 ? 2 : angle > 0 ? 1 : 3;
            const auto& direction = directions[index];
            if (result.contains(direction))
                continue;
            const double deviation = std::abs(std::remainder(angle - 90 * index, 360.));
            const double score = distance * (1 + deviation / 90) / std::hypot(width, height);
            if (!scores.contains(direction) || score < scores.value(direction) ||
                (score == scores.value(direction) && id < automatic.value(direction).toString())) {
                scores[direction] = score;
                automatic[direction] = id;
            }
        }
    }
    result.insert(automatic);
    return result;
}
void MapScene::select(const QString& surface)
{
    if (surface == surface_)
        return;
    surface_ = surface;
    updateSurface(true);
}
void MapScene::retry()
{
    clearAsset();
    read();
}
void MapScene::updateSurface(bool selectionChanged)
{
    QVariantMap previousSurface = std::exchange(current_, {});
    QVariantList previousMarkers = std::exchange(markers_, {});
    const auto previousStatus = status_;
    for (const auto& value : surfaces_)
        if (value.toMap().value("key") == surface_) {
            current_ = value.toMap();
            break;
        }
    const bool plan = surface_.startsWith("plan/");
    if (current_.isEmpty()) {
        clearAsset();
        status_ = plan ? "plan_unavailable" : "no_region";
    } else {
        const auto id = current_.value("id").toString();
        const auto bounds = current_.value("bounds").toList();
        for (const auto& value : placements_) {
            auto marker = value.toMap();
            if ((plan && marker.value("plan_id") != id) || (!plan && !marker.value("plan_id").isNull()))
                continue;
            const auto point = site_->point(marker.value("point_id").toString());
            if (point.value("site_id") != scope_)
                continue;
            const auto x = marker.value("x").toDouble(), y = marker.value("y").toDouble();
            if (!plan && (bounds.size() != 4 || x < bounds[0].toDouble() || x > bounds[2].toDouble() ||
                          y < bounds[1].toDouble() || y > bounds[3].toDouble()))
                continue;
            marker["name"] = point.value("name");
            markers_.append(marker);
        }
        const auto key = plan ? id : current_.value("revision").toString();
        if (loadAssets_ && assetKey_ != surface_ + "/" + key)
            loadAsset(key, plan);
    }
    if (selectionChanged || current_ != previousSurface || markers_ != previousMarkers ||
        status_ != previousStatus)
        emit changed();
}
void MapScene::loadAsset(const QString& key, bool plan)
{
    clearAsset();
    assetKey_ = surface_ + "/" + key;
    status_ = plan ? "plan_unavailable" : "region_unavailable";
    auto* reply = site_->mapRequest(scope_, plan ? "plans/" + key : key + "/style");
    if (!reply)
        return;
    resource_ = reply;
    status_ = "loading";
    connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
    connect(reply, &QNetworkReply::finished, this, [this, reply, key, plan] {
        if (resource_ != reply)
            return;
        resource_.clear();
        status_ = plan ? "plan_unavailable" : "region_unavailable";
        const auto bytes = reply->isOpen() ? reply->readAll() : QByteArray{};
        if (plan && success(*reply, "image/png") && bytes.startsWith(QByteArray::fromHex("89504e470d0a1a0a"))) {
            asset_ = "data:image/png;base64," + QString::fromLatin1(bytes.toBase64());
        } else if (!plan && success(*reply, "application/json")) {
            const auto style = QJsonDocument::fromJson(bytes).object();
            const auto source = style["sources"].toObject()["region"].toObject();
            const auto urls = source["tiles"].toArray();
            const auto prefix = "/api/v1/sites/" + scope_ + "/maps/" + key + "/tiles/";
            if (style["version"].toInt() == 8 && source["type"] == "raster" && urls.size() == 1 &&
                QUrl(urls.first().toString()).path() == prefix + "{z}/{x}/{y}.png") {
                tiles_.reset(site_->mapTiles(scope_, key, this));
                if (tiles_) {
                    QJsonObject raster{{"type", "raster"},
                                       {"tiles", QJsonArray{tiles_->base() + prefix + "{z}/{x}/{y}.png"}}};
                    for (const auto* field : {"tileSize", "bounds", "minzoom", "maxzoom"})
                        raster[field] = source.value(field);
                    const QJsonObject layer{{"id", "region"}, {"type", "raster"}, {"source", "region"}};
                    const QJsonObject local{{"version", 8},
                                            {"sources", QJsonObject{{"region", raster}}},
                                            {"layers", QJsonArray{layer}}};
                    asset_ = QString::fromUtf8(QJsonDocument(local).toJson(QJsonDocument::Compact));
                }
            }
        }
        if (!asset_.isEmpty())
            status_ = "ready";
        emit changed();
    });
}
} // namespace bacuri::vms::client
