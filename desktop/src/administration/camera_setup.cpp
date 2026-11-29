#include "administration/camera_setup.hpp"
#include <QJsonArray>
#include <QRegularExpression>
#include <QUuid>
#include <algorithm>

namespace bacuri::vms::client
{
namespace
{
bool streamAddress(const QString& input)
{
    static const QRegularExpression allowed(QStringLiteral(
        R"(^rtsps?://[^@/?#]+(/[^?#]*)?(\?(transmode=unicast&profile=[a-zA-Z0-9._-]{1,64}|profile=[a-zA-Z0-9._-]{1,64}(&transmode=unicast)?))?$)"));
    const QUrl url(input, QUrl::StrictMode);
    return input.size() <= 2048 && url.isValid() && !url.host().isEmpty() && url.port() != 0 &&
           url.userInfo().isEmpty() && allowed.match(input).hasMatch();
}

bool strongRevision(const QByteArray& tag)
{
    static const QRegularExpression pattern(QStringLiteral(R"tag(^"[A-Za-z0-9_-]{1,128}"$)tag"));
    return pattern.match(QString::fromLatin1(tag)).hasMatch();
}
} // namespace
CameraSetup::~CameraSetup()
{
    if (pending_) {
        pending_->disconnect(this);
        pending_->abort();
    }
}

void CameraSetup::attach(QObject* source, const QString& site)
{
    disconnect(access_);
    if (pending_) {
        auto* reply = pending_.data();
        pending_.clear();
        reply->abort();
    }
    workspace_ = qobject_cast<SiteAccess*>(source);
    site_ = site;
    clearCamera();
    cameras_.clear();
    emit camerasChanged();
    if (workspace_ && workspace_->ready() && !site.isEmpty()) {
        access_ = connect(workspace_, &SiteAccess::accessChanged, this, [this] {
            if (!workspace_->ready())
                attach(nullptr, {});
        });
        poll_.setSingleShot(true);
        loadCameras();
    }
    emit changed();
}

void CameraSetup::clearCamera()
{
    poll_.stop();
    poll_.disconnect(this);
    camera_.clear();
    etag_.clear();
    issues_.clear();
    devices_.clear();
    emit devicesChanged();
    clearInspection();
    operationKey_.clear();
    registration_ = {};
    cause_.clear();
    conflict_ = false;
    emit invalidatePlayback();
}

void CameraSetup::send(const QString& path, const QByteArray& method, const QJsonObject& body,
                       const QByteArray& condition, Result result)
{
    if (busy())
        return;
    auto* reply = workspace_ ? workspace_->inventoryRequest(site_, path, method, body, condition) : nullptr;
    if (!reply) {
        fail("forbidden");
        return;
    }
    pending_ = reply;
    cause_.clear();
    connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
    connect(reply, &QNetworkReply::finished, this, [this, reply, result = std::move(result), method] {
        if (pending_ != reply)
            return;
        pending_.clear();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto data = QJsonDocument::fromJson(reply->readAll());
        if (reply->error() != QNetworkReply::NoError || status < 200 || status >= 300 || data.isNull()) {
            if (status >= 400 && status < 500 && method == "POST" && retryPending()) {
                operationKey_.clear();
                registration_ = {};
            }
            const auto code = data.object().value("code").toString();
            if (status == 412 || code == "camera_binding_conflict" || (status == 404 && !camera_.isEmpty())) {
                poll_.stop();
                conflict_ = true;
                emit invalidatePlayback();
            }
            fail(data.object().value("code").toString(status == 412 ? "revision_conflict"
                                                      : reply->error() == QNetworkReply::SslHandshakeFailedError
                                                          ? "certificate_untrusted"
                                                          : "site_unreachable"));
            return;
        }
        result(data, reply->rawHeader("ETag"));
        emit changed();
    });
    emit changed();
}

void CameraSetup::fail(const QString& cause)
{
    cause_ = cause;
    emit changed();
}

void CameraSetup::loadCameras()
{
    send("cameras", "GET", {}, {}, [this](const auto& data, const auto&) {
        if (!data.isArray())
            return fail("invalid_request");
        cameras_ = data.array().toVariantList();
        emit camerasChanged();
    });
}

void CameraSetup::select(const QString& id)
{
    if (busy() || (!id.isEmpty() && !validMediaId(id)))
        return;
    clearCamera();
    emit formLoaded();
    emit changed();
    if (!id.isEmpty())
        readCamera(id, true);
}

void CameraSetup::acceptCamera(const QJsonObject& row, const QByteArray& tag)
{
    if (row.value("id").toVariant() != camera_.value("id") ||
        row.value("desired_revision").toVariant() != camera_.value("desired_revision"))
        issues_.clear();
    camera_ = row.toVariantMap();
    etag_ = tag;
    const auto id = row.value("id").toString();
    auto entry = std::find_if(cameras_.begin(), cameras_.end(), [&row, &id](const QVariant& item) {
        const auto cam = item.toMap();
        return cam.value("id") == id || cam.value("point_id").toString() == row.value("point_id").toString();
    });
    if (entry == cameras_.end())
        cameras_.append(camera_);
    else
        *entry = camera_;
    emit camerasChanged();
    poll_.stop();
    poll_.disconnect(this);
    if (row.value("state") == "applying") {
        connect(&poll_, &QTimer::timeout, this, [this, id] {
            if (busy())
                poll_.start(750);
            else
                readCamera(id, false);
        });
        poll_.start(750);
    }
}

void CameraSetup::readCamera(const QString& id, bool loadForm)
{
    send("cameras/" + id, "GET", {}, {}, [this, id, loadForm](const auto& data, const auto& tag) {
        const auto row = data.object();
        if (row.value("id") != id || !validMediaId(row.value("point_id").toString()) || !strongRevision(tag))
            return fail("invalid_request");
        if (!loadForm && row.value("desired_revision").toVariant() != camera_.value("desired_revision")) {
            conflict_ = true;
            emit invalidatePlayback();
            return fail("revision_conflict");
        }
        acceptCamera(row, tag);
        if (loadForm)
            emit formLoaded();
    });
}

void CameraSetup::reload()
{
    if (busy() || retryPending())
        return;
    const auto point = camera_.value("point_id").toString();
    send("cameras", "GET", {}, {}, [this, point](const auto& data, const auto&) {
        if (!data.isArray())
            return fail("invalid_request");
        cameras_ = data.array().toVariantList();
        emit camerasChanged();
        for (const auto& value : std::as_const(cameras_)) {
            const auto row = value.toMap();
            if (!point.isEmpty() && row.value("point_id") == point) {
                select(row.value("id").toString());
                return;
            }
        }
        select({});
    });
}

void CameraSetup::discover()
{
    if (busy() || retryPending())
        return;
    devices_.clear();
    emit devicesChanged();
    clearInspection();
    send("onvif/discovery", "POST", {}, {}, [this](const auto& data, const auto&) {
        if (!data.isArray())
            return fail("invalid_request");
        devices_ = data.array().toVariantList();
        emit devicesChanged();
    });
}

void CameraSetup::clearInspection()
{
    if (!inspection_.isEmpty()) {
        inspection_.clear();
        emit inspectionChanged();
    }
}

void CameraSetup::inspect(int device, const QString& user, const QString& password)
{
    if (busy() || retryPending() || device < 0 || device >= devices_.size())
        return;
    clearInspection();
    send("onvif/profiles", "POST",
         {{"selection", devices_.at(device).toMap().value("selection").toString()},
          {"username", user},
          {"password", password}},
         {}, [this](const auto& data, const auto&) {
             const auto row = data.object();
             if (row.value("profiles").toArray().isEmpty() || row.value("selection").toString().isEmpty())
                 return fail("camera_incompatible_profiles");
             inspection_ = row.toVariantMap();
             emit inspectionChanged();
         });
}

void CameraSetup::save(const QString& name, const QString& mainUrl, const QString& secondaryUrl,
                       const QString& user, const QString& password, bool useProfiles, bool replace,
                       bool removeCredentials)
{
    if (busy() || retryPending() || conflict_)
        return;
    if (name.trimmed().isEmpty() || name.size() > 256 || !streamAddress(mainUrl) || !streamAddress(secondaryUrl) ||
        (user.isEmpty() && !password.isEmpty()))
        return fail("invalid_request");
    QJsonObject draft{{"name", name.trimmed()}, {"main_url", mainUrl}, {"secondary_url", secondaryUrl}};
    if (useProfiles) {
        const auto profiles = inspection_.value("profiles").toList();
        const auto has = [&profiles](const QString& url) {
            return std::any_of(profiles.begin(), profiles.end(),
                               [&url](const QVariant& p) { return p.toMap().value("url") == url; });
        };
        if (mainUrl == secondaryUrl || !has(mainUrl) || !has(secondaryUrl) ||
            inspection_.value("selection").toString().isEmpty())
            return fail("camera_incompatible_profiles");
        draft["onvif_selection"] = inspection_.value("selection").toString();
    }
    if (!user.isEmpty())
        draft["credentials"] = QJsonObject{{"username", user}, {"password", password}};
    else if (removeCredentials)
        draft["credentials"] = QJsonValue::Null;
    emit invalidatePlayback();
    if (replace) {
        if (camera_.isEmpty())
            return fail("invalid_request");
        draft["point_id"] = camera_.value("point_id").toString();
        draft["replace_device_id"] = camera_.value("id").toString();
    }
    if (replace || camera_.isEmpty()) {
        registration_ = draft;
        operationKey_ = QUuid::createUuid().toString(QUuid::WithoutBraces).toLatin1();
        retryRegistration();
    } else {
        const auto id = camera_.value("id").toString();
        send("cameras/" + id, "PUT", draft, etag_, [this, id](const auto& data, const auto& tag) {
            if (data.object().value("id") != id || !strongRevision(tag))
                return fail("invalid_request");
            acceptCamera(data.object(), tag);
            emit formLoaded();
        });
    }
}

void CameraSetup::retryRegistration()
{
    if (!retryPending() || busy())
        return;
    send("cameras", "POST", registration_, operationKey_, [this](const auto& data, const auto& tag) {
        const auto row = data.object();
        if (!validMediaId(row.value("id").toString()) || !validMediaId(row.value("point_id").toString()) ||
            !strongRevision(tag) ||
            (registration_.contains("point_id") && row.value("point_id") != registration_.value("point_id")))
            return fail("invalid_request");
        registration_ = {};
        operationKey_.clear();
        acceptCamera(row, tag);
        emit formLoaded();
        readCamera(row.value("id").toString(), false);
    });
}

void CameraSetup::diagnostics()
{
    if (camera_.isEmpty() || busy() || retryPending())
        return;
    send("cameras/" + camera_.value("id").toString() + "/stream-issues", "GET", {}, {},
         [this](const auto& data, const auto&) { issues_ = data.object().toVariantMap(); });
}

void CameraSetup::previous()
{
    if (camera_.isEmpty() || busy() || retryPending())
        return;
    emit invalidatePlayback();
    send("cameras/" + camera_.value("id").toString() + "/previous-recording", "GET", {}, {},
         [this](const auto& data, const auto&) {
             const auto row = data.object();
             const auto binding = row.value("binding_revision").toString();
             if (!binding.toULongLong() ||
                 binding.toULongLong() >= camera_.value("binding_revision").toULongLong())
                 return fail("media_unavailable");
             emit previousReady(row.value("interval").toObject().toVariantMap(), binding);
         });
}

void CameraSetup::verifyRevision()
{
    if (camera_.isEmpty() || busy() || retryPending() || conflict_)
        return;
    const auto id = camera_.value("id").toString();
    send("cameras/" + id, "GET", {}, {}, [this, id](const auto& data, const auto& tag) {
        const auto row = data.object();
        if (tag != etag_ || row.value("id") != id || row.value("state") != "applied" ||
            row.value("desired_revision") != row.value("applied_revision") ||
            row.value("point_id").toVariant() != camera_.value("point_id") ||
            row.value("binding_revision").toVariant() != camera_.value("binding_revision")) {
            conflict_ = true;
            emit invalidatePlayback();
            return fail("revision_conflict");
        }
        emit revisionVerified();
    });
}
} // namespace bacuri::vms::client
