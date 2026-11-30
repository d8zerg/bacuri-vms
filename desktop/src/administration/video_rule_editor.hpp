#pragma once

#include "site/pending_reply.hpp"
#include "site/site_access.hpp"

namespace bacuri::vms::client
{
class VideoRuleEditor : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantMap rule READ rule NOTIFY changed FINAL)
    Q_PROPERTY(QString revision READ revision NOTIFY changed FINAL)
    Q_PROPERTY(QVariantMap trial READ trial NOTIFY changed FINAL)
    Q_PROPERTY(bool dirty READ dirty NOTIFY changed FINAL)
    Q_PROPERTY(bool hasAction READ hasAction NOTIFY changed FINAL)
    Q_PROPERTY(bool canPublish READ canPublish NOTIFY changed FINAL)
    Q_PROPERTY(bool busy READ busy NOTIFY changed FINAL)
    Q_PROPERTY(bool conflict READ conflict NOTIFY changed FINAL)
    Q_PROPERTY(QString error READ error NOTIFY changed FINAL)
  public:
    using QObject::QObject;
    QVariantMap rule() const
    {
        return draft_.toVariantMap();
    }
    QString revision() const
    {
        return revision_;
    }
    QVariantMap trial() const
    {
        return trial_;
    }
    bool dirty() const
    {
        return draft_ != published_;
    }
    bool hasAction() const;
    bool canPublish() const;
    bool busy() const
    {
        return reply_.active();
    }
    bool conflict() const
    {
        return conflict_;
    }
    QString error() const
    {
        return error_;
    }
    Q_INVOKABLE void open(QObject* workspace, const QString& point);
    Q_INVOKABLE void reload();
    Q_INVOKABLE void edit(const QVariantMap& fields);
    Q_INVOKABLE void simulate(const QString& start, const QString& end);
    Q_INVOKABLE void save();

  signals:
    void changed();

  private:
    void request(const QByteArray& method, const QJsonObject& body = {});
    bool permitted() const;
    void checkAccess();
    void clear();
    QPointer<SiteAccess> workspace_;
    PendingReply reply_;
    QVariant accessRevision_;
    quint64 generation_{};
    QString point_, site_, revision_, error_;
    QJsonObject draft_, published_, localGeometry_;
    QVariantMap trial_;
    bool conflict_{};
};
} // namespace bacuri::vms::client
