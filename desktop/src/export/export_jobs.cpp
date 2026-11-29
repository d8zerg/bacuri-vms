#include "export/export_jobs.hpp"
#include "commands/command_time.hpp"
#include "export/fragment_manifest.hpp"
#include "site/utc_time.hpp"
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QUuid>
#include <cerrno>
#ifdef Q_OS_LINUX
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>
#endif

namespace bacuri::vms::client
{
namespace
{
// Selection contains at most 256 MiB of media plus the manifest, signature and tar padding.
constexpr qint64 packageLimit = (256 + 4 + 1) * 1024 * 1024;
QString label(const char* text)
{
    return QCoreApplication::translate("Shell", text);
}
QString writeFailure(const QFileDevice& file)
{
    if (file.error() == QFileDevice::ResourceError || errno == ENOSPC)
        return label("There is not enough space at the destination.");
    return label("Could not save the file.");
}
bool exists(const QString& path)
{
    const QFileInfo info(path);
    return info.exists() || info.isSymLink();
}
bool flush(QTemporaryFile& file)
{
    if (!file.flush())
        return false;
#ifdef Q_OS_LINUX
    return ::fsync(file.handle()) == 0;
#else
    return true;
#endif
}
bool publish(QTemporaryFile& file, const QString& path)
{
#ifdef Q_OS_LINUX
    const auto source = QFile::encodeName(file.fileName()), destination = QFile::encodeName(path);
    if (::renameat2(AT_FDCWD, source.constData(), AT_FDCWD, destination.constData(), RENAME_NOREPLACE) != 0)
        return false;
#else
    if (!file.rename(path))
        return false;
#endif
    file.setAutoRemove(false);
    return true;
}
} // namespace
ExportJobs::ExportJobs(SiteAccess* workspace) : QObject(workspace), workspace_(workspace)
{
    const auto refresh = [this] {
        if (!workspace_->signedIn() || workspace_->signingOut()) {
            const auto jobs = std::exchange(jobs_, {});
            for (const auto& job : jobs) {
                job->state = "cancelled";
                if (job->reply)
                    job->reply->abort();
            }
            emit changed();
        } else if (workspace_->ready()) {
            for (const auto& job : std::as_const(jobs_))
                if ((job->state == "running" || job->state == "queued") && !allowed(*job)) {
                    job->error = workspace_->describeError("forbidden");
                    cancel(job->id);
                }
            next();
        }
    };
    connect(workspace, &SiteAccess::accessChanged, this, refresh);
    connect(workspace, &SiteAccess::pointsChanged, this, refresh);
}
bool ExportJobs::allowed(const Job& job) const
{
    const auto p = workspace_->point(job.point);
    return workspace_->signedIn() && !workspace_->signingOut() && workspace_->profile(job.point) == job.profile &&
           p.value("site_id") == job.site && p.value("can_export").toBool() &&
           p.value("access_revision") == job.revision;
}
bool ExportJobs::busy() const
{
    return std::ranges::any_of(jobs_, [](const auto& j) { return j->state == "queued" || j->state == "running"; });
}
QVariantList ExportJobs::rows() const
{
    QVariantList result;
    for (const auto& j : jobs_)
        result.append(QVariantMap{{"id", j->id},
                                  {"point", j->name},
                                  {"start", j->start},
                                  {"end", j->end},
                                  {"actualStart", j->actualStart},
                                  {"actualEnd", j->actualEnd},
                                  {"state", j->state},
                                  {"received", j->received},
                                  {"total", j->total},
                                  {"path", j->path},
                                  {"error", j->error},
                                  {"canRetry", !j->reply && allowed(*j)}});
    return result;
}
QUrl ExportJobs::suggestedFile() const
{
    const auto dir = qEnvironmentVariable("BACURI_EXPORT_DIRECTORY",
                                          QStandardPaths::writableLocation(QStandardPaths::DownloadLocation));
    if (dir.isEmpty())
        return {};
    return QUrl::fromLocalFile(
        QDir(dir).absoluteFilePath("Bacuri-" + QUuid::createUuid().toString(QUuid::Id128).left(12) + ".tar"));
}
QString ExportJobs::submit(const QString& point, const QString& startTime, const QString& endTime,
                           const QUrl& destination, const QString& alert)
{
    const auto range =
        commandInterval(startTime + "/" + endTime, workspace_->timeZone(point), QDateTime::currentDateTimeUtc());
    auto j = std::make_shared<Job>();
    j->start = startTime.endsWith('Z') ? startTime : range.start.toString(Qt::ISODateWithMs);
    j->end = endTime.endsWith('Z') ? endTime : range.end.toString(Qt::ISODateWithMs);
    const auto begin = micros(j->start), end = micros(j->end);
    if (!begin || !end || *end <= *begin)
        return label("The end must be later than the start.");
    if (*end - *begin > 3600000000LL)
        return label("Select an interval of up to one hour.");
    const auto p = workspace_->point(point);
    j->id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    j->site = p.value("site_id").toString();
    j->point = point;
    j->name = p.value("name").toString();
    j->profile = workspace_->profile(point);
    j->revision = p.value("access_revision");
    j->alert = alert;
    j->path = destination.toLocalFile();
    if (!workspace_->ready() || !allowed(*j) || (!alert.isEmpty() && !validMediaId(alert)))
        return label("This action is unavailable.");
    if (!destination.isLocalFile() || !QDir::isAbsolutePath(j->path) || QFileInfo(j->path).fileName().isEmpty())
        return label("Choose a destination file.");
    j->state = "queued";
    jobs_.append(j);
    next();
    return {};
}
void ExportJobs::cancel(const QString& id)
{
    for (const auto& j : jobs_)
        if (j->id == id && (j->state == "queued" || j->state == "running")) {
            j->state = "cancelled";
            if (j->reply)
                j->reply->abort();
            emit changed();
            return;
        }
}
void ExportJobs::retry(const QString& id)
{
    for (const auto& j : jobs_)
        if (j->id == id && !j->reply && (j->state == "failed" || j->state == "cancelled") && allowed(*j)) {
            j->state = "queued";
            j->error.clear();
            j->received = 0;
            j->total = -1;
            next();
            return;
        }
}
void ExportJobs::next()
{
    if (workspace_->ready() && !std::ranges::any_of(jobs_, [](const auto& j) { return !j->reply.isNull(); })) {
        for (const auto& j : jobs_)
            if (j->state == "queued") {
                if (!allowed(*j)) {
                    j->state = "cancelled";
                    continue;
                }
                start(j);
                break;
            }
    }
    emit changed();
}
void ExportJobs::start(const std::shared_ptr<Job>& j)
{
    auto fail = [this, &j](const QString& message) {
        j->state = "failed";
        j->error = message;
        emit feedback(message);
        QMetaObject::invokeMethod(this, &ExportJobs::next, Qt::QueuedConnection);
    };
    if (exists(j->path)) {
        fail(label("The destination file already exists."));
        return;
    }
    const auto dir = QFileInfo(j->path).absoluteDir();
    auto file = std::make_shared<QTemporaryFile>(dir.filePath(".bacuri-export-XXXXXX"));
    if (!QDir().mkpath(dir.path()) || !file->open()) {
        fail(writeFailure(*file));
        return;
    }
    QJsonObject body{{"mode", "selection"}, {"interval", QJsonObject{{"start", j->start}, {"end", j->end}}}};
    if (!j->alert.isEmpty())
        body["alert_id"] = j->alert;
    auto* reply = workspace_->pointRequest(j->point, "exports", {}, body);
    if (!reply) {
        fail(label("This action is unavailable."));
        return;
    }
    j->state = "running";
    j->reply = reply;
    reply->setReadBufferSize(256 * 1024);
    auto drain = [this, reply, file, j] {
        if (j->state != "running" || !j->error.isEmpty())
            return;
        if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200) {
            if (reply->bytesAvailable() > 65536)
                reply->abort();
            return;
        }
        const auto size = reply->header(QNetworkRequest::ContentLengthHeader).toLongLong();
        while (reply->bytesAvailable() > 0) {
            const bool first = file->pos() == 0;
            const auto bytes = reply->read(64 * 1024);
            if (size > packageLimit || file->pos() + bytes.size() > packageLimit)
                j->error = label("The export exceeds the size limit.");
            else if (bytes.isEmpty() || file->write(bytes) != bytes.size())
                j->error = writeFailure(*file);
            if (!j->error.isEmpty()) {
                if (!reply->isFinished())
                    reply->abort();
                break;
            }
            if (first) {
                j->total = size;
                j->received = file->pos();
                emit changed();
                if (j->state != "running")
                    return;
            }
        }
    };
    connect(reply, &QIODevice::readyRead, this, drain);
    connect(reply, &QNetworkReply::downloadProgress, this, [this, j](qint64 received, qint64 total) {
        j->received = received;
        j->total = total;
        emit changed();
    });
    connect(reply, &QNetworkReply::finished, this, [this, j, reply, file, drain] {
        reply->deleteLater();
        if (j->state == "running" && allowed(*j) && reply->error() == QNetworkReply::NoError)
            drain();
        const auto size = reply->header(QNetworkRequest::ContentLengthHeader).toLongLong();
        if (j->state == "running" && allowed(*j) && j->error.isEmpty() &&
            reply->error() == QNetworkReply::NoError &&
            reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200 &&
            reply->header(QNetworkRequest::ContentTypeHeader).toString().section(';', 0, 0) ==
                "application/x-tar" &&
            size > 0 && file->pos() == size) {
            if (!flush(*file))
                j->error = writeFailure(*file);
            else if (auto bounds =
                         recordedBounds(*file, j->site, j->point, j->alert, *micros(j->start), *micros(j->end))) {
                j->actualStart = bounds->start;
                j->actualEnd = bounds->end;
                confirm(j, file);
                return;
            }
        }
        finish(j, file, j->error.isEmpty() ? workspace_->actionFailure(reply) : j->error);
    });
}

void ExportJobs::confirm(const std::shared_ptr<Job>& j, const std::shared_ptr<QTemporaryFile>& file)
{
    // Qt can already have buffered the last bytes when the site revokes the original grant.
    auto* reply = workspace_->listPoints(j->site);
    j->reply = reply;
    connect(reply, &QNetworkReply::finished, this, [this, j, file, reply] {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            finish(j, file, workspace_->actionFailure(reply));
            return;
        }
        const auto points = QJsonDocument::fromJson(reply->readAll()).array();
        const bool permitted = std::ranges::any_of(points, [&](const QJsonValue& value) {
            const auto point = value.toObject();
            return point.value("id") == j->point && point.value("can_export").toBool() &&
                   point.value("access_revision").toVariant() == j->revision;
        });
        if (!permitted || !allowed(*j)) {
            finish(j, file, workspace_->describeError("forbidden"));
        } else if (j->state == "running" && !publish(*file, j->path)) {
            finish(j, file,
                   exists(j->path) ? label("The destination file already exists.")
                                   : label("Could not save the file."));
        } else {
            finish(j, file, {});
        }
    });
}

void ExportJobs::finish(const std::shared_ptr<Job>& j, const std::shared_ptr<QTemporaryFile>& file,
                        const QString& error)
{
    j->reply.clear();
    if (j->state == "running") {
        j->state = error.isEmpty() ? "complete" : "failed";
        j->error = error;
        emit feedback(error.isEmpty() ? label("Saved to %1").arg(j->path) : error);
    }
    if (j->state != "complete") {
        j->actualStart.clear();
        j->actualEnd.clear();
        file->remove();
    }
    next();
}
} // namespace bacuri::vms::client
