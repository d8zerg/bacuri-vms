#include "app/investigation_cases.hpp"
#include "site/utc_time.hpp"

#include <QJsonArray>
#include <QUuid>
#include <algorithm>
#include <utility>

namespace bacuri::vms::client
{
namespace
{
QString newId()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

bool usable(const QVariantMap& material, const Workspace& workspace, const QString& site)
{
    const auto point = material.value("point_id").toString();
    const auto interval = material.value("interval").toMap();
    const auto begin = micros(interval.value("start").toString()), end = micros(interval.value("end").toString());
    return validMediaId(point) && workspace.point(point).value("site_id") == site && begin && end && *begin < *end;
}
} // namespace

InvestigationCases::InvestigationCases(QObject* parent) : QObject(parent)
{
    connect(&archive_, &ArchiveQuery::complete, this, [this](const QVariantList& rows) {
        materialStatus_["archive"] = rows;
        materialStatus_["archiveReady"] = true;
        emit changed();
    });
    connect(&archive_, &ArchiveQuery::failed, this, [this](const QString& error) {
        materialStatus_["archiveError"] = error;
        emit changed();
    });
}

void InvestigationCases::start(Workspace* workspace, const QString& site, const QString& id,
                               const QStringList& cameras, const QVariantMap& interval)
{
    close();
    if (!workspace || !workspace->ready() || !workspace->alertSites().contains(site))
        return;
    workspace_ = workspace;
    site_ = site;
    profile_ = workspace->profileForSite(site);
    for (const auto& point : cameras) {
        const QVariantMap material{{"point_id", point}, {"interval", interval}, {"bookmarks", QVariantList{}}};
        if (usable(material, *workspace, site_))
            selection_.append(material);
    }
    siteDestroyed_ = connect(workspace, &QObject::destroyed, this, &InvestigationCases::loseAccess);
    access_ = connect(workspace, &SiteAccess::accessChanged, this, [this] {
        if (!workspace_->ready() || workspace_->profileForSite(site_) != profile_ ||
            !workspace_->alertSites().contains(site_)) {
            loseAccess();
        }
    });
    points_ = connect(workspace, &SiteAccess::pointsChanged, this, [this] {
        if (!std::ranges::all_of(materials_,
                                 [this](const auto& row) { return usable(row.toMap(), *workspace_, site_); })) {
            loseAccess();
        } else if (accessRevisions() != revisions_) {
            stopInspection();
            recipients_.clear();
            releaseOptions_.clear();
            if (!busy())
                refreshRecipients();
            emit changed();
        }
    });
    loadList(id);
}

void InvestigationCases::loseAccess()
{
    close();
    emit accessLost();
}

void InvestigationCases::close()
{
    disconnect(siteDestroyed_);
    disconnect(access_);
    disconnect(points_);
    operation_.cancel();
    stopInspection();
    workspace_.clear();
    cases_.clear();
    emit casesChanged();
    recipients_.clear();
    materials_.clear();
    selection_.clear();
    current_.clear();
    releaseOptions_.clear();
    revisions_.clear();
    draftId_.clear();
    notice_.clear();
    dirty_ = false;
    emit changed();
}

void InvestigationCases::call(const QString& id, const QByteArray& action, const QJsonObject& body,
                              std::function<void(const QJsonDocument&)> apply, std::function<void()> complete)
{
    if (!workspace_ || operation_.active())
        return;
    auto* reply = workspace_->caseRequest(site_, id, action, body);
    if (!reply) {
        notice_ = workspace_->describeError("dependency_unavailable");
        if (complete)
            complete();
        emit changed();
        return;
    }
    operation_.track(reply, this,
                     [this, apply = std::move(apply), complete = std::move(complete)](QNetworkReply* completed) {
                         if (completed->error() == QNetworkReply::NoError)
                             apply(QJsonDocument::fromJson(completed->readAll()));
                         else
                             notice_ = workspace_->actionFailure(completed);
                         if (complete)
                             complete();
                         if (workspace_ && !busy() && accessRevisions() != revisions_)
                             refreshRecipients();
                         emit changed();
                     });
    emit changed();
}

void InvestigationCases::loadList(const QString& selectId)
{
    call({}, "read", {}, [this, selectId](const QJsonDocument& response) {
        cases_ = response.array().toVariantList();
        emit casesChanged();
        workspace_->setCaseIndex(site_, cases_);
        if (!selectId.isEmpty() && std::ranges::none_of(cases_, [&](const auto& entry) {
                return entry.toMap().value("id") == selectId;
            })) {
            loseAccess();
            return;
        }
        select(selectId);
    });
}

void InvestigationCases::select(const QString& id)
{
    if (!workspace_ || busy())
        return;
    const auto open = [this, id](const QVariantMap& stored) {
        stopInspection();
        releaseOptions_.clear();
        recipients_.clear();
        draftId_ = id.isEmpty() ? newId() : id;
        dirty_ = false;
        current_ = stored;
        materials_ = stored.value("materials").toList();
        if (stored.isEmpty())
            materials_ = selection_;
        if (!std::ranges::all_of(materials_, [this](const auto& row) {
                return usable(row.toMap(), *workspace_, site_);
            }))
            return loseAccess();
        emit draftOpened();
        refreshRecipients();
    };
    if (id.isEmpty())
        open({});
    else
        call(id, "read", {}, [open, id, this](const QJsonDocument& response) {
            const auto stored = response.object().toVariantMap();
            if (stored.value("id") == id)
                open(stored);
            else
                notice_ = workspace_->describeError("not_found");
        });
}

QJsonArray InvestigationCases::materialDrafts(bool includeBookmarks) const
{
    QJsonArray result;
    for (const auto& value : materials_) {
        auto material = value.toMap();
        material.remove("hold_id");
        if (!includeBookmarks)
            material["bookmarks"] = QVariantList{};
        result.append(QJsonObject::fromVariantMap(material));
    }
    return result;
}

QVariantMap InvestigationCases::accessRevisions() const
{
    QVariantMap revisions;
    for (const auto& value : materials_) {
        const auto point = value.toMap().value("point_id").toString();
        revisions.insert(point, workspace_->point(point).value("access_revision"));
    }
    return revisions;
}

void InvestigationCases::refreshRecipients()
{
    revisions_ = accessRevisions();
    recipients_.clear();
    call(
        {}, "recipients", QJsonObject{{"materials", materialDrafts(false)}},
        [this](const QJsonDocument& response) {
            if (accessRevisions() == revisions_)
                recipients_ = response.array().toVariantList();
        },
        [this] {
            if (!dirty_ && !current_.isEmpty() && accessRevisions() == revisions_)
                call(draftId_, "options", {}, [this](const QJsonDocument& response) {
                    if (accessRevisions() != revisions_)
                        return;
                    const auto options = response.object().toVariantMap();
                    if (options.value("revision") == current_.value("revision"))
                        releaseOptions_ = options;
                    else
                        notice_ = workspace_->describeError("revision_conflict");
                });
        });
}

void InvestigationCases::addSelection()
{
    if (!workspace_ || busy())
        return;
    for (const auto& value : std::as_const(selection_)) {
        if (materials_.size() == 32)
            break;
        const auto row = value.toMap();
        if (std::ranges::none_of(materials_, [&](const auto& item) {
                const auto other = item.toMap();
                return row.value("point_id") == other.value("point_id") &&
                       row.value("interval") == other.value("interval");
            })) {
            materials_.append(value);
            dirty_ = true;
            releaseOptions_.clear();
        }
    }
    refreshRecipients();
}

void InvestigationCases::removeMaterial(int index)
{
    if (!workspace_ || busy() || index < 0 || index >= materials_.size())
        return;
    materials_.removeAt(index);
    dirty_ = true;
    releaseOptions_.clear();
    stopInspection();
    refreshRecipients();
}

void InvestigationCases::bookmark(int index, const QString& at, const QString& name)
{
    if (!workspace_ || busy() || index < 0 || index >= materials_.size())
        return;
    auto row = materials_.at(index).toMap();
    const auto span = row.value("interval").toMap();
    auto marks = row.value("bookmarks").toList();
    const auto position = micros(at);
    if (!position || *position < micros(span.value("start").toString()).value_or(0) ||
        *position >= micros(span.value("end").toString()).value_or(0) || name.trimmed().isEmpty() ||
        !fitsText(name.trimmed(), 128) || marks.size() >= 64) {
        notice_ = tr("Enter a bookmark name and a UTC time within the material.");
        emit changed();
        return;
    }
    marks.append(QVariantMap{{"at", at}, {"name", name.trimmed()}});
    row["bookmarks"] = marks;
    materials_[index] = row;
    dirty_ = true;
    notice_.clear();
    emit changed();
}

void InvestigationCases::removeBookmark(int index, int bookmarkIndex)
{
    if (!workspace_ || busy() || index < 0 || index >= materials_.size())
        return;
    auto row = materials_.at(index).toMap();
    auto marks = row.value("bookmarks").toList();
    if (bookmarkIndex < 0 || bookmarkIndex >= marks.size())
        return;
    marks.removeAt(bookmarkIndex);
    row["bookmarks"] = marks;
    materials_[index] = row;
    dirty_ = true;
    emit changed();
}

void InvestigationCases::stopInspection()
{
    archive_.cancel();
    holds_.cancel();
    materialStatus_.clear();
}

void InvestigationCases::inspect(int index)
{
    stopInspection();
    if (!workspace_ || index < 0 || index >= materials_.size()) {
        emit changed();
        return;
    }
    const auto row = materials_.at(index).toMap();
    const auto point = row.value("point_id").toString(), hold = row.value("hold_id").toString();
    const auto interval = row.value("interval").toMap();
    materialStatus_["index"] = index;
    materialStatus_["hold"] = hold.isEmpty() ? "unsaved" : "loading";
    materialStatus_["archiveReady"] = false;
    if (!hold.isEmpty()) {
        if (auto* reply = workspace_->pointRequest(point, "holds", {})) {
            holds_.track(reply, this, [this, hold](QNetworkReply* completed) {
                materialStatus_["hold"] = "unknown";
                if (completed->error() == QNetworkReply::NoError) {
                    const auto rows = QJsonDocument::fromJson(completed->readAll()).array();
                    for (const auto& value : rows) {
                        const auto protection = value.toObject();
                        if (protection.value("id") == hold) {
                            materialStatus_["hold"] = "active";
                            materialStatus_["reason"] = protection.value("reason").toString();
                            materialStatus_["expiry"] = protection.value("expires_at").toString();
                            break;
                        }
                    }
                    const auto expiry =
                        QDateTime::fromString(current_.value("expires_at").toString(), Qt::ISODateWithMs);
                    if (materialStatus_.value("hold") == "unknown" && expiry.isValid() &&
                        expiry <= QDateTime::currentDateTimeUtc())
                        materialStatus_["hold"] = "expired";
                }
                emit changed();
            });
        } else {
            materialStatus_["hold"] = "unknown";
        }
    }
    archive_.start(*workspace_, point,
                   QDateTime::fromString(interval.value("start").toString(), Qt::ISODateWithMs),
                   QDateTime::fromString(interval.value("end").toString(), Qt::ISODateWithMs));
    emit changed();
}

void InvestigationCases::save(const QString& number, const QString& assignee, const QString& notes,
                              const QString& expiry, const QString& reason)
{
    if (!workspace_ || busy() || !validMediaId(draftId_))
        return;
    const auto end = micros(expiry);
    const auto now = QDateTime::currentMSecsSinceEpoch() * 1000;
    if (number.trimmed().isEmpty() || !fitsText(number.trimmed(), 64) || !fitsText(notes, 8192) ||
        reason.trimmed().isEmpty() || !fitsText(reason.trimmed(), 512) || !end || *end <= now ||
        !validMediaId(assignee) || materials_.isEmpty()) {
        notice_ = tr("Enter the case number, assignee, protection reason and future UTC expiry.");
        emit changed();
        return;
    }
    const auto id = draftId_;
    const QJsonObject body{{"number", number.trimmed()},
                           {"assignee", assignee},
                           {"notes", notes},
                           {"expires_at", expiry},
                           {"reason", reason.trimmed()},
                           {"materials", materialDrafts()},
                           {"revision", current_.value("revision", "0").toString()}};
    call(id, "save", body, [this, id](const QJsonDocument& response) {
        if (response.object().value("id") != id) {
            notice_ = workspace_->describeError("dependency_unavailable");
            return;
        }
        notice_ = tr("Case saved.");
        selection_.clear();
        current_.clear();
        releaseOptions_.clear();
        materials_.clear();
        stopInspection();
        // A transfer can remove the saved case from the operator's list.
        call({}, "read", {}, [this, id](const QJsonDocument& list) {
            cases_ = list.array().toVariantList();
            emit casesChanged();
            workspace_->setCaseIndex(site_, cases_);
            const auto visible =
                std::ranges::any_of(cases_, [&](const auto& item) { return item.toMap().value("id") == id; });
            select(visible ? id : QString{});
        });
    });
}

bool InvestigationCases::canExport() const
{
    return workspace_ && workspace_->ready() && !busy() && !dirty_ && !current_.isEmpty() &&
           !materials_.isEmpty() &&
           (releaseOptions_.value("original").toBool() || releaseOptions_.value("derivative").toBool());
}

QString InvestigationCases::release(const QString& mode, const QString& reason, bool audio,
                                    const QUrl& destination)
{
    if (!canExport())
        return tr("Save the case before exporting its materials.");
    if (!releaseOptions_.value(mode).toBool() || (audio && !releaseOptions_.value("audio").toBool()))
        return workspace_->describeError("forbidden");
    return workspace_->exports()->submitCase(site_, current_, mode, reason, audio, destination);
}
} // namespace bacuri::vms::client
