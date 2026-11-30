#pragma once

#include <QJsonObject>
#include <QNetworkReply>
#include <QTimeZone>
#include <QUrlQuery>
#include <QVariantMap>
#include <functional>

namespace bacuri::vms::client
{
// Leave at most one extra byte in Qt's read buffer to detect an oversized chunked response.
void boundReply(QNetworkReply* reply, qint64 limit);
bool validMediaId(const QString& id);
bool fitsText(QStringView text, std::size_t limit);

class SiteProxy;
class SiteAccess : public QObject
{
    Q_OBJECT
  public:
    using QObject::QObject;
    virtual bool signedIn() const = 0;
    virtual bool ready() const = 0;
    virtual bool signingOut() const = 0;
    virtual bool sessionActions() const = 0;
    virtual QStringList adminSites() const = 0;
    virtual QVariantMap point(const QString& id) const = 0;
    virtual QString profile(const QString& id) const = 0;
    virtual QString exportOwner() const
    {
        return {};
    }
    virtual QTimeZone timeZone(const QString& id) const = 0;
    virtual quint64 accessGeneration() const = 0;
    virtual QNetworkReply* listPoints(const QString& site) = 0;
    virtual QNetworkReply* caseRequest(const QString&, const QString&, const QByteArray&, const QJsonObject& = {})
    {
        return nullptr;
    }
    bool openMediaSession(const QString& point, const QJsonObject& selection,
                         std::function<void(QNetworkReply*)> finished);
    virtual QNetworkReply* pointRequest(const QString& id, const QString& action, const QUrlQuery& query,
                                        const QJsonObject& body = {}, const QByteArray& requestKey = {}) = 0;
    virtual QNetworkReply* inventoryRequest(const QString& site, const QString& path, const QByteArray& method,
                                            const QJsonObject& body = {}, const QByteArray& condition = {}) = 0;
    virtual QNetworkReply* alertRequest(const QString& site, const QString& path, const QByteArray& method,
                                        const QJsonObject& body, const QByteArray& key) = 0;
    virtual QNetworkReply* mapRequest(const QString& site, const QString& path) = 0;
    virtual QNetworkReply* uploadMapChunk(const QString& site, const QString& source, qint64 offset,
                                          const QByteArray& bytes) = 0;
    virtual SiteProxy* mapTiles(const QString& site, const QString& revision, QObject* owner) = 0;
    virtual QNetworkReply* readMedia(const QString& session, const QString& part = {}) = 0;
    virtual void releaseMedia(const QString& session) = 0;
    virtual QNetworkReply* offerMedia(const QString& session, const QByteArray& sdp) = 0;
    virtual QString describeError(const QString& code) const = 0;
    QString actionFailure(QNetworkReply* reply, QString* cause = nullptr) const;

  signals:
    void accessChanged();
    void pointsChanged();
    void alertSnapshotChanged(QString site);
    void alertScopeInvalidated(QString site);
};
} // namespace bacuri::vms::client
