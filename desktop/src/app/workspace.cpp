#include "app/workspace.hpp"
#include "app/shift_handover.hpp"
#include "site/site_proxy.hpp"
#include "app/server_directory.hpp"
#include "app/window_commands.hpp"

#include "site/help.hpp"
#include <QCryptographicHash>
#include <QLocale>
#include <QJsonDocument>
#include <QJsonObject>
#include <QWebSocketHandshakeOptions>
#include <QNetworkReply>
#include <QPointer>
#include <QSettings>
#include <QUuid>
#include <utility>

namespace bacuri::vms::client
{
namespace
{
QString replyCause(const QNetworkReply& reply, const QJsonObject& problem)
{
    if (reply.error() == QNetworkReply::SslHandshakeFailedError)
        return QStringLiteral("certificate_untrusted");
    const int status = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (!status)
        return QStringLiteral("site_unreachable");
    const auto code = problem.value("code").toString();
    if (!code.isEmpty())
        return code;
    if (status == 401)
        return QStringLiteral("unauthenticated");
    if (status == 403)
        return QStringLiteral("forbidden");
    return QStringLiteral("dependency_unavailable");
}
} // namespace
Workspace::Workspace(SignInOptions options, QObject* parent) : SiteAccess{parent}, options_{std::move(options)}
{
    connect(this, &Workspace::leavingReady, &viewing_, &ViewingHistory::reset);
    connect(&network_, &QNetworkAccessManager::finished, this, &Workspace::observeAccess);
    accessPoll_.setInterval(3000);
    connect(&accessPoll_, &QTimer::timeout, this, [this] { readSession(true); });
    WindowCommands::registerCommands(registry_);
    connect(this, &Workspace::changed, this, &SiteAccess::accessChanged);
    connect(&points_, &PointModel::revised, this, &SiteAccess::pointsChanged);
    connect(&points_, &PointModel::revised, this, [this] {
        QVariantList rows;
        rows.reserve(points_.count());
        for (int i = 0; i < points_.count(); ++i)
            rows.append(points_.data(points_.index(i), PointModel::Point));
        index_.setPoints(rows);
        for (const auto& site : alerts_.keys())
            reindexAlerts(site);
        emit commandObjectsChanged();
    });
    connect(this, &Workspace::changed, this, &Workspace::messageChanged);
    const auto savedAddress =
        options_.site.isEmpty() ? QSettings().value("site/origin").toString() : options_.site.toString();
    options_.site = ServerDirectory::origin(savedAddress);
}

QStringList Workspace::adminSites() const
{
    QStringList result;
    if (ready())
        for (const auto& value : session_.site_roles) {
            const auto role = value.toObject();
            if (role.value("role") == "administrator")
                result.append(role.value("site_id").toString());
        }
    return result;
}

QString Workspace::siteTimeZone(const QString& site) const
{
    for (const auto& entry : session_.site_roles) {
        const auto role = entry.toObject();
        if (role.value("site_id") == site)
            return role.value("time_zone").toString();
    }
    return {};
}

QString Workspace::adminNode(const QString& site) const
{
    for (const auto& entry : session_.site_roles) {
        const auto role = entry.toObject();
        if (role.value("site_id") == site && role.value("role") == "administrator")
            return role.value("node_id").toString();
    }
    return {};
}

QNetworkReply* Workspace::inventoryRequest(const QString& site, const QString& path, const QByteArray& method,
                                           const QJsonObject& body, const QByteArray& condition)
{
    if (!adminSites().contains(site))
        return nullptr;
    return sendSiteRequest(site, path, method, body,
                           method == "POST" && path == "cameras" ? "Idempotency-Key" : "If-Match", condition);
}

QNetworkReply* Workspace::mapRequest(const QString& site, const QString& path)
{
    if (!alertSites().contains(site))
        return nullptr;
    return sendSiteRequest(site, path.isEmpty() ? "maps" : "maps/" + path, "GET", {}, {}, {});
}

QNetworkReply* Workspace::caseRequest(const QString& site, const QString& id, const QByteArray& action,
                                      const QJsonObject& body)
{
    if (!ready() || !signedIn() || !alertSites().contains(site) || (!id.isEmpty() && !validMediaId(id)))
        return nullptr;
    if (action == "read" && id.isEmpty() && supportsCapability(site, "investigation_summaries"))
        return sendSiteRequest(site, "investigations?view=summary", "GET", {}, {}, {});
    const auto path = id.isEmpty() ? QStringLiteral("investigations") : "investigations/" + id;
    if (action == "read" || (action == "save" && !id.isEmpty()))
        return sendSiteRequest(site, path, action == "read" ? "GET" : "PUT", body, {}, {});
    if (action == "recipients" && id.isEmpty())
        return sendSiteRequest(site, "investigation-assignees", "POST", body, {}, {});
    if (action == "options" && !id.isEmpty())
        return sendSiteRequest(site, path + "/exports", "GET", {}, {}, {});
    if (action != "export" || id.isEmpty())
        return nullptr;
    auto req = request("/api/v1/sites/" + QUrl::toPercentEncoding(site) + "/" + path + "/exports");
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    return network_.post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
}

QNetworkReply* Workspace::uploadMapChunk(const QString& site, const QString& source, qint64 offset,
                                         const QByteArray& bytes)
{
    if (!adminSites().contains(site) || !validMediaId(source) || offset < 0 || bytes.isEmpty() ||
        bytes.size() > 1048576)
        return nullptr;
    auto req = request("/api/v1/sites/" + QUrl::toPercentEncoding(site) + "/maps/sources/" + source + "/chunks");
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/octet-stream");
    req.setRawHeader("X-Upload-Offset", QByteArray::number(offset));
    auto* reply = network_.put(req, bytes);
    boundReply(reply, 65536);
    return reply;
}

SiteProxy* Workspace::mapTiles(const QString& site, const QString& revision, QObject* owner)
{
    if (!alertSites().contains(site) || !validMediaId(revision))
        return nullptr;
    auto* proxy = new SiteProxy(options_.site, session_.token, options_.ca_file, owner,
                                "/api/v1/sites/" + site + "/maps/" + revision + "/tiles/");
    if (proxy->start())
        return proxy;
    delete proxy;
    return nullptr;
}

QNetworkReply* Workspace::sendSiteRequest(const QString& site, const QString& path, const QByteArray& method,
                                          const QJsonObject& body, const QByteArray& header,
                                          const QByteArray& value)
{
    auto req = request("/api/v1/sites/" + QUrl::toPercentEncoding(site) + "/" + path);
    QNetworkReply* reply{};
    if (method == "GET")
        reply = network_.get(req);
    else {
        req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
        if (!value.isEmpty())
            req.setRawHeader(header, value);
        const auto payload = QJsonDocument(body).toJson(QJsonDocument::Compact);
        reply =
            method == "DELETE" ? network_.deleteResource(req) : network_.sendCustomRequest(req, method, payload);
    }
    boundReply(reply, 4 * 1024 * 1024);
    return reply;
}

QVariantMap Workspace::siteRole(const QString& pointId) const
{
    if (session_.site_roles.isEmpty())
        return {};
    const auto site = points_.lookup(pointId).value("site_id").toString();
    if (site.isEmpty())
        return session_.site_roles.first().toObject().toVariantMap();
    for (const auto role : session_.site_roles)
        if (role.toObject().value("site_id").toString() == site)
            return role.toObject().toVariantMap();
    return {};
}
void Workspace::publishKeymap(const QString& pointId, const QVariantMap& overrides)
{
    const auto membership = siteRole(pointId);
    if (membership.value("role") != "administrator" || !membership.contains("keymap_revision"))
        return;
    const auto site = membership.value("site_id").toString(), profileId = profile(pointId);
    auto bindings = membership.value("keymap").toMap();
    for (auto it = overrides.begin(); it != overrides.end(); ++it)
        bindings.insert(it.key(), it.value());
    auto req = request("/api/v1/sites/" + QUrl::toPercentEncoding(site) + "/keyboard-profile");
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    auto* reply =
        network_.put(req, QJsonDocument(QJsonObject{{"revision", membership.value("keymap_revision").toString()},
                                                    {"bindings", QJsonObject::fromVariantMap(bindings)}})
                              .toJson());
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, profileId, site, bindings, token = session_.token] {
                reply->deleteLater();
                if (session_.token != token || !signedIn())
                    return;
                const auto data = QJsonDocument::fromJson(reply->readAll()).object();
                if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200) {
                    emit commandIndexFailed(errorMessage(replyCause(*reply, data)));
                    return;
                }
                for (qsizetype i = 0; i < session_.site_roles.size(); ++i) {
                    auto role = session_.site_roles.at(i).toObject();
                    if (role.value("site_id").toString() != site)
                        continue;
                    role["keymap"] = QJsonObject::fromVariantMap(bindings);
                    role["keymap_revision"] = data.value("revision");
                    session_.site_roles[i] = role;
                }
                emit registry_.bindingsChanged(profileId);
            });
}
QString Workspace::profile(const QString& pointId) const
{
    if (session_.user_id.isEmpty() || session_.site_roles.isEmpty())
        return {};
    const auto site = points_.lookup(pointId)
                          .value("site_id", session_.site_roles.first().toObject().value("site_id").toString())
                          .toString();
    return profileForSite(site);
}
bool Workspace::supportsCapability(const QString& site, const QString& capability) const
{
    for (const auto& item : session_.site_roles) {
        const auto role = item.toObject();
        if (role.value("site_id") == site)
            return role.value("capabilities").toArray().contains(capability);
    }
    return false;
}
QString Workspace::profileForSite(const QString& site) const
{
    if (session_.user_id.isEmpty() || site.isEmpty())
        return {};
    const auto origin = options_.site.adjusted(QUrl::RemovePath).toEncoded();
    return QString::fromLatin1(
        QCryptographicHash::hash(origin + '/' + site.toUtf8() + '/' + session_.user_id.toUtf8(),
                                 QCryptographicHash::Sha256)
            .toHex());
}
QString Workspace::exportOwner() const
{
    if (session_.user_id.isEmpty())
        return {};
    const auto origin = options_.site.adjusted(QUrl::RemovePath).toEncoded();
    return QString::fromLatin1(
        QCryptographicHash::hash(origin + '/' + session_.user_id.toUtf8(), QCryptographicHash::Sha256).toHex());
}
QTimeZone Workspace::timeZone(const QString& pointId) const
{
    const auto site = points_.lookup(pointId).value("site_id").toString();
    for (const auto role : session_.site_roles) {
        const auto row = role.toObject();
        if (row.value("site_id").toString() == site) {
            const QTimeZone zone(row.value("time_zone").toString().toUtf8());
            if (zone.isValid())
                return zone;
        }
    }
    return QTimeZone::systemTimeZone();
}

void Workspace::update(State state, const QString& cause)
{
    if (state == Failed && pending_) {
        auto* previous = pending_.data();
        pending_.clear();
        previous->abort();
    }
    state_ = state;
    if (state == Ready && !session_.token.isEmpty())
        accessPoll_.start();
    else
        accessPoll_.stop();
    if (state != Ready)
        clearCommandObjects();
    cause_ = cause;
    emit changed();
    if (state_ == Ready)
        for (const auto& site : alertSites()) {
            ShiftHandover::shiftStart(this, site);
            loadLayouts(site);
        }
}

void Workspace::signIn(const QString& address)
{
    if (signedIn() || sign_in_)
        return;
    const auto url = ServerDirectory::origin(address);
    if (url.isEmpty()) {
        update(Failed, "invalid_site");
        return;
    }
    options_.site = url;
    auto* attempt = new SignIn(options_, this);
    sign_in_ = attempt;
    connect(attempt, &SignIn::signed_in, this, [this, attempt](const DesktopSession& session) {
        attempt->deleteLater();
        sign_in_.clear();
        session_ = session;
        emit authenticated(this->address());
        refresh();
    });
    connect(attempt, &SignIn::failed, this, [this, attempt](const QString& cause) {
        attempt->deleteLater();
        sign_in_.clear();
        update(Failed, cause);
    });
    update(Authorizing);
    attempt->start();
}

void Workspace::cancel()
{
    if (!sign_in_)
        return;
    sign_in_->disconnect(this);
    sign_in_->deleteLater();
    sign_in_.clear();
    update(Disconnected);
}

QNetworkRequest Workspace::request(const QString& path) const
{
    auto req = site_request(options_.site.resolved(QUrl(path)), options_.ca_file, session_.token);
    req.setTransferTimeout(15000);
    return req;
}

void Workspace::observeAccess(QNetworkReply* reply)
{
    const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if ((status != 401 && status != 403) || reply->url().path() == "/api/v1/session")
        return;
    const auto authorization = reply->request().rawHeader("Authorization");
    // Let the operation consume its reply before revoking models or cancelling dependent work.
    QTimer::singleShot(0, this, [this, status, authorization] {
        if ((!ready() && state_ != Loading) || !signedIn() ||
            authorization != "Bearer " + session_.token.toLatin1())
            return;
        if (status == 403) {
            readSession(true);
            return;
        }
        if (ready())
            emit leavingReady();
        session_ = {};
        received_.clear();
        points_.apply({});
        update(Failed, "unauthenticated");
    });
}

void Workspace::refresh()
{
    readSession(false);
}

void Workspace::readSession(bool background)
{
    if (session_.token.isEmpty() || signingOut() || pending_ || (background && !ready()))
        return;
    if (!background) {
        retry_sign_out_ = false;
        if (ready())
            emit leavingReady();
        update(Loading);
    }
    auto* reply = network_.get(request("/api/v1/session"));
    boundReply(reply, 1024 * 1024);
    pending_ = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        if (pending_ != reply)
            return;
        pending_.clear();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto data = QJsonDocument::fromJson(reply->readAll()).object();
        const auto expiry = QDateTime::fromString(data.value("expires_at").toString(), Qt::ISODateWithMs);
        if (reply->error() != QNetworkReply::NoError || status != 200 ||
            data.value("user_id").toString() != session_.user_id || !data.value("site_roles").isArray() ||
            !expiry.isValid() || expiry <= QDateTime::currentDateTimeUtc()) {
            if (status == 401 || status == 200) {
                session_ = {};
                points_.apply({});
            }
            update(Failed, status == 200 ? QStringLiteral("unauthenticated") : replyCause(*reply, data));
            return;
        }
        const auto username = data.value("username").toString(session_.username);
        if (session_.username != username) {
            session_.username = username;
            emit changed();
        }
        const auto roles = data.value("site_roles").toArray();
        if (ready() && roles != session_.site_roles) {
            emit leavingReady();
            update(Loading);
        }
        session_.site_roles = roles;
        session_.expires_at = data.value("expires_at").toString();
        sites_.clear();
        received_.clear();
        for (const auto role : roles) {
            const auto id = role.toObject().value("site_id").toString();
            if (!id.isEmpty() && !sites_.contains(id))
                sites_.append(id);
        }
        fetchSite();
    });
}

QNetworkReply* Workspace::listPoints(const QString& site)
{
    return network_.get(request("/api/v1/sites/" + QUrl::toPercentEncoding(site) + "/points"));
}

void Workspace::fetchSite()
{
    if (sites_.isEmpty()) {
        points_.apply(received_);
        received_.clear();
        if (!ready())
            update(Ready);
        return;
    }
    const auto site = sites_.takeFirst();
    auto* reply = listPoints(site);
    pending_ = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply, site] {
        reply->deleteLater();
        if (pending_ != reply)
            return;
        pending_.clear();
        const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto json = QJsonDocument::fromJson(reply->readAll());
        if (reply->error() == QNetworkReply::NoError && status == 200 && json.isArray()) {
            for (const auto point : json.array()) {
                auto row = point.toObject().toVariantMap();
                row.insert("site_id", site);
                received_.append(row);
            }
            fetchSite();
            return;
        }
        if (status == 401)
            session_ = {};
        if (status == 401 || status == 403)
            points_.apply({});
        received_.clear();
        update(Failed, replyCause(*reply, json.object()));
    });
}

void Workspace::signOut()
{
    if (!signedIn() || state_ == SigningOut)
        return;
    if (state_ == Ready)
        emit leavingReady();
    if (auto* previous = pending_.data()) {
        pending_.clear();
        previous->abort();
    }
    received_.clear();
    retry_sign_out_ = false;
    auto* reply = network_.deleteResource(request("/api/v1/session"));
    pending_ = reply;
    update(SigningOut);
    points_.apply({});
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        pending_.clear();
        const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status == 204 || status == 401) {
            session_ = {};
            update(Disconnected);
        } else {
            retry_sign_out_ = true;
            update(Failed, replyCause(*reply, QJsonDocument::fromJson(reply->readAll()).object()));
        }
    });
}

QString Workspace::failureText() const
{
    if (cause_ == "incompatible_api")
        return tr("The site API version is incompatible with this client.");
    if (cause_ == "invalid_site")
        return tr("Enter the HTTPS address of the site.");
    if (cause_ == "certificate_untrusted")
        return tr("The site certificate is not trusted.");
    if (cause_ == "browser_unavailable")
        return tr("The system browser could not be opened.");
    if (cause_ == "sign_in_timeout")
        return tr("Sign-in timed out.");
    if (cause_ == "site_unreachable")
        return tr("Could not connect to the site.");
    if (cause_.isEmpty())
        return {};
    return errorMessage(cause_ == "access_denied" ? QStringLiteral("forbidden") : cause_);
}

QString Workspace::errorMessage(const QString& code)
{
    const auto& catalog = public_site_messages();
    const auto entry = catalog.value(catalog.contains(code) ? code : QStringLiteral("internal_error")).toObject();
    return entry.value(QLocale().name().section('_', 0, 0)).toString(entry.value("en").toString());
}

void Workspace::setCommandObjects(QVariantList objects)
{
    index_.rebuild(objects);
    emit layoutsChanged();
    emit commandObjectsChanged();
}

void Workspace::clearCommandObjects()
{
    ++indexGeneration_;
    loaded_.clear();
    layoutReads_.clear();
    alerts_.clear();
    const auto feeds = std::exchange(feeds_, {});
    for (auto* socket : feeds) {
        socket->disconnect(this);
        socket->abort();
        socket->deleteLater();
    }
    const auto pending = std::exchange(index_requests_, {});
    for (auto* reply : pending)
        reply->abort();
    setCommandObjects({});
}

void Workspace::loadCommandObjects()
{
    if (!signedIn() || state() != Ready)
        return;
    QSet<QString> sites;
    for (const auto role : session_.site_roles)
        sites.insert(role.toObject().value("site_id").toString());
    for (const QString& site : sites) {
        if (site.isEmpty())
            continue;
        loadAlerts(site);
        loadLayouts(site);
        const auto slot = site + "/case";
        if (loaded_.contains(slot))
            continue;
        loaded_.insert(slot);
        auto* reply = caseRequest(site, {}, "read");
        index_requests_.insert(reply);
        connect(reply, &QNetworkReply::finished, this, [this, reply, slot, site] {
            reply->deleteLater();
            if (!index_requests_.remove(reply))
                return;
            int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            auto json = QJsonDocument::fromJson(reply->readAll());
            if (status != 200) {
                if (status != 401 && status != 403 && status != 404) {
                    loaded_.remove(slot);
                    emit commandIndexFailed(errorMessage(replyCause(*reply, json.object())));
                }
                return;
            }
            setCaseIndex(site, json.array().toVariantList());
        });
    }
}

void Workspace::setCaseIndex(const QString& site, const QVariantList& cases)
{
    if (!ready() || !alertSites().contains(site))
        return;
    QStringList obsolete;
    for (const auto& entry : index_.objects())
        if (entry.kind == "case" && entry.site == site)
            obsolete.append(entry.key);
    for (const auto& key : obsolete)
        index_.remove(key);
    for (const auto& row : cases) {
        const auto entry = indexRow(site, "case", QJsonObject::fromVariantMap(row.toMap()));
        if (!entry.isEmpty())
            index_.upsert(entry);
    }
    emit commandObjectsChanged();
}

QVariantMap Workspace::indexRow(const QString& site, const QString& kind, const QJsonObject& row) const
{
    const auto id = row.value("id").toString();
    if (id.isEmpty())
        return {};
    QString name;
    if (kind == "alert") {
        const auto point = points_.lookup(row.value("point_id").toString());
        if (point.value("site_id") != site)
            return {};
        name = point.value("name").toString() + " " + row.value("observed_at").toString();
    } else
        name = row.value(kind == "case" ? "number" : "name").toString();
    return {{"kind", kind}, {"id", id}, {"site", site}, {"name", name}, {"data", row.toVariantMap()}};
}
QNetworkReply* Workspace::readMedia(const QString& session, const QString& part)
{
    if (!ready() || !signedIn() || session.isEmpty())
        return nullptr;
    const auto path = "/api/v1/media-sessions/" + QUrl::toPercentEncoding(session);
    return network_.get(
        request(part.isEmpty() ? path + "/manifest" : path + "/parts/" + QUrl::toPercentEncoding(part)));
}

void Workspace::releaseMedia(const QString& session)
{
    if (!signedIn() || session.isEmpty())
        return;
    auto* reply = network_.deleteResource(request("/api/v1/media-sessions/" + QUrl::toPercentEncoding(session)));
    connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
}
QNetworkReply* Workspace::offerMedia(const QString& session, const QByteArray& sdp)
{
    if (!signedIn() || state() != Ready || session.isEmpty())
        return nullptr;
    auto req = request("/api/v1/media-sessions/" + QUrl::toPercentEncoding(session) + "/offer");
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/sdp");
    auto* reply = network_.post(req, sdp);
    boundReply(reply, 65536);
    return reply;
}
QNetworkReply* Workspace::pointRequest(const QString& id, const QString& action, const QUrlQuery& query,
                                       const QJsonObject& body, const QByteArray& requestKey)
{
    const auto point = points_.lookup(id);
    const auto site = point.value("site_id").toString();
    if (!signedIn() || state() != Ready || site.isEmpty())
        return nullptr;
    if (action != "archive" && action != "ptz" && action != "exports" && action != "media-sessions" &&
        action != "snapshot-receipts" && action != "audio" && action != "recording" && action != "holds" &&
        action != "archive-search")
        return nullptr;
    if (action == "snapshot-receipts" && !point.value("can_snapshot").toBool())
        return nullptr;
    if (action == "exports" && !point.value("can_export").toBool())
        return nullptr;
    if (action == "ptz" && point.value("ptz").toMap().isEmpty())
        return nullptr;
    if (action == "audio") {
        const auto mode = body.value("mode").toString();
        const auto audio = point.value("audio").toMap();
        if (mode != "mute" && mode != "record_stop" &&
            (!audio.value(mode).toBool() ||
             audio.value("device_id").toString() != body.value("device_id").toString()))
            return nullptr;
    }
    if (action == "archive-search" && body.value("points").toArray() != QJsonArray{id})
        return nullptr;
    if (action == "recording" && !point.value("can_record").toBool())
        return nullptr;
    const auto base = "/api/v1/sites/" + QUrl::toPercentEncoding(site);
    auto req =
        request(action == "archive-search" ? base + "/archive-search"
                                           : base + "/points/" + QUrl::toPercentEncoding(id) + "/" + action);
    auto url = req.url();
    url.setQuery(query);
    req.setUrl(url);
    QNetworkReply* reply{};
    if (body.isEmpty())
        reply = network_.get(req);
    else {
        req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
        if (action == "ptz" || action == "media-sessions" || action == "snapshot-receipts")
            req.setRawHeader("Idempotency-Key", requestKey.isEmpty()
                                                    ? QUuid::createUuid().toByteArray(QUuid::WithoutBraces)
                                                    : requestKey);
        const auto payload = QJsonDocument(body).toJson(QJsonDocument::Compact);
        reply = action == "recording" ? network_.put(req, payload) : network_.post(req, payload);
    }
    if (action == "media-sessions" || action == "archive" || action == "archive-search" || action == "holds" ||
        action == "audio")
        boundReply(reply, 1024 * 1024);
    return reply;
}

} // namespace bacuri::vms::client
