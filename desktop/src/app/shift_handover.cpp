#include "app/shift_handover.hpp"
#include <QDateTime>
#include <QJsonDocument>
#include <QSettings>
#include <QUuid>

namespace bacuri::vms::client
{
namespace
{
QString uuid()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}
QString localStation()
{
    QSettings settings;
    auto id = settings.value("station/id").toString();
    if (!validMediaId(id)) {
        id = uuid();
        settings.setValue("station/id", id);
        settings.sync();
    }
    return id;
}
QString startKey(Workspace* workspace, const QString& site)
{
    return "profiles/" + workspace->profileForSite(site) + "/shift-start";
}
} // namespace
QString ShiftHandover::shiftStart(Workspace* workspace, const QString& site)
{
    QSettings settings;
    const auto key = startKey(workspace, site);
    auto since = settings.value(key).toString();
    if (since.isEmpty()) {
        since = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
        settings.setValue(key, since);
    }
    return since;
}
QVariantMap ShiftHandover::record() const
{
    if (!workspace_ || !workspace_->ready() || !workspace_->alertSites().contains(site_))
        return {};
    if (!workspace_->supportsCapability(site_, "shift_handover")) {
        QVariantList items;
        for (const auto& item : workspace_->alertFeed(site_)) {
            const auto row = item.toMap();
            if (row.value("work_state") != "closed")
                items.append(QVariantMap{{"kind", "open"},
                                         {"count", 1},
                                         {"object", row.value("id")},
                                         {"point_id", row.value("point_id")}});
        }
        for (const auto& item : workspace_->points()->forSite(site_)) {
            const auto row = workspace_->point(item.toMap().value("value").toString());
            if (row.value("connection") == "offline")
                items.append(
                    QVariantMap{{"kind", "offline"}, {"count", 1}, {"object", ""}, {"point_id", row.value("id")}});
        }
        return {{"local", true}, {"items", items}};
    }
    auto filtered = record_;
    auto rows = filtered.value("items").toList();
    rows.removeIf([&](const QVariant& row) {
        return workspace_->point(row.toMap().value("point_id").toString()).value("site_id").toString() != site_;
    });
    filtered["items"] = rows;
    return filtered;
}
QString ShiftHandover::accessRevision() const
{
    const auto rows = workspace_->points()->forSite(site_);
    return rows.isEmpty() ? QString{}
                          : workspace_->point(rows.first().toMap().value("value").toString())
                                .value("access_revision")
                                .toString();
}
void ShiftHandover::refreshAccess()
{
    if (!workspace_ || !workspace_->ready() || site_.isEmpty())
        return;
    if (!workspace_->supportsCapability(site_, "shift_handover")) {
        emit changed();
        return;
    }
    if (busy() || record_.isEmpty() || revision_ == accessRevision())
        return;
    const auto id = record_.value("id").toString();
    record_["items"] = QVariantList{};
    if (id.isEmpty())
        draft();
    else
        request("GET", "/" + id, {});
}
void ShiftHandover::clear()
{
    if (auto previous = std::exchange(reply_, {}))
        previous->abort();
    remaining_.clear();
    record_.clear();
    site_.clear();
    station_.clear();
    requestId_.clear();
    error_.clear();
    emit changed();
}
void ShiftHandover::request(const QByteArray& method, const QString& suffix, const QJsonObject& body,
                            std::function<void()> complete)
{
    if (!workspace_ || busy() || !workspace_->alertSites().contains(site_))
        return;
    const auto profile = workspace_->profileForSite(site_);
    const auto revision = accessRevision();
    auto* reply =
        workspace_->alertRequest(site_, "workstations/" + station_ + "/handover" + suffix, method, body, {});
    if (!reply)
        return;
    reply_ = reply;
    error_.clear();
    emit changed();
    connect(
        reply, &QNetworkReply::finished, this, [this, reply, profile, revision, complete = std::move(complete)] {
            reply->deleteLater();
            if (reply_ != reply)
                return;
            reply_.clear();
            if (!workspace_->ready() || workspace_->profileForSite(site_) != profile) {
                clear();
                return;
            }
            const auto result = QJsonDocument::fromJson(reply->readAll());
            if (reply->error() == QNetworkReply::NoError && result.isObject()) {
                record_ = result.object().toVariantMap();
                revision_ = revision;
            } else {
                error_ =
                    workspace_->describeError(result.object().value("code").toString("dependency_unavailable"));
                if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 403 ||
                    reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 404)
                    record_.clear();
            }
            emit changed();
            if (complete)
                complete();
            if (error_.isEmpty())
                refreshAccess();
        });
}
void ShiftHandover::check()
{
    clear();
    for (const auto& site : workspace_->alertSites())
        if (workspace_->supportsCapability(site, "shift_handover"))
            remaining_.append(site);
    nextSite();
}
void ShiftHandover::nextSite()
{
    if (remaining_.isEmpty())
        return;
    site_ = remaining_.takeFirst();
    station_ = localStation();
    request("GET", {}, {}, [this] {
        if (error_.isEmpty() && record_.contains("id") && record_.value("accepted_at").toString().isEmpty() &&
            !record_.value("mine").toBool())
            emit incoming();
        else
            nextSite();
    });
}
void ShiftHandover::open(const QString& site, const QString& station, const QString& id)
{
    clear();
    if (!workspace_->alertSites().contains(site) ||
        (!id.isEmpty() && (!validMediaId(id) || !validMediaId(station))))
        return;
    site_ = site;
    if (!workspace_->supportsCapability(site, "shift_handover")) {
        workspace_->watchAlerts(site);
        emit changed();
        return;
    }
    station_ = id.isEmpty() ? localStation() : station;
    request("GET", id.isEmpty() ? QString{} : "/" + id, {}, [this, id] {
        if (error_.isEmpty() && id.isEmpty() && !record_.contains("id"))
            draft();
    });
}
void ShiftHandover::draft()
{
    station_ = localStation();
    requestId_ = uuid();
    request("POST", "/preview", {{"since", shiftStart(workspace_, site_)}});
}
void ShiftHandover::submit(const QString& note)
{
    if (requestId_.isEmpty() || record_.contains("id"))
        return;
    request("POST", {}, {{"id", requestId_}, {"since", shiftStart(workspace_, site_)}, {"note", note}}, [this] {
        if (error_.isEmpty())
            QSettings().remove(startKey(workspace_, site_));
    });
}
void ShiftHandover::accept()
{
    const auto id = record_.value("id").toString();
    if (!validMediaId(id) || record_.value("mine").toBool() || !record_.value("accepted_at").toString().isEmpty())
        return;
    request("PUT", "/" + id, {}, [this] {
        if (error_.isEmpty())
            QSettings().setValue(startKey(workspace_, site_), record_.value("accepted_at"));
    });
}
} // namespace bacuri::vms::client
