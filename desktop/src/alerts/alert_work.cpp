#include "alerts/alert_work.hpp"
#include <QJsonArray>
#include <QJsonDocument>
#include <QUuid>
#include <algorithm>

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
QString failure(QNetworkReply* reply, const QJsonDocument& doc)
{
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (!reply->error() && status >= 200 && status < 300)
        return (doc.isObject() || status == 204) ? QString{} : QStringLiteral("invalid_request");
    return doc.object().value("code").toString(status == 403 ? "forbidden" : "site_unreachable");
}
bool validAction(const QString& action)
{
    return action == "claim" || action == "record_result" || action == "close";
}
} // namespace
AlertWork::~AlertWork()
{
    cancel(job_);
    cancel(search_);
}
void AlertWork::dismiss()
{
    cancel(job_);
    refreshNeeded_ = false;
    card_.clear();
    alert_.clear();
    cause_.clear();
    token_.clear();
    emit changed();
}
void AlertWork::clear()
{
    dismiss();
    cancel(search_);
    pending_.clear();
    journal_.clear();
    query_.clear();
    filter_.clear();
    cursor_.clear();
    journalError_.clear();
    emit journalChanged();
    emit invalidated();
}
void AlertWork::attach(QObject* workspace, const QString& site)
{
    if (site_)
        disconnect(site_, nullptr, this, nullptr);
    clear();
    site_ = qobject_cast<SiteAccess*>(workspace);
    scope_ = site;
    if (!site_)
        return;
    connect(site_, &SiteAccess::accessChanged, this, [this] {
        if (!site_->ready())
            clear();
    });
    connect(site_, &SiteAccess::alertScopeInvalidated, this, [this](const QString& scope) {
        if (scope == scope_)
            clear();
    });
    connect(site_, &SiteAccess::alertSnapshotChanged, this, [this](const QString& scope) {
        if (scope == scope_ && !alert_.isEmpty()) {
            if (busy())
                refreshNeeded_ = true;
            else
                loadCard();
        }
    });
    connect(site_, &SiteAccess::pointsChanged, this, [this] {
        auto hidden = [this](const QVariantMap& row) {
            const auto id = row.value("point_id").toString();
            return !id.isEmpty() && site_->point(id).value("site_id") != scope_;
        };
        if (hidden(card_) ||
            std::ranges::any_of(journal_, [&](const QVariant& row) { return hidden(row.toMap()); }))
            clear();
    });
}
void AlertWork::request(const QString& path, const QByteArray& method, const QJsonObject& body,
                        const QByteArray& key, Completion done)
{
    auto* reply = site_ && site_->ready() ? site_->alertRequest(scope_, path, method, body, key) : nullptr;
    if (!reply) {
        cause_ = "forbidden";
        emit changed();
        return;
    }
    job_ = reply;
    connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
    connect(reply, &QNetworkReply::finished, this, [this, reply, done = std::move(done), key, method, path] {
        if (job_ != reply)
            return;
        job_.clear();
        const auto doc = QJsonDocument::fromJson(reply->isOpen() ? reply->readAll() : QByteArray{});
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto error = failure(reply, doc);
        if (error.isEmpty()) {
            done(doc.object());
        } else {
            cause_ = error;
            if (!key.isEmpty() && status >= 400 && status < 500)
                pending_.remove(alert_);
            if ((status == 401 || status == 403 || status == 404) && path.endsWith("/work")) {
                card_.clear();
                token_.clear();
                pending_.remove(alert_);
            }
            if (method != "GET" && status)
                refreshNeeded_ = true;
        }
        if (refreshNeeded_ && !busy() && !alert_.isEmpty()) {
            refreshNeeded_ = false;
            loadCard();
        }
        emit changed();
    });
    emit changed();
}
void AlertWork::select(const QString& id)
{
    dismiss();
    if (!validMediaId(id)) {
        cause_ = "invalid_request";
        emit changed();
        return;
    }
    alert_ = id;
    loadCard();
}
void AlertWork::refresh()
{
    if (!alert_.isEmpty() && !busy()) {
        cause_.clear();
        loadCard();
    }
}
void AlertWork::loadCard()
{
    request("alerts/" + alert_ + "/work", "GET", {}, {}, [this](const QJsonObject& row) {
        if (row.value("alert_id") != alert_ || !row.value("actions").isArray() ||
            site_->point(row.value("point_id").toString()).value("site_id") != scope_) {
            card_.clear();
            token_.clear();
            cause_ = "not_found";
            return;
        }
        card_ = row.toVariantMap();
    });
}
void AlertWork::apply(const QString& action, const QString& reason, int version, const QString& recipient)
{
    const auto note = reason.trimmed();
    if (busy() || card_.isEmpty() || retryPending() || note.isEmpty() || note.size() > 1024 ||
        (!validAction(action) && action != "transfer" && action != "defer") ||
        (action == "transfer" && !validMediaId(recipient)) ||
        !card_.value("actions").toStringList().contains(action))
        return;
    pending_[alert_] = {{{"action", action}, {"reason", note}, {"version", version}},
                        QUuid::createUuid().toByteArray(QUuid::WithoutBraces)};
    if (action == "transfer")
        pending_[alert_].body["recipient_id"] = recipient;
    command();
}
void AlertWork::readTaskQueue(const QString& task, const QString& after, const QString& skipped)
{
    if (busy() || !validMediaId(task))
        return;
    QJsonObject body;
    if (!after.isEmpty())
        body["after"] = after;
    if (!skipped.isEmpty())
        body["after_critical"] = skipped;
    cause_.clear();
    request("alerts/" + task + "/queue", "POST", body, {}, [this](const QJsonObject& result) {
        const auto anchor = result.value("after").toString();
        const auto count = result.value("count").toInteger(-1);
        if (!validMediaId(anchor) || count < 0) {
            cause_ = "invalid_request";
            return;
        }
        emit taskQueueReady(anchor, count, result.value("critical").toObject().toVariantMap());
    });
}
void AlertWork::retry()
{
    if (!busy() && retryPending())
        command();
}
void AlertWork::command()
{
    const auto op = pending_.value(alert_);
    cause_.clear();
    request("alerts/" + alert_ + "/work", "POST", op.body, op.key,
            [this, action = op.body.value("action").toString()](const QJsonObject& receipt) {
                if (!validMediaId(receipt.value("event_id").toString()) || !receipt.value("version").isDouble()) {
                    cause_ = "invalid_request";
                    return;
                }
                pending_.remove(alert_);
                refreshNeeded_ = true;
                emit actionDone(action);
            });
}
void AlertWork::issue(const QString& service, const QString& action, int seconds)
{
    if (busy() || card_.isEmpty() || service.trimmed().isEmpty() || service.size() > 128 || !validAction(action) ||
        seconds < 1 || seconds > 86400)
        return;
    cause_.clear();
    token_.clear();
    request("alert-delegations", "POST",
            {{"service", service.trimmed()},
             {"action", action},
             {"point_id", card_.value("point_id").toString()},
             {"ttl_seconds", seconds}},
            {}, [this](const auto& row) {
                token_ = row.value("token").toString();
                refreshNeeded_ = true;
            });
}
void AlertWork::conceal()
{
    token_.clear();
    emit changed();
}
void AlertWork::revoke(const QString& id)
{
    if (busy() || card_.isEmpty() || !validMediaId(id))
        return;
    cause_.clear();
    token_.clear();
    request("alert-delegations/" + id, "DELETE", {}, {}, [this](const auto&) { refreshNeeded_ = true; });
}
void AlertWork::archive()
{
    if (busy() || card_.isEmpty())
        return;
    archiveForPoint(alert_, card_.value("point_id").toString());
}
void AlertWork::archiveForPoint(const QString& id, const QString& expectedPoint)
{
    loadArchive(id, expectedPoint, false);
}
void AlertWork::exportInterval()
{
    if (!card_.isEmpty())
        loadArchive(alert_, card_.value("point_id").toString(), true);
}
void AlertWork::loadArchive(const QString& id, const QString& expectedPoint, bool exporting)
{
    if (busy() || !validMediaId(id) || !site_ || site_->point(expectedPoint).value("site_id") != scope_)
        return;
    cause_.clear();
    request("alerts/" + id + "/archive", "GET", {}, {}, [this, id, expectedPoint, exporting](const auto& row) {
        const auto state = row.value("state").toString();
        const auto point = row.value("point_id").toString();
        if (point != expectedPoint || site_->point(point).value("site_id") != scope_) {
            cause_ = "not_found";
            return;
        }
        if (exporting)
            emit exportReady(point, row.value("archive_interval").toObject().toVariantMap(), id);
        else if (state == "ready")
            emit archiveReady(point, row.value("interval").toObject().toVariantMap(),
                              row.value("position").toString());
        else
            emit archiveStatus(state, row.value("reason").toString());
    });
}
void AlertWork::find(const QString& query, const QString& alertId)
{
    cancel(search_);
    journal_.clear();
    cursor_.clear();
    query_ = query.trimmed();
    filter_ = alertId;
    if (query_.size() > 256 || (!filter_.isEmpty() && !validMediaId(filter_))) {
        journalError_ = "invalid_request";
        emit journalChanged();
        return;
    }
    searchPage();
}
void AlertWork::next()
{
    if (!search_ && more())
        searchPage();
}
void AlertWork::searchPage()
{
    QJsonObject filter;
    if (!query_.isEmpty())
        filter["query"] = query_;
    if (!filter_.isEmpty())
        filter["alert_id"] = filter_;
    if (!cursor_.isEmpty())
        filter["before"] = cursor_;
    journalError_.clear();
    auto* reply =
        site_ && site_->ready() ? site_->alertRequest(scope_, "alert-audit/search", "POST", filter, {}) : nullptr;
    if (!reply) {
        journalError_ = "forbidden";
        emit journalChanged();
        return;
    }
    search_ = reply;
    connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        if (search_ != reply)
            return;
        search_.clear();
        const auto doc = QJsonDocument::fromJson(reply->isOpen() ? reply->readAll() : QByteArray{});
        journalError_ = failure(reply, doc);
        if (journalError_.isEmpty() && doc.object().value("items").isArray()) {
            journal_.append(doc.object().value("items").toArray().toVariantList());
            cursor_ = doc.object().value("next_cursor").toString();
        } else {
            if (journalError_.isEmpty())
                journalError_ = "invalid_request";
            const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if (status == 401 || status == 403 || status == 404) {
                journal_.clear();
                cursor_.clear();
            }
        }
        emit journalChanged();
    });
    emit journalChanged();
}
} // namespace bacuri::vms::client
