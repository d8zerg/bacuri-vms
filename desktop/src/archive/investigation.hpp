#pragma once

#include "archive/archive_query.hpp"
#include <QElapsedTimer>
#include <QTimer>

namespace bacuri::vms::client
{
class InvestigationTrack : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList rows READ rows NOTIFY changed FINAL)
    Q_PROPERTY(QVariantList coverage READ coverage NOTIFY changed FINAL)
    Q_PROPERTY(QVariantList hits READ hits NOTIFY changed FINAL)
    Q_PROPERTY(bool hasMore READ hasMore NOTIFY changed FINAL)
    Q_PROPERTY(bool searching READ searching NOTIFY changed FINAL)
    Q_PROPERTY(QString error READ error NOTIFY changed FINAL)
  public:
    explicit InvestigationTrack(QObject* parent = nullptr);
    ~InvestigationTrack() override;
    Q_INVOKABLE void load(QObject* source, const QString& id, const QVariantMap& options);
    Q_INVOKABLE void more();
    Q_INVOKABLE QVariantMap recordingAt(qint64 utcMs) const;
    Q_INVOKABLE qint64 adjacentFrame(qint64 utcMs, int direction) const;
    QVariantList rows() const
    {
        return rows_;
    }
    QVariantList coverage() const
    {
        return coverage_;
    }
    QVariantList hits() const
    {
        return hits_;
    }
    bool hasMore() const
    {
        return !next_.isEmpty();
    }
    bool searching() const
    {
        return reply_ || catalogPending_;
    }
    QString error() const
    {
        return error_;
    }
  signals:
    void changed();

  private:
    void clear();
    ArchiveQuery catalog_;
    QPointer<SiteAccess> site_;
    QPointer<QNetworkReply> reply_;
    QMetaObject::Connection access_, points_, siteDestroyed_;
    QVariantList rows_, recordings_, coverage_, hits_;
    QList<qint64> frames_;
    QJsonObject query_;
    QString point_, next_, error_;
    bool catalogPending_{}, expandedCatalog_{};
};

class InvestigationClock : public QObject
{
    Q_OBJECT
    Q_PROPERTY(qint64 position READ position NOTIFY changed FINAL)
    Q_PROPERTY(bool playing READ playing WRITE setPlaying NOTIFY changed FINAL)
    Q_PROPERTY(bool previewing READ previewing NOTIFY changed FINAL)
    Q_PROPERTY(double rate READ rate WRITE setRate NOTIFY changed FINAL)
  public:
    explicit InvestigationClock(QObject* parent = nullptr);
    qint64 position() const;
    bool playing() const
    {
        return timer_.isActive();
    }
    bool previewing() const
    {
        return previewing_;
    }
    double rate() const
    {
        return rate_;
    }
    void setPlaying(bool value);
    void setRate(double value);
    Q_INVOKABLE void setRange(qint64 start, qint64 end);
    Q_INVOKABLE void seek(qint64 utcMs);
    Q_INVOKABLE void preview(qint64 utcMs);
  signals:
    void changed();
    void synchronize(bool exact);

  private:
    void publish();
    QElapsedTimer running_;
    QTimer timer_;
    qint64 from_{}, end_{}, origin_{};
    double rate_{1};
    bool previewing_{};
};
} // namespace bacuri::vms::client
