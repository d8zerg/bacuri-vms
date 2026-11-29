#pragma once
#include "site/site_access.hpp"
#include <QJsonDocument>
#include <QPointer>
#include <functional>

namespace bacuri::vms::client
{
class SiteAdministration : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantMap data READ data NOTIFY changed FINAL)
    Q_PROPERTY(QString cause READ cause NOTIFY changed FINAL)
    Q_PROPERTY(bool busy READ busy NOTIFY changed FINAL)
    Q_PROPERTY(bool editable READ editable NOTIFY changed FINAL)
  public:
    using QObject::QObject;
    ~SiteAdministration() override;
    QVariantMap data() const
    {
        return data_;
    }
    QString cause() const
    {
        return cause_;
    }
    bool busy() const
    {
        return !reply_.isNull();
    }
    bool editable() const
    {
        return !busy() && loaded_;
    }
    Q_INVOKABLE void open(QObject* workspace, const QString& site, const QString& section, const QString& node);
    Q_INVOKABLE void reload();
    Q_INVOKABLE void save(const QString& operation, const QString& id, const QVariantMap& fields);
    Q_INVOKABLE void searchAudit(const QString& actor, const QString& from, const QString& until);
    Q_INVOKABLE double projectedDays(int days, int reserve) const;
    Q_INVOKABLE QVariantList retentionImpact(int days) const;
    Q_INVOKABLE void probe(const QString& action);
    Q_INVOKABLE void previewNode(const QVariantMap& selection);
  signals:
    void changed();
    void loaded();
    void saved(const QString& operation, const QString& id);

  private:
    void cancel();
    void fail(const QString& cause);
    void readNext();
    void request(const QString& path, const QByteArray& method, const QJsonObject& body,
                 const QByteArray& condition, std::function<void(const QJsonDocument&)> done);
    QPointer<SiteAccess> workspace_;
    QPointer<QNetworkReply> reply_;
    QString site_, section_, nodePath_, cause_, revision_;
    QVariantMap data_, staged_, nodeSelection_;
    QStringList reads_;
    bool loaded_{};
};
} // namespace bacuri::vms::client
