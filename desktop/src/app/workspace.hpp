#pragma once

#include "site/sign_in.hpp"
#include "site/site_access.hpp"
#include "commands/command_registry.hpp"
#include "app/palette_index.hpp"
#include "export/export_jobs.hpp"
#include "app/point_model.hpp"
#include "app/viewing_history.hpp"

#include <QQmlEngine>
#include <QPointer>
#include <QSet>
#include <QTimeZone>
#include <QWebSocket>
#include <QUrlQuery>
#include <QJsonObject>
#include <QVariantList>

namespace bacuri::vms::client
{
class Workspace : public SiteAccess
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Shared by the windows of the application")
    Q_PROPERTY(QStringList siteIds READ alertSites NOTIFY changed FINAL)
    Q_PROPERTY(QStringList alertSites READ alertSites NOTIFY changed FINAL)
    Q_PROPERTY(QStringList adminSites READ adminSites NOTIFY changed FINAL)
    Q_PROPERTY(ViewingHistory* viewing READ viewing CONSTANT FINAL)
    Q_PROPERTY(ExportJobs* exports READ exports CONSTANT FINAL)
    Q_PROPERTY(State state READ state NOTIFY changed FINAL)
    Q_PROPERTY(QString address READ address NOTIFY changed FINAL)
    Q_PROPERTY(QString serverLabel READ serverLabel NOTIFY changed FINAL)
    Q_PROPERTY(QString username READ username NOTIFY changed FINAL)
    Q_PROPERTY(QString userId READ userId NOTIFY changed FINAL)
    Q_PROPERTY(QString cause READ cause NOTIFY changed FINAL)
    Q_PROPERTY(QString failureMessage READ failureText NOTIFY messageChanged FINAL)
    Q_PROPERTY(bacuri::vms::client::PointModel* points READ points CONSTANT FINAL)
    Q_PROPERTY(bool sessionActions READ sessionActions CONSTANT FINAL)
    Q_PROPERTY(bool retrySignOut READ retrySignOut NOTIFY changed FINAL)
    Q_PROPERTY(bool signedIn READ signedIn NOTIFY changed FINAL)
    Q_PROPERTY(QVariantList monitorLayouts READ monitorLayouts NOTIFY layoutsChanged FINAL)

  public:
    enum State { Disconnected, Authorizing, Loading, Ready, Failed, SigningOut };
    Q_ENUM(State)
    explicit Workspace(SignInOptions options = {}, QObject* parent = nullptr);
    State state() const
    {
        return state_;
    }
    QString address() const
    {
        return options_.site.toString();
    }
    const SignInOptions& siteOptions() const { return options_; }
    QString serverLabel() const { return options_.site.authority(); }
    QString username() const { return session_.username; }
    QString userId() const
    {
        return session_.user_id;
    }
    QString cause() const
    {
        return cause_;
    }
    PointModel* points()
    {
        return &points_;
    }
    bool signedIn() const override
    {
        return !session_.token.isEmpty();
    }
    bool sessionActions() const override
    {
        return true;
    }
    bool ready() const override
    {
        return state_ == Ready;
    }
    bool signingOut() const override
    {
        return state_ == SigningOut;
    }
    QVariantMap point(const QString& id) const override
    {
        return points_.lookup(id);
    }
    Q_INVOKABLE QString describeError(const QString& code) const override
    {
        return errorMessage(code);
    }
    bool retrySignOut() const
    {
        return retry_sign_out_;
    }
    Q_INVOKABLE void signIn(const QString& address);
    Q_INVOKABLE virtual void refresh();
    Q_INVOKABLE void signOut();
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void refreshLayouts();
    QVariantList monitorLayouts() const;
    QNetworkReply* changeLayout(const QString& site, const QString& id, const QByteArray& method,
                                const QJsonObject& body, const QByteArray& condition = {});
    void loadLayouts(const QString& site, bool refresh = false);
    bool loadingLayouts() const { return !layoutReads_.isEmpty(); }
    QString failureText() const;
    ViewingHistory* viewing() { return &viewing_; }
    ExportJobs* exports()
    {
        return &exports_;
    }
    const PaletteIndex& index() const
    {
        return index_;
    }
    CommandRegistry* registry()
    {
        return &registry_;
    }
    QStringList adminSites() const override;
    QStringList alertSites() const;
    Q_INVOKABLE QString alertTime(const QString& site, const QString& instant) const;
    Q_INVOKABLE QVariantList alertFeed(const QString& site) const;
    Q_INVOKABLE void watchAlerts(const QString& site);
    Q_INVOKABLE QString alertFeedState(const QString& site) const;
    QNetworkReply* uploadMapChunk(const QString& site, const QString& source, qint64 offset,
                                  const QByteArray& bytes) override;
    QNetworkReply* mapRequest(const QString& site, const QString& path) override;
    SiteProxy* mapTiles(const QString& site, const QString& revision, QObject* owner) override;
    QNetworkReply* alertRequest(const QString& site, const QString& path, const QByteArray& method,
                                const QJsonObject& body, const QByteArray& key) override;
    Q_INVOKABLE QString siteTimeZone(const QString& site) const;
    Q_INVOKABLE QString adminNode(const QString& site) const;
    QNetworkReply* inventoryRequest(const QString& site, const QString& path, const QByteArray& method,
                                    const QJsonObject& body = {}, const QByteArray& condition = {}) override;
    QNetworkReply* caseRequest(const QString& site, const QString& id, const QByteArray& action,
                               const QJsonObject& body = {}) override;
    QVariantMap siteRole(const QString& pointId) const;
    void publishKeymap(const QString& pointId, const QVariantMap& overrides);
    Q_INVOKABLE bool supportsCapability(const QString& site, const QString& capability) const;
    QString profileForSite(const QString& site) const;
    QString profile(const QString& pointId) const override;
    QString exportOwner() const override;
    quint64 accessGeneration() const override
    {
        return indexGeneration_;
    }
    QTimeZone timeZone(const QString& pointId) const override;
    static QString errorMessage(const QString& code);
    virtual void loadCommandObjects();
    void setCaseIndex(const QString& site, const QVariantList& cases);
    QNetworkReply* readMedia(const QString& session, const QString& part = {}) override;
    void releaseMedia(const QString& session) override;
    QNetworkReply* offerMedia(const QString& session, const QByteArray& sdp) override;
    QNetworkReply* listPoints(const QString& site) override;
    QNetworkReply* pointRequest(const QString& pointId, const QString& action, const QUrlQuery& query,
                                const QJsonObject& body = {}, const QByteArray& requestKey = {}) override;

  signals:
    void authenticated(QString origin);
    void changed();
    void leavingReady();
    void layoutsChanged();
    void commandObjectsChanged();
    void commandIndexFailed(QString message);
    void messageChanged();

  protected:
    void setCommandObjects(QVariantList objects);
    void update(State state, const QString& cause = {});

  private:
    ViewingHistory viewing_{this};
    PaletteIndex index_;
    CommandRegistry registry_{this};
    ExportJobs exports_{this};
    void clearCommandObjects();
    void readSession(bool background);
    void fetchSite();
    QTimer accessPoll_;
    void loadAlerts(const QString& site);
    void followAlerts(const QString& site);
    void reconnectAlerts(const QString& site);
    void reindexAlerts(const QString& site);
    void resetAlertScope(const QString& site);
    struct AlertFeed {
        QString cursor, state;
        QStringList ids;
        QHash<QString, QJsonObject> rows;
    };
    QHash<QString, AlertFeed> alerts_;
    QNetworkReply* sendSiteRequest(const QString& site, const QString& path, const QByteArray& method,
                                   const QJsonObject& body, const QByteArray& header, const QByteArray& value);
    QVariantMap indexRow(const QString& site, const QString& kind, const QJsonObject& row) const;
    QSet<QString> loaded_;
    QHash<QString, QNetworkReply*> layoutReads_;
    QHash<QString, QWebSocket*> feeds_;
    quint64 indexGeneration_{};

    QSet<QNetworkReply*> index_requests_;
    QNetworkRequest request(const QString& path) const;
    void observeAccess(QNetworkReply* reply);
    SignInOptions options_;
    State state_{Disconnected};
    QString cause_;
    DesktopSession session_;
    PointModel points_;
    QStringList sites_;
    QVariantList received_;
    bool retry_sign_out_{};
    QPointer<SignIn> sign_in_;
    QPointer<QNetworkReply> pending_;
    QNetworkAccessManager network_;
};

} // namespace bacuri::vms::client
