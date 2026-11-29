#include "app/workspace.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QWebSocketHandshakeOptions>

namespace bacuri::vms::client
{
QStringList Workspace::alertSites() const
{
    QStringList result;
    if (ready())
        for (const auto& role : session_.site_roles)
            result.append(role.toObject().value("site_id").toString());
    return result;
}

QNetworkReply* Workspace::alertRequest(const QString& site, const QString& path, const QByteArray& method,
                                       const QJsonObject& body, const QByteArray& key)
{
    if (!alertSites().contains(site))
        return nullptr;
    return sendSiteRequest(site, path, method, body, "Idempotency-Key", key);
}

QString Workspace::alertTime(const QString& site, const QString& instant) const
{
    const auto utc = QDateTime::fromString(instant, Qt::ISODateWithMs);
    const QTimeZone zone(siteTimeZone(site).toUtf8());
    if (!utc.isValid())
        return {};
    const auto local = utc.toTimeZone(zone.isValid() ? zone : QTimeZone::utc());
    const QLocale locale;
    return locale.toString(local.date(), QLocale::ShortFormat) + " " + locale.toString(local.time(), "HH:mm:ss");
}

QVariantList Workspace::alertFeed(const QString& site) const
{
    QVariantList result;
    for (const auto& id : alerts_.value(site).ids) {
        const auto row = index_.object("alert/" + site + "/" + id).value("data").toMap();
        const auto point = points_.lookup(row.value("point_id").toString());
        if (!row.isEmpty() && point.value("site_id") == site) {
            auto entry = row;
            entry["point_name"] = point.value("name");
            result.append(entry);
        }
    }
    return result;
}

QString Workspace::alertFeedState(const QString& site) const
{
    return alerts_.value(site).state;
}

void Workspace::reindexAlerts(const QString& site)
{
    index_.removeSiteAlerts(site);
    const auto& feed = alerts_[site];
    for (const auto& id : feed.ids) {
        const auto entry = indexRow(site, "alert", feed.rows.value(id));
        if (!entry.isEmpty())
            index_.upsert(entry);
    }
}

void Workspace::resetAlertScope(const QString& site)
{
    alerts_[site] = {};
    index_.removeSiteAlerts(site);
    emit alertScopeInvalidated(site);
    emit commandObjectsChanged();
}

void Workspace::reconnectAlerts(const QString& site)
{
    alerts_[site].state = "reconnecting";
    emit commandObjectsChanged();
    QTimer::singleShot(1000, this, [this, site, generation = indexGeneration_] {
        if (generation != indexGeneration_ || !alertSites().contains(site))
            return;
        if (alerts_.value(site).cursor.isEmpty()) {
            loaded_.remove(site + "/alert");
            loadAlerts(site);
        } else
            followAlerts(site);
    });
}

void Workspace::watchAlerts(const QString& site)
{
    if (alertSites().contains(site))
        loadAlerts(site);
}

void Workspace::loadAlerts(const QString& site)
{
    const auto slot = site + "/alert";
    if (loaded_.contains(slot))
        return;
    loaded_.insert(slot);
    alerts_[site].state = "loading";
    auto* reply = alertRequest(site, "alerts", "GET", {}, {});
    if (!reply)
        return;
    index_requests_.insert(reply);
    connect(reply, &QNetworkReply::finished, this, [this, site, reply] {
        reply->deleteLater();
        if (!index_requests_.remove(reply))
            return;
        const auto page = QJsonDocument::fromJson(reply->readAll()).object();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status == 401 || status == 403 || status == 404) {
            resetAlertScope(site);
            alerts_[site].state = "denied";
            emit commandObjectsChanged();
            if (status == 401) {
                session_ = {};
                points_.apply({});
                update(Failed, "unauthenticated");
            }
            return;
        }
        const auto cursor = page.value("cursor").toString();
        if (reply->error() || !page.value("items").isArray() || cursor.isEmpty() || cursor.size() > 1024)
            return reconnectAlerts(site);
        auto& feed = alerts_[site];
        feed.ids.clear();
        feed.rows.clear();
        for (const auto& value : page.value("items").toArray()) {
            const auto row = value.toObject();
            const auto id = row.value("id").toString();
            if (id.isEmpty())
                continue;
            feed.rows.insert(id, row);
            feed.ids.removeAll(id);
            feed.ids.prepend(id);
            if (feed.ids.size() > 100)
                feed.rows.remove(feed.ids.takeLast());
        }
        reindexAlerts(site);
        feed.cursor = cursor;
        followAlerts(site);
        emit commandObjectsChanged();
        emit alertSnapshotChanged(site);
    });
}

void Workspace::followAlerts(const QString& site)
{
    if (feeds_.contains(site))
        return;
    auto* socket = new QWebSocket(QString{}, QWebSocketProtocol::VersionLatest, this);
    feeds_.insert(site, socket);
    auto req = request("/api/v1/sites/" + QUrl::toPercentEncoding(site) + "/alerts/stream");
    auto url = req.url();
    url.setScheme("wss");
    req.setUrl(url);
    socket->setSslConfiguration(req.sslConfiguration());
    socket->setMaxAllowedIncomingMessageSize(1024 * 1024);
    connect(socket, &QWebSocket::connected, this, [this, site, socket] {
        socket->setProperty("subscribed", true);
        socket->sendTextMessage(QString::fromUtf8(
            QJsonDocument(QJsonObject{{"type", "subscribe"}, {"after", alerts_.value(site).cursor}})
                .toJson(QJsonDocument::Compact)));
        alerts_[site].state = "online";
        emit commandObjectsChanged();
    });
    connect(socket, &QWebSocket::textMessageReceived, this, [this, site, socket](const QString& text) {
        const auto frame = QJsonDocument::fromJson(text.toUtf8()).object();
        const auto type = frame.value("type").toString();
        auto& feed = alerts_[site];
        if (feed.cursor.isEmpty())
            return;
        if (type == "resync_required") {
            const auto reason = frame.value("reason").toString();
            feed.cursor.clear();
            if (reason != "work_changed" && reason != "client_lag" && reason != "cursor_expired")
                resetAlertScope(site);
            if (reason == "scope_changed")
                readSession(true);
            socket->setProperty("resync", true);
            socket->close();
            return;
        }
        const auto alert = frame.value("alert").toObject();
        const auto id = type == "remove" ? frame.value("alert_id").toString() : alert.value("id").toString();
        const auto cursor = frame.value("cursor").toString();
        if ((type != "upsert" && type != "remove") || id.isEmpty() || cursor.isEmpty() || cursor.size() > 1024) {
            resetAlertScope(site);
            socket->close();
            return;
        }
        feed.cursor = cursor;
        feed.ids.removeAll(id);
        const auto prefix = "alert/" + site + "/";
        index_.remove(prefix + id);
        feed.rows.remove(id);
        if (type == "upsert") {
            feed.ids.prepend(id);
            feed.rows.insert(id, alert);
            const auto entry = indexRow(site, "alert", alert);
            if (!entry.isEmpty())
                index_.upsert(entry);
            if (feed.ids.size() > 100) {
                const auto oldest = feed.ids.takeLast();
                feed.rows.remove(oldest);
                index_.remove(prefix + oldest);
            }
        }
        emit commandObjectsChanged();
    });
    const auto disconnected = [this, site, socket] {
        if (feeds_.value(site) != socket)
            return;
        feeds_.remove(site);
        const auto error = socket->error();
        const bool transportError =
            error == QAbstractSocket::ConnectionRefusedError || error == QAbstractSocket::RemoteHostClosedError ||
            error == QAbstractSocket::HostNotFoundError || error == QAbstractSocket::SocketTimeoutError ||
            error == QAbstractSocket::NetworkError || error == QAbstractSocket::TemporaryError;
        if (socket->closeCode() == QWebSocketProtocol::CloseCodePolicyViolated ||
            (!socket->property("subscribed").toBool() && !transportError))
            resetAlertScope(site);
        const bool resync = socket->property("resync").toBool();
        socket->disconnect(this);
        socket->deleteLater();
        if (resync) {
            loaded_.remove(site + "/alert");
            loadAlerts(site);
        } else
            reconnectAlerts(site);
    };
    connect(socket, &QWebSocket::disconnected, this, disconnected);
    connect(socket, &QWebSocket::errorOccurred, this, disconnected);
    QWebSocketHandshakeOptions options;
    options.setSubprotocols({"bacuri.vms.alerts.v1"});
    socket->open(req, options);
}
} // namespace bacuri::vms::client
