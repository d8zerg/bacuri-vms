#pragma once
#include "commands/window_context.hpp"
#include <QJsonArray>
#include <QNetworkReply>
#include <QPointer>
#include <QUrl>
#include <memory>

class QTemporaryFile;
class QFile;

namespace bacuri::vms::client
{
class ExportJobs final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList rows READ rows NOTIFY changed FINAL)
    Q_PROPERTY(bool paused READ paused WRITE setPaused NOTIFY changed FINAL)
    Q_PROPERTY(QString storageError READ storageError NOTIFY changed FINAL)
  public:
    explicit ExportJobs(SiteAccess* workspace);
    ~ExportJobs() override;
    Q_INVOKABLE QUrl suggestedFile() const;
    Q_INVOKABLE QUrl suggestedFolder() const;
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
    Q_INVOKABLE QString submitGroup(const QStringList& points, const QString& start, const QString& end,
                                    const QUrl& directory);
    Q_INVOKABLE QString submitCase(const QString& site, const QVariantMap& savedCase, const QString& mode,
                                   const QString& reason, bool audio, const QUrl& destination);
    bool paused() const { return paused_; }
    void setPaused(bool paused);
    QString storageError() const { return storageError_; }
    bool busy() const;
    QVariantList rows() const;
    Q_INVOKABLE void cancel(const QString& id);
    Q_INVOKABLE void retry(const QString& id);
  signals:
    void changed();
    void feedback(QString text);

  private:
    struct Job {
        QString id, group, site, point, name, profile, alert, start, end, actualStart, actualEnd, state, path,
            error, staging, digest;
        QVariant revision;
        QString caseId;
        QJsonObject release, pointRevisions;
        QJsonArray materials;
        qint64 received{}, total{-1};
        QPointer<QNetworkReply> reply;
    };
    bool allowed(const Job& job) const;
    QString prepare(Job& job, const QString& point, const QString& start, const QString& end,
                    const QUrl& destination, const QString& alert);
    QString enqueue(const QList<std::shared_ptr<Job>>& jobs);
    void refresh();
    bool restore(const QString& owner);
    bool save();
    void interrupt();
    void finish(const std::shared_ptr<Job>& job, const std::shared_ptr<QTemporaryFile>& file,
                const QString& error);
    void confirm(const std::shared_ptr<Job>& job, const std::shared_ptr<QTemporaryFile>& file);
    void confirmPoints(const std::shared_ptr<Job>& job, const std::shared_ptr<QTemporaryFile>& file);
    void next();
    void start(const std::shared_ptr<Job>& job);
    SiteAccess* workspace_;
    QList<std::shared_ptr<Job>> jobs_;
    QString owner_, journal_, storageError_;
    std::unique_ptr<QFile> lock_;
    bool paused_{}, updating_{};
};
void installExportCommands(CommandRegistry&, ContextAccess, FeatureAccess<ExportJobs>);
} // namespace bacuri::vms::client
