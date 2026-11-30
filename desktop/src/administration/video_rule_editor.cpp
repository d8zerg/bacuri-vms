#include "administration/video_rule_editor.hpp"
#include "site/utc_time.hpp"
#include <QJsonArray>
#include <QJsonDocument>

namespace bacuri::vms::client
{
namespace
{
QJsonObject defaultRule()
{
    return {{"enabled", false},
            {"record", true},
            {"notify", true},
            {"source", "local"},
            {"preset", ""},
            {"threshold", 24},
            {"min_cells", 3},
            {"cooldown", 10},
            {"include", QJsonArray{}},
            {"exclude", QJsonArray{}},
            {"line", QJsonValue::Null},
            {"zone", "UTC"},
            {"schedule", QJsonArray{}}};
}
} // namespace

void VideoRuleEditor::clear()
{
    revision_.clear();
    draft_ = published_ = localGeometry_ = {};
    trial_.clear();
    conflict_ = false;
}

bool VideoRuleEditor::permitted() const
{
    if (!workspace_ || site_.isEmpty() || !validMediaId(point_) || !workspace_->ready() ||
        workspace_->accessGeneration() != generation_ || !workspace_->adminSites().contains(site_))
        return false;
    const auto point = workspace_->point(point_);
    return point.value("site_id") == site_ && point.value("access_revision") == accessRevision_;
}

void VideoRuleEditor::checkAccess()
{
    if (permitted())
        return;
    if (workspace_)
        disconnect(workspace_, nullptr, this, nullptr);
    reply_.cancel();
    clear();
    error_ = workspace_ ? workspace_->describeError("forbidden") : QString{};
    workspace_.clear();
    emit changed();
}

void VideoRuleEditor::open(QObject* source, const QString& point)
{
    auto* workspace = qobject_cast<SiteAccess*>(source);
    if (workspace_ && workspace_ == workspace && point_ == point && permitted())
        return;
    if (workspace_)
        disconnect(workspace_, nullptr, this, nullptr);
    reply_.cancel();
    clear();
    workspace_ = workspace;
    point_ = point;
    const auto row = workspace ? workspace->point(point) : QVariantMap{};
    site_ = row.value("site_id").toString();
    accessRevision_ = row.value("access_revision");
    generation_ = workspace ? workspace->accessGeneration() : 0;
    if (!permitted())
        return checkAccess();

    connect(workspace, &SiteAccess::accessChanged, this, &VideoRuleEditor::checkAccess);
    connect(workspace, &SiteAccess::pointsChanged, this, &VideoRuleEditor::checkAccess);
    connect(workspace, &QObject::destroyed, this, &VideoRuleEditor::checkAccess);
    reload();
}

void VideoRuleEditor::reload()
{
    request("GET");
}

void VideoRuleEditor::edit(const QVariantMap& fields)
{
    if (busy() || revision_.isEmpty())
        return;
    const auto changes = QJsonObject::fromVariantMap(fields);
    if (changes.value("source") == "onvif" && draft_.value("source") == "local") {
        for (const auto key : {"include", "exclude", "line"})
            localGeometry_.insert(key, draft_.value(key));
    } else if (changes.value("source") == "local" && draft_.value("source") == "onvif") {
        for (auto it = localGeometry_.begin(); it != localGeometry_.end(); ++it)
            draft_.insert(it.key(), it.value());
    }
    for (auto it = changes.begin(); it != changes.end(); ++it)
        if (draft_.contains(it.key()))
            draft_.insert(it.key(), it.value());
    if (draft_.value("source") == "onvif") {
        draft_.insert("include", QJsonArray{});
        draft_.insert("exclude", QJsonArray{});
        draft_.insert("line", QJsonValue::Null);
    }
    trial_.clear();
    if (!conflict_)
        error_.clear();
    emit changed();
}

bool VideoRuleEditor::hasAction() const
{
    return draft_.value("record").toBool() || draft_.value("notify").toBool() ||
           !draft_.value("preset").toString().isEmpty();
}

bool VideoRuleEditor::canPublish() const
{
    return !busy() && !revision_.isEmpty() && dirty() && !conflict_ && hasAction() &&
           !draft_.value("zone").toString().trimmed().isEmpty();
}

void VideoRuleEditor::save()
{
    if (canPublish())
        request("PUT", {{"revision", revision_}, {"rule", draft_}});
}

void VideoRuleEditor::simulate(const QString& start, const QString& end)
{
    if (busy() || revision_.isEmpty())
        return;
    const auto from = micros(start);
    const auto until = micros(end);
    if (!from || !until || *from >= *until) {
        error_ = tr("Enter a valid UTC interval.");
        trial_.clear();
        emit changed();
        return;
    }
    request("POST", {{"rule", draft_}, {"interval", QJsonObject{{"start", start}, {"end", end}}}});
}

void VideoRuleEditor::request(const QByteArray& method, const QJsonObject& body)
{
    if (busy() || !workspace_)
        return;
    auto* workspace = workspace_.data();
    const auto path = "points/" + point_ + "/video-rule";
    const bool trial = method == "POST";
    auto* reply = workspace->inventoryRequest(site_, trial ? path + "/simulation" : path, method, body);
    trial_.clear();
    error_.clear();
    if (!reply) {
        clear();
        error_ = workspace->describeError("forbidden");
        emit changed();
        return;
    }
    reply_.track(reply, this, [this, method, trial](QNetworkReply* response) {
        if (!permitted())
            return checkAccess();
        if (response->error() != QNetworkReply::NoError) {
            const int status = response->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if (status == 401 || status == 404 || (status == 403 && !trial))
                clear();
            if (status == 409 && method == "PUT")
                conflict_ = true;
            error_ = workspace_->actionFailure(response);
        } else {
            const auto data = QJsonDocument::fromJson(response->readAll()).object();
            if (trial && data.value("complete").isBool() && data.value("hits").isArray()) {
                trial_ = data.toVariantMap();
            } else if (!trial && !data.value("revision").toString().isEmpty() &&
                       (data.value("rule").isObject() ||
                        (data.value("rule").isNull() && data.value("revision") == "0"))) {
                revision_ = data.value("revision").toString();
                published_ = draft_ =
                    data.value("rule").isObject() ? data.value("rule").toObject() : defaultRule();
                localGeometry_ = {};
                conflict_ = false;
            } else {
                error_ = workspace_->describeError("invalid_request");
            }
        }
        emit changed();
    });
    emit changed();
}
} // namespace bacuri::vms::client
