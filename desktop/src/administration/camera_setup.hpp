#pragma once
#include "site/site_access.hpp"
#include <QJsonDocument>
#include <QPointer>
#include <QTimer>
#include <functional>

namespace bacuri::vms::client
{
class CameraSetup : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList cameras READ cameras NOTIFY camerasChanged FINAL)
    Q_PROPERTY(QVariantList devices READ devices NOTIFY devicesChanged FINAL)
    Q_PROPERTY(QVariantMap inspection READ inspection NOTIFY inspectionChanged FINAL)
    Q_PROPERTY(QVariantMap camera READ camera NOTIFY changed FINAL)
    Q_PROPERTY(QVariantMap issues READ issues NOTIFY changed FINAL)
    Q_PROPERTY(QString cause READ cause NOTIFY changed FINAL)
    Q_PROPERTY(bool busy READ busy NOTIFY changed FINAL)
    Q_PROPERTY(bool retryPending READ retryPending NOTIFY changed FINAL)
    Q_PROPERTY(bool conflict READ conflict NOTIFY changed FINAL)
  public:
    using QObject::QObject;
    ~CameraSetup() override;
    QVariantList cameras() const
    {
        return cameras_;
    }
    QVariantList devices() const
    {
        return devices_;
    }
    QVariantMap inspection() const
    {
        return inspection_;
    }
    QVariantMap camera() const
    {
        return camera_;
    }
    QVariantMap issues() const
    {
        return issues_;
    }
    QString cause() const
    {
        return cause_;
    }
    bool busy() const
    {
        return !pending_.isNull();
    }
    bool retryPending() const
    {
        return !operationKey_.isEmpty();
    }
    bool conflict() const
    {
        return conflict_;
    }
    Q_INVOKABLE void attach(QObject* workspace, const QString& site);
    Q_INVOKABLE void select(const QString& camera);
    Q_INVOKABLE void reload();
    Q_INVOKABLE void discover();
    Q_INVOKABLE void inspect(int device, const QString& username, const QString& password);
    Q_INVOKABLE void clearInspection();
    Q_INVOKABLE void save(const QString& name, const QString& mainUrl, const QString& secondaryUrl,
                          const QString& username, const QString& password, bool useProfiles, bool replace,
                          bool removeCredentials);
    Q_INVOKABLE void retryRegistration();
    Q_INVOKABLE void diagnostics();
    Q_INVOKABLE void previous();
    Q_INVOKABLE void verifyRevision();
  signals:
    void changed();
    void camerasChanged();
    void devicesChanged();
    void inspectionChanged();
    void formLoaded();
    void invalidatePlayback();
    void previousReady(QVariantMap interval, QString binding);
    void revisionVerified();

  private:
    using Result = std::function<void(const QJsonDocument&, const QByteArray&)>;
    void send(const QString& path, const QByteArray& method, const QJsonObject& body, const QByteArray& condition,
              Result result);
    void loadCameras();
    void readCamera(const QString& id, bool loadForm);
    void acceptCamera(const QJsonObject& row, const QByteArray& etag);
    void clearCamera();
    void fail(const QString& cause);
    QPointer<SiteAccess> workspace_;
    QPointer<QNetworkReply> pending_;
    QMetaObject::Connection access_;
    QTimer poll_;
    QVariantList cameras_, devices_;
    QVariantMap camera_, inspection_, issues_;
    QString site_, cause_;
    QByteArray etag_, operationKey_;
    QJsonObject registration_;
    bool conflict_{};
};
} // namespace bacuri::vms::client
