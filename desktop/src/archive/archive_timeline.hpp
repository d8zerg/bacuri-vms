#pragma once
#include "archive/archive_query.hpp"
#include <QJsonObject>
#include <QSet>
#include <QTimer>

namespace bacuri::vms::client
{
class ArchiveTimeline : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList bands READ bands NOTIFY changed FINAL)
    Q_PROPERTY(QString error READ error NOTIFY changed FINAL)
  public:
    explicit ArchiveTimeline(QObject* parent = nullptr);
    ~ArchiveTimeline() override;
    Q_INVOKABLE void load(QObject* source, const QString& point, qint64 from, qint64 until);
    Q_INVOKABLE void clear();
    QVariantList bands() const
    {
        return bands_;
    }
    QString error() const
    {
        return error_;
    }
  signals:
    void changed();

  private:
    void cancelReads();
    void indexPage(QString at, qint64 pageEnd);
    void read(const QString& action, const QJsonObject& body, std::function<void(const QJsonDocument&)> accept);
    void addRange(const QVariantMap& row, const QString& kind);
    ArchiveQuery coverage_;
    QPointer<SiteAccess> site_;
    QList<QPointer<QNetworkReply>> requests_;
    QMetaObject::Connection rights_, points_, siteDestroyed_;
    QString point_, error_;
    QVariantList bands_;
    qint64 from_{}, until_{};
    QHash<QString, QSet<int>> occupied_;
    QHash<QString, qsizetype> lastBand_;
    QTimer publish_;
};
} // namespace bacuri::vms::client
