#pragma once
#include "commands/window_context.hpp"
#include <QNetworkReply>
#include <QPointer>
#include <QUrl>
#include <memory>

class QTemporaryFile;

namespace bacuri::vms::client
{
class ExportJobs final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList rows READ rows NOTIFY changed FINAL)
  public:
    explicit ExportJobs(SiteAccess* workspace);
    Q_INVOKABLE QUrl suggestedFile() const;
    Q_INVOKABLE QString localPath(const QUrl& file) const
    {
        return file.toLocalFile();
    }
    Q_INVOKABLE QUrl fileUrl(const QString& path) const
    {
        return QUrl::fromLocalFile(path);
    }
    Q_INVOKABLE QString submit(const QString& point, const QString& start, const QString& end,
                               const QUrl& destination, const QString& alert);
    bool busy() const;
    QVariantList rows() const;
    Q_INVOKABLE void cancel(const QString& id);
    Q_INVOKABLE void retry(const QString& id);
  signals:
    void changed();
    void feedback(QString text);

  private:
    struct Job {
        QString id, site, point, name, profile, alert, start, end, actualStart, actualEnd, state, path, error;
        QVariant revision;
        qint64 received{}, total{-1};
        QPointer<QNetworkReply> reply;
    };
    bool allowed(const Job& job) const;
    void finish(const std::shared_ptr<Job>& job, const std::shared_ptr<QTemporaryFile>& file,
                const QString& error);
    void confirm(const std::shared_ptr<Job>& job, const std::shared_ptr<QTemporaryFile>& file);
    void next();
    void start(const std::shared_ptr<Job>& job);
    SiteAccess* workspace_;
    QList<std::shared_ptr<Job>> jobs_;
};
void installExportCommands(CommandRegistry&, ContextAccess, FeatureAccess<ExportJobs>);
} // namespace bacuri::vms::client
