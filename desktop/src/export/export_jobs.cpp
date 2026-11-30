#include "export/export_jobs.hpp"
#include "commands/command_time.hpp"
#include "export/fragment_manifest.hpp"
#include "site/utc_time.hpp"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QScopedValueRollback>
#include <QTemporaryFile>
#include <QUuid>
#include <algorithm>
#include <cerrno>
#include <utility>
#ifdef Q_OS_LINUX
#include <fcntl.h>
#include <stdio.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace bacuri::vms::client
{
namespace
{
constexpr int concurrentJobs = 2;
constexpr int journalLimit = 8 * 1024 * 1024;
QString stagingPrefix(const QString& id)
{
    return ".bacuri-export-" + id + '-';
}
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
    const auto source = QFile::encodeName(file.fileName()), destination = QFile::encodeName(path);
    if (::renameat2(AT_FDCWD, source.constData(), AT_FDCWD, destination.constData(), RENAME_NOREPLACE) != 0)
        return false;
    file.setAutoRemove(false);
    return true;
}
bool matchesDigest(const QString& path, const QString& expected)
{
    const QFileInfo info(path);
    if (expected.size() != 64 || info.isSymLink() || !info.isFile() || info.size() > caseTarLimit)
        return false;
    QFile file(path);
    QCryptographicHash digest(QCryptographicHash::Sha256);
    return file.open(QIODevice::ReadOnly) && digest.addData(&file) &&
           digest.result().toHex() == expected.toLatin1();
}

bool validCaseRelease(const QString& id, const QJsonObject& release, const QJsonArray& materials)
{
    static const QRegularExpression revision(R"(\A[1-9][0-9]{0,18}\z)");
    const auto mode = release.value("mode").toString();
    const auto reason = release.value("reason").toString().trimmed().toUtf8();
    if (!validMediaId(id) || materials.isEmpty() || materials.size() > 32 ||
        (mode != "original" && mode != "derivative") || reason.isEmpty() || reason.size() > 512 ||
        !release.value("audio").isBool() || !revision.match(release.value("revision").toString()).hasMatch())
        return false;
    for (const auto& material : materials) {
        const auto row = material.toObject();
        const auto from = micros(row.value("start").toString()), to = micros(row.value("end").toString());
        if (!validMediaId(row.value("point_id").toString()) || !from || !to || *to <= *from)
            return false;
    }
    return true;
}
} // namespace
ExportJobs::ExportJobs(SiteAccess* workspace) : QObject(workspace), workspace_(workspace)
{
    connect(workspace, &SiteAccess::accessChanged, this, &ExportJobs::refresh);
    connect(workspace, &SiteAccess::pointsChanged, this, &ExportJobs::refresh);
}
ExportJobs::~ExportJobs() = default;

void ExportJobs::refresh()
{
    if (updating_)
        return;
    {
        QScopedValueRollback guard(updating_, true);
        const auto owner = workspace_->signedIn() && !workspace_->signingOut() ? workspace_->exportOwner() : QString{};
        if (owner_ != owner) {
            interrupt();
            jobs_.clear();
            lock_.reset();
            owner_.clear();
            journal_.clear();
            paused_ = false;
            storageError_.clear();
            if (!owner.isEmpty() && !restore(owner)) {
                emit changed();
                return;
            }
        }
        if (workspace_->ready()) {
            for (const auto& job : std::as_const(jobs_))
                if ((job->state == "running" || job->state == "queued") && !allowed(*job)) {
                    job->error = workspace_->describeError("forbidden");
                    cancel(job->id);
                }
        }
    }
    next();
}

bool ExportJobs::restore(const QString& owner)
{
    storageError_ = label("Could not open the export queue.");
    const auto directory = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (directory.isEmpty() || !QDir().mkpath(directory + "/exports"))
        return false;
    const auto path = directory + "/exports/" + owner + ".json";
    auto lock = std::make_unique<QFile>(path + ".lock");
    if (!lock->open(QIODevice::ReadWrite))
        return false;
    if (::flock(lock->handle(), LOCK_EX | LOCK_NB) != 0) {
        storageError_ = label("The export queue is open in another client.");
        return false;
    }
    QList<std::shared_ptr<Job>> loaded;
    bool paused = false;
    QFile file(path);
    if (file.exists()) {
        if (!file.open(QIODevice::ReadOnly) || file.size() > journalLimit)
            return false;
        const auto data = QJsonDocument::fromJson(file.readAll()).object();
        if (data.value("version").toInt() != 1 || !data.value("jobs").isArray())
            return false;
        paused = data.value("paused").toBool();
        QSet<QString> ids;
        for (const auto& value : data.value("jobs").toArray()) {
            const auto entry = value.toObject();
            auto j = std::make_shared<Job>();
            j->id = entry.value("id").toString();
            j->group = entry.value("group").toString();
            j->site = entry.value("site").toString();
            j->point = entry.value("point").toString();
            j->name = entry.value("pointName").toString();
            j->profile = entry.value("profile").toString();
            j->alert = entry.value("alert").toString();
            j->start = entry.value("start").toString();
            j->end = entry.value("end").toString();
            j->actualStart = entry.value("actualStart").toString();
            j->actualEnd = entry.value("actualEnd").toString();
            j->state = entry.value("state").toString();
            j->path = entry.value("path").toString();
            j->staging = entry.value("staging").toString();
            j->digest = entry.value("digest").toString();
            j->error = entry.value("error").toString();
            j->revision = entry.value("revision").toVariant();
            j->caseId = entry.value("caseId").toString();
            j->release = entry.value("release").toObject();
            j->pointRevisions = entry.value("pointRevisions").toObject();
            j->materials = entry.value("materials").toArray();
            const auto first = micros(j->start), last = micros(j->end);
            const QUuid id(j->id);
            if (id.isNull() || id.toString(QUuid::WithoutBraces) != j->id || ids.contains(j->id) ||
                (j->caseId.isEmpty() ? (!first || !last || *last <= *first || *last - *first > 3600000000LL)
                                     : !validCaseRelease(j->caseId, j->release, j->materials)) ||
                !QDir::isAbsolutePath(j->path) || QFileInfo(j->path).fileName().isEmpty() ||
                (!j->staging.isEmpty() &&
                 (QFileInfo(j->staging).absolutePath() != QFileInfo(j->path).absolutePath() ||
                  !QFileInfo(j->staging).fileName().startsWith(stagingPrefix(j->id)))) ||
                !QStringList{"queued", "running", "failed", "cancelled", "complete"}.contains(j->state))
                return false;
            ids.insert(j->id);
            loaded.append(std::move(j));
        }
    }
    owner_ = owner;
    journal_ = path;
    lock_ = std::move(lock);
    jobs_ = std::move(loaded);
    paused_ = paused;
    storageError_.clear();
    bool recovered = false;
    for (const auto& j : jobs_) {
        if (j->state == "running") {
            if (!j->staging.isEmpty() && !exists(j->staging) && matchesDigest(j->path, j->digest))
                j->state = "complete";
            else {
                j->state = "queued";
                j->actualStart.clear();
                j->actualEnd.clear();
                j->error.clear();
            }
        }
        if (!j->staging.isEmpty()) {
            QFile::remove(std::exchange(j->staging, {}));
            recovered = true;
        }
        j->digest.clear();
    }
    if (recovered)
        save();
    return storageError_.isEmpty();
}

bool ExportJobs::save()
{
    if (journal_.isEmpty())
        return owner_.isEmpty() && storageError_.isEmpty();
    QJsonArray entries;
    for (const auto& j : std::as_const(jobs_))
        entries.append(QJsonObject{{"id", j->id},
                                   {"group", j->group},
                                   {"site", j->site},
                                   {"point", j->point},
                                   {"pointName", j->name},
                                   {"profile", j->profile},
                                   {"alert", j->alert},
                                   {"start", j->start},
                                   {"end", j->end},
                                   {"actualStart", j->actualStart},
                                   {"actualEnd", j->actualEnd},
                                   {"state", j->state},
                                   {"path", j->path},
                                   {"staging", j->staging},
                                   {"digest", j->digest},
                                   {"error", j->error},
                                   {"caseId", j->caseId},
                                   {"release", j->release},
                                   {"pointRevisions", j->pointRevisions},
                                   {"materials", j->materials},
                                   {"revision", QJsonValue::fromVariant(j->revision)}});
    const auto data = QJsonDocument(QJsonObject{{"version", 1}, {"paused", paused_}, {"jobs", entries}})
                          .toJson(QJsonDocument::Compact);
    QSaveFile journal(journal_);
    if (data.size() <= journalLimit && journal.open(QIODevice::WriteOnly) &&
        journal.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner) &&
        journal.write(data) == data.size() &&
        journal.commit()) {
        storageError_.clear();
        return true;
    }
    storageError_ = label("Could not save the export queue.");
    return false;
}

void ExportJobs::interrupt()
{
    bool changed = false;
    for (const auto& j : std::as_const(jobs_))
        if (j->state == "running") {
            j->state = "queued";
            j->received = 0;
            j->total = -1;
            j->error.clear();
            j->actualStart.clear();
            j->actualEnd.clear();
            changed = true;
        }
    if (!changed)
        return;
    save();
    for (const auto& j : std::as_const(jobs_))
        if (j->state == "queued" && j->reply && !j->reply->isFinished())
            j->reply->abort();
}

void ExportJobs::setPaused(bool paused)
{
    if (paused_ == paused || !workspace_->ready())
        return;
    {
        QScopedValueRollback guard(updating_, true);
        paused_ = paused;
        if (!save()) {
            paused_ = !paused;
            emit changed();
            return;
        }
        if (paused_)
            interrupt();
    }
    next();
}
bool ExportJobs::allowed(const Job& job) const
{
    if (!workspace_->signedIn() || workspace_->signingOut())
        return false;
    if (!job.caseId.isEmpty()) {
        return !job.pointRevisions.isEmpty() && std::ranges::all_of(job.materials, [&](const auto& member) {
            const auto id = member.toObject().value("point_id").toString();
            const auto point = workspace_->point(id);
            return point.value("site_id") == job.site && point.contains("access_revision") &&
                   QJsonValue::fromVariant(point.value("access_revision")) == job.pointRevisions.value(id);
        });
    }
    const auto p = workspace_->point(job.point);
    return workspace_->profile(job.point) == job.profile && p.value("site_id") == job.site &&
           p.value("can_export").toBool() && p.value("access_revision") == job.revision;
}
bool ExportJobs::busy() const
{
    return std::ranges::any_of(jobs_, [this](const auto& j) {
        return j->state == "running" ||
               (j->state == "queued" && workspace_->ready() && !paused_ && storageError_.isEmpty());
    });
}
QVariantList ExportJobs::rows() const
{
    QVariantList result;
    for (const auto& j : jobs_)
        result.append(QVariantMap{{"id", j->id},
                                  {"caseId", j->caseId},
                                  {"group", j->group},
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
QUrl ExportJobs::suggestedFolder() const
{
    const auto dir = qEnvironmentVariable("BACURI_EXPORT_DIRECTORY",
                                          QStandardPaths::writableLocation(QStandardPaths::DownloadLocation));
    return dir.isEmpty() ? QUrl{} : QUrl::fromLocalFile(dir);
}
QUrl ExportJobs::suggestedFile() const
{
    const auto dir = suggestedFolder().toLocalFile();
    if (dir.isEmpty())
        return {};
    return QUrl::fromLocalFile(
        QDir(dir).absoluteFilePath("Bacuri-" + QUuid::createUuid().toString(QUuid::Id128).left(12) + ".tar"));
}
QString ExportJobs::submit(const QString& point, const QString& startTime, const QString& endTime,
                           const QUrl& destination, const QString& alert)
{
    auto job = std::make_shared<Job>();
    if (auto error = prepare(*job, point, startTime, endTime, destination, alert); !error.isEmpty())
        return error;
    return enqueue({job});
}

QString ExportJobs::submitGroup(const QStringList& points, const QString& startTime, const QString& endTime,
                                const QUrl& directory)
{
    if (!directory.isLocalFile() || !QDir::isAbsolutePath(directory.toLocalFile()) ||
        !QFileInfo(directory.toLocalFile()).isDir())
        return label("Choose a destination folder.");
    if (points.isEmpty() || points.size() > 64 || !startTime.endsWith('Z') || !endTime.endsWith('Z'))
        return label("Select a valid interval and up to 64 cameras.");
    const auto group = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const QDir folder(directory.toLocalFile());
    QList<std::shared_ptr<Job>> jobs;
    QSet<QString> selected;
    for (const auto& point : points) {
        if (selected.contains(point))
            continue;
        selected.insert(point);
        auto job = std::make_shared<Job>();
        job->group = group;
        const auto file = folder.filePath(QString("Bacuri-%1-%2.tar").arg(group).arg(jobs.size() + 1));
        if (auto error = prepare(*job, point, startTime, endTime, QUrl::fromLocalFile(file), {});
            !error.isEmpty())
            return error;
        jobs.append(std::move(job));
    }
    return enqueue(jobs);
}

QString ExportJobs::submitCase(const QString& site, const QVariantMap& savedCase, const QString& mode,
                               const QString& reason, bool audio, const QUrl& destination)
{
    auto job = std::make_shared<Job>();
    job->id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    job->site = site;
    job->caseId = savedCase.value("id").toString();
    job->name = savedCase.value("number").toString();
    job->release = {{"mode", mode},
                    {"reason", reason.trimmed()},
                    {"audio", audio},
                    {"revision", savedCase.value("revision").toString()}};
    for (const auto& value : savedCase.value("materials").toList()) {
        const auto material = value.toMap(), interval = material.value("interval").toMap();
        const auto point = material.value("point_id").toString();
        job->materials.append(QJsonObject{{"point_id", point},
                                          {"start", interval.value("start").toString()},
                                          {"end", interval.value("end").toString()}});
        job->pointRevisions.insert(point,
                                   QJsonValue::fromVariant(workspace_->point(point).value("access_revision")));
    }
    if (!workspace_->ready() || !validCaseRelease(job->caseId, job->release, job->materials) || !allowed(*job))
        return label("This action is unavailable.");
    job->path = QDir::cleanPath(destination.toLocalFile());
    if (!destination.isLocalFile() || !QDir::isAbsolutePath(job->path) ||
        QFileInfo(job->path).fileName().isEmpty())
        return label("Choose a destination file.");
    job->state = "queued";
    return enqueue({job});
}

QString ExportJobs::prepare(Job& job, const QString& point, const QString& startTime, const QString& endTime,
                            const QUrl& destination, const QString& alert)
{
    auto* j = &job;
    const auto range =
        commandInterval(startTime + "/" + endTime, workspace_->timeZone(point), QDateTime::currentDateTimeUtc());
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
    j->path = QDir::cleanPath(destination.toLocalFile());
    if (!workspace_->ready() || !allowed(*j) || (!alert.isEmpty() && !validMediaId(alert)))
        return label("This action is unavailable.");
    if (!destination.isLocalFile() || !QDir::isAbsolutePath(j->path) || QFileInfo(j->path).fileName().isEmpty())
        return label("Choose a destination file.");
    j->state = "queued";
    return {};
}

QString ExportJobs::enqueue(const QList<std::shared_ptr<Job>>& jobs)
{
    if (owner_.isEmpty() && !workspace_->exportOwner().isEmpty())
        refresh();
    if (!storageError_.isEmpty())
        return storageError_;
    for (const auto& job : jobs) {
        if (std::ranges::any_of(jobs_, [&](const auto& existing) {
                return existing->path == job->path &&
                       (existing->state == "running" || existing->state == "queued");
            }))
            return label("The destination file is already queued.");
    }
    jobs_.append(jobs);
    if (!save()) {
        jobs_.remove(jobs_.size() - jobs.size(), jobs.size());
        emit changed();
        return storageError_;
    }
    next();
    return {};
}
void ExportJobs::cancel(const QString& id)
{
    for (const auto& j : jobs_)
        if (j->id == id && (j->state == "queued" || j->state == "running")) {
            j->state = "cancelled";
            save();
            if (j->reply)
                j->reply->abort();
            next();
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
            save();
            next();
            return;
        }
}
void ExportJobs::next()
{
    if (updating_)
        return;
    {
        QScopedValueRollback guard(updating_, true);
        if (workspace_->ready() && !paused_ && storageError_.isEmpty()) {
            auto active = std::ranges::count_if(jobs_, [](const auto& j) { return !j->reply.isNull(); });
            for (const auto& j : jobs_) {
                if (active >= concurrentJobs || !storageError_.isEmpty())
                    break;
                if (j->state != "queued" || j->reply)
                    continue;
                if (!allowed(*j)) {
                    j->state = "cancelled";
                    j->error = workspace_->describeError("forbidden");
                    save();
                    continue;
                }
                start(j);
                if (j->reply)
                    ++active;
            }
        }
    }
    emit changed();
}
void ExportJobs::start(const std::shared_ptr<Job>& j)
{
    auto fail = [this, &j](const QString& message) {
        j->state = "failed";
        j->error = message;
        j->staging.clear();
        save();
        emit feedback(message);
    };
    if (exists(j->path)) {
        fail(label("The destination file already exists."));
        return;
    }
    const auto dir = QFileInfo(j->path).absoluteDir();
    auto file = std::make_shared<QTemporaryFile>(dir.filePath(stagingPrefix(j->id) + "XXXXXX"));
    if (!QDir().mkpath(dir.path()) || !file->open()) {
        fail(writeFailure(*file));
        return;
    }
    QJsonObject body{{"mode", "selection"}, {"interval", QJsonObject{{"start", j->start}, {"end", j->end}}}};
    if (!j->alert.isEmpty())
        body["alert_id"] = j->alert;
    j->state = "running";
    j->staging = file->fileName();
    if (!save()) {
        j->state = "queued";
        j->staging.clear();
        return;
    }
    auto* reply = j->caseId.isEmpty() ? workspace_->pointRequest(j->point, "exports", {}, body)
                                      : workspace_->caseRequest(j->site, j->caseId, "export", j->release);
    if (!reply) {
        fail(label("This action is unavailable."));
        return;
    }
    j->reply = reply;
    reply->setReadBufferSize(256 * 1024);
    auto digest = std::make_shared<QCryptographicHash>(QCryptographicHash::Sha256);
    auto drain = [this, reply, file, j, digest] {
        if (j->state != "running" || !j->error.isEmpty())
            return;
        if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200) {
            if (reply->bytesAvailable() > 65536)
                reply->abort();
            return;
        }
        const auto size = reply->header(QNetworkRequest::ContentLengthHeader).toLongLong();
        const auto limit = j->caseId.isEmpty() ? fragmentTarLimit : caseTarLimit;
        while (reply->bytesAvailable() > 0) {
            const bool first = file->pos() == 0;
            const auto bytes = reply->read(64 * 1024);
            if (size > limit || file->pos() + bytes.size() > limit)
                j->error = label("The export exceeds the size limit.");
            else if (bytes.isEmpty() || file->write(bytes) != bytes.size())
                j->error = writeFailure(*file);
            if (!j->error.isEmpty()) {
                if (!reply->isFinished())
                    reply->abort();
                break;
            }
            digest->addData(bytes);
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
        if (j->state != "running")
            return;
        j->received = received;
        j->total = total;
        emit changed();
    });
    connect(reply, &QNetworkReply::finished, this, [this, j, reply, file, drain, digest] {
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
            else if (!j->caseId.isEmpty()) {
                if (casePackageMatches(*file, j->site, j->caseId, j->release, j->materials)) {
                    j->digest = QString::fromLatin1(digest->result().toHex());
                    confirm(j, file);
                    return;
                }
            } else if (auto bounds = recordedBounds(*file, j->site, j->point, j->alert, *micros(j->start),
                                                    *micros(j->end))) {
                j->actualStart = bounds->start;
                j->actualEnd = bounds->end;
                j->digest = QString::fromLatin1(digest->result().toHex());
                confirm(j, file);
                return;
            }
        }
        finish(j, file, j->error.isEmpty() ? workspace_->actionFailure(reply) : j->error);
    });
}

void ExportJobs::confirm(const std::shared_ptr<Job>& j, const std::shared_ptr<QTemporaryFile>& file)
{
    if (j->caseId.isEmpty()) {
        confirmPoints(j, file);
        return;
    }
    auto* reply = workspace_->caseRequest(j->site, j->caseId, "options");
    if (!reply) {
        finish(j, file, label("This action is unavailable."));
        return;
    }
    j->reply = reply;
    connect(reply, &QNetworkReply::finished, this, [this, j, file, reply] {
        reply->deleteLater();
        if (j->state != "running" || reply->error() != QNetworkReply::NoError) {
            finish(j, file, workspace_->actionFailure(reply));
            return;
        }
        const auto current = QJsonDocument::fromJson(reply->readAll()).object();
        if (current.value("revision") != j->release.value("revision")) {
            finish(j, file, workspace_->describeError("revision_conflict"));
            return;
        }
        if (!current.value(j->release.value("mode").toString()).toBool() ||
            (j->release.value("audio").toBool() && !current.value("audio").toBool())) {
            finish(j, file, workspace_->describeError("forbidden"));
            return;
        }
        confirmPoints(j, file);
    });
}

void ExportJobs::confirmPoints(const std::shared_ptr<Job>& j, const std::shared_ptr<QTemporaryFile>& file)
{
    // Qt can already have buffered the last bytes when the site revokes the original grant.
    auto* reply = workspace_->listPoints(j->site);
    if (!reply) {
        finish(j, file, label("This action is unavailable."));
        return;
    }
    j->reply = reply;
    connect(reply, &QNetworkReply::finished, this, [this, j, file, reply] {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            finish(j, file, workspace_->actionFailure(reply));
            return;
        }
        const auto points = QJsonDocument::fromJson(reply->readAll()).array();
        const auto granted = [&](const QString& id, const QJsonValue& revision) {
            return std::ranges::any_of(points, [&](const auto& value) {
                const auto point = value.toObject();
                return point.value("id") == id && (!j->caseId.isEmpty() || point.value("can_export").toBool()) &&
                       point.value("access_revision") == revision;
            });
        };
        bool permitted = j->caseId.isEmpty() ? granted(j->point, QJsonValue::fromVariant(j->revision)) : true;
        for (auto it = j->pointRevisions.constBegin(); permitted && it != j->pointRevisions.constEnd(); ++it)
            permitted = granted(it.key(), it.value());
        if (!permitted || !allowed(*j)) {
            finish(j, file, workspace_->describeError("forbidden"));
        } else if (j->state == "running" && !save()) {
            finish(j, file, storageError_);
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
    const bool report = j->state == "running";
    if (j->state == "running") {
        j->state = error.isEmpty() ? "complete" : "failed";
        j->error = error;
    }
    if (j->state != "complete") {
        j->actualStart.clear();
        j->actualEnd.clear();
        file->remove();
    }
    if (jobs_.contains(j)) {
        const auto staging = std::exchange(j->staging, {});
        const auto digest = std::exchange(j->digest, {});
        if (!save() && j->state == "complete") {
            j->staging = staging;
            j->digest = digest;
        }
        if (report)
            emit feedback(error.isEmpty() ? label("Saved to %1").arg(j->path) : error);
    }
    next();
}
} // namespace bacuri::vms::client
