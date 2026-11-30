#pragma once
#include "site/pending_reply.hpp"

#include "site/site_access.hpp"
#include <QDateTime>
#include <QPointer>

namespace bacuri::vms::client
{
class ArchiveQuery final : public QObject
{
    Q_OBJECT
  public:
    void start(SiteAccess& site, const QString& point, QDateTime start, QDateTime end);
    void cancel();
    static QVariantList playable(const QVariantList& rows);

  signals:
    void complete(QVariantList rows);
    void failed(QString message);

  private:
    void page();
    QPointer<SiteAccess> site_;
    PendingReply reply_;
    QString point_, cursor_;
    qint64 nextUs_{};
    QDateTime start_, end_, pageEnd_;
    QVariantList rows_;
    QVariant revision_;
};
} // namespace bacuri::vms::client
