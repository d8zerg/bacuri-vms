#pragma once
#include "site/pending_reply.hpp"
#include "site/site_access.hpp"
#include <QPointer>
#include <functional>

namespace bacuri::vms::client
{
class AlertWork : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantMap card READ card NOTIFY changed FINAL)
    Q_PROPERTY(QString alert READ alert NOTIFY changed FINAL)
    Q_PROPERTY(bool busy READ busy NOTIFY changed FINAL)
    Q_PROPERTY(QString cause READ cause NOTIFY changed FINAL)
    Q_PROPERTY(bool retryPending READ retryPending NOTIFY changed FINAL)
    Q_PROPERTY(QString token READ token NOTIFY changed FINAL)
    Q_PROPERTY(QVariantList journal READ journal NOTIFY journalChanged FINAL)
    Q_PROPERTY(bool more READ more NOTIFY journalChanged FINAL)
    Q_PROPERTY(bool searching READ searching NOTIFY journalChanged FINAL)
    Q_PROPERTY(QString journalError READ journalError NOTIFY journalChanged FINAL)
  public:
    using QObject::QObject;
    QVariantMap card() const
    {
        return card_;
    }
    QString alert() const
    {
        return alert_;
    }
    bool busy() const
    {
        return job_.active();
    }
    bool retryPending() const
    {
        return pending_.contains(alert_);
    }
    QString cause() const
    {
        return cause_;
    }
    QString token() const
    {
        return token_;
    }
    QVariantList journal() const
    {
        return journal_;
    }
    bool more() const
    {
        return !cursor_.isEmpty();
    }
    bool searching() const
    {
        return search_.active();
    }
    QString journalError() const
    {
        return journalError_;
    }
    Q_INVOKABLE void attach(QObject* workspace, const QString& site);
    Q_INVOKABLE void select(const QString& id);
    Q_INVOKABLE void dismiss();
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void apply(const QString& action, const QString& reason, int version,
                           const QString& recipient = {});
    Q_INVOKABLE void readTaskQueue(const QString& task, const QString& after, const QString& skipped);
    Q_INVOKABLE void retry();
    Q_INVOKABLE void issue(const QString& service, const QString& action, int seconds);
    Q_INVOKABLE void revoke(const QString& id);
    Q_INVOKABLE void conceal();
    Q_INVOKABLE void archive();
    Q_INVOKABLE void exportInterval();
    Q_INVOKABLE void archiveForPoint(const QString& id, const QString& expectedPoint);
    Q_INVOKABLE void find(const QString& query, const QString& alertId);
    Q_INVOKABLE void next();
  signals:
    void changed();
    void journalChanged();
    void actionDone(QString action);
    void taskQueueReady(QString after, qint64 count, QVariantMap critical);
    void exportReady(QString point, QVariantMap interval, QString alert);
    void archiveReady(QString point, QVariantMap interval, QString at);
    void archiveStatus(QString state, QString reason);
    void invalidated();

  private:
    using Completion = std::function<void(const QJsonObject&)>;
    void loadCard();
    void command();
    void request(const QString& path, const QByteArray& method, const QJsonObject& body, const QByteArray& key,
                 Completion done);
    void loadArchive(const QString& id, const QString& expectedPoint, bool exporting);
    void searchPage();
    void clear();
    struct Command {
        QJsonObject body;
        QByteArray key;
    };
    QHash<QString, Command> pending_;
    QPointer<SiteAccess> site_;
    QString scope_, alert_, cause_, token_, query_, filter_, cursor_, journalError_;
    QVariantMap card_;
    QVariantList journal_;
    PendingReply job_, search_;
    bool refreshNeeded_{};
};
} // namespace bacuri::vms::client
