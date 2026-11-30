#include "administration/site_administration.hpp"

#include <QJsonArray>
#include <QUuid>

namespace bacuri::vms::client
{
QString SiteAdministration::newId() const
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

void SiteAdministration::refreshRecorder()
{
    if (!editable() || (section_ != "recording" && section_ != "batch"))
        return;
    if (section_ == "recording") {
        request("storage/volumes", "GET", {}, {}, [this](const auto& doc) {
            if (!doc.isObject())
                return fail("invalid_request");
            data_["storage/volumes"] = doc.object().toVariantMap();
        });
    } else {
        request("camera-batches/" + batchId_, "GET", {}, {}, [this](const auto& doc) {
            if (!doc.isArray())
                return fail("invalid_request");
            data_["receipts"] = reconcileBatch(doc.array());
        });
    }
}

void SiteAdministration::readPolicy(const QString& id)
{
    if (editable() && section_ == "alert-policies" && validMediaId(id))
        request("alert-policies/" + id, "GET", {}, {},
                [this](const auto& doc) { emit policyReady(doc.object().toVariantMap()); });
    if (editable() && section_ == "recording" && validMediaId(id))
        request("recording-policies/" + id, "GET", {}, {}, [this, id](const auto& doc) {
            if (doc.object().value("id") != id)
                return fail("invalid_request");
            emit policyReady(doc.object().toVariantMap());
        });
}

void SiteAdministration::openBatch(const QString& id)
{
    if (busy() || section_ != "batch" || (!id.isEmpty() && !validMediaId(id)))
        return;
    batchId_ = id.isEmpty() ? newId() : id;
    drafts_.clear();
    itemErrors_.clear();
    data_.remove("receipts");
    reload();
}

QVariantList SiteAdministration::channels() const
{
    QVariantList result;
    for (auto it = drafts_.cbegin(); it != drafts_.cend(); ++it) {
        auto row = it->channel;
        row["error"] = itemErrors_.value(it.key());
        result.append(row);
    }
    std::sort(result.begin(), result.end(), [](const QVariant& a, const QVariant& b) {
        auto key = [](const QVariant& v) {
            const auto row = v.toMap();
            return std::tuple(row.value("endpoint").toString(), row.value("channel").toString());
        };
        return key(a) < key(b);
    });
    return result;
}

void SiteAdministration::addChannels(const QVariantMap& inspection, const QString& username,
                                     const QString& password)
{
    const auto endpoint = inspection.value("endpoint_id").toString();
    const auto ticket = inspection.value("selection").toString();
    if (!editable() || section_ != "batch" || endpoint.isEmpty() || ticket.isEmpty())
        return;
    QMap<QString, QStringList> profiles;
    for (const auto& value : inspection.value("profiles").toList()) {
        const auto profile = value.toMap();
        profiles[profile.value("channel").toString()].append(profile.value("url").toString());
    }
    for (auto it = profiles.cbegin(); it != profiles.cend(); ++it) {
        const auto& token = it.key();
        QString id;
        for (auto draft = drafts_.cbegin(); draft != drafts_.cend(); ++draft)
            if (draft->channel.value("endpoint") == endpoint && draft->channel.value("channel") == token)
                id = draft.key();
        const auto receipts = data_.value("receipts").toList();
        if (std::any_of(receipts.cbegin(), receipts.cend(), [&](const QVariant& value) {
                const auto row = value.toMap();
                const auto camera = row.value("camera").toMap();
                return row.value("state") != "rolled_back" && camera.value("endpoint_id") == endpoint &&
                       camera.value("channel_token").toString() == token;
            }))
            continue;
        if (id.isEmpty())
            id = newId();
        QString name = QStringList{inspection.value("model").toString(), token}.join(" ").trimmed();
        QString point;
        for (const auto& value : data_.value("cameras").toList()) {
            const auto cam = value.toMap();
            const auto bound = cam.value("channel_token").toString();
            if (cam.value("endpoint_id") != endpoint ||
                (bound.isEmpty() ? !it->contains(cam.value("main_url").toString()) &&
                                       !it->contains(cam.value("secondary_url").toString())
                                 : bound != token))
                continue;
            name = cam.value("name").toString();
            point = cam.value("point_id").toString();
            break;
        }
        drafts_[id] = {{{"id", id},
                        {"endpoint", endpoint},
                        {"channel", token},
                        {"name", name},
                        {"point", point},
                        {"ptz", inspection.value("ptz")},
                        {"events", inspection.value("events")},
                        {"compatible", it->size() >= 2}},
                       {{"selection", ticket}, {"username", username}, {"password", password}}};
        itemErrors_.remove(id);
    }
    emit changed();
}

void SiteAdministration::previewChannels(const QVariantList& selection, const QString& templateId,
                                         const QString& revision)
{
    if (!editable() || section_ != "batch" || !validMediaId(templateId) || revision.isEmpty())
        return;
    operations_.clear();
    for (const auto& value : selection) {
        const auto row = value.toMap();
        const auto id = row.value("id").toString();
        const auto draft = drafts_.constFind(id);
        if (draft == drafts_.cend() || !draft->channel.value("compatible").toBool())
            continue;
        auto body = draft->credentials;
        body["channel"] = draft->channel.value("channel").toString();
        body["name"] = row.value("name").toString().trimmed();
        const auto point = row.value("point").toString();
        if (!point.isEmpty())
            body["point_id"] = point;
        body["template_id"] = templateId;
        body["template_revision"] = revision;
        operations_.append({id, "preview", body});
    }
    nextBatchItem();
}

void SiteAdministration::changeBatch(const QString& action, const QStringList& items)
{
    if (!editable() || section_ != "batch" || (action != "apply" && action != "rollback"))
        return;
    for (const auto& value : data_.value("receipts").toList()) {
        const auto row = value.toMap();
        const auto id = row.value("item_id").toString();
        if (items.contains(id) && validMediaId(id) &&
            row.value(action == "apply" ? "canApply" : "canRollback").toBool())
            operations_.append({id, action, {}});
    }
    nextBatchItem();
}

void SiteAdministration::nextBatchItem()
{
    if (operations_.isEmpty()) {
        reload();
        return;
    }
    const auto op = operations_.takeFirst();
    auto path = "camera-batches/" + batchId_ + "/" + op.item;
    const bool preview = op.action == "preview";
    if (!preview)
        path += "/" + op.action;
    request(
        path, preview ? "PUT" : "POST", op.body, {},
        [this, id = op.item](const auto& doc) {
            if (doc.object().value("item_id") != id) {
                loaded_ = false;
                return fail("invalid_request");
            }
            drafts_.remove(id);
            itemErrors_.remove(id);
            nextBatchItem();
        },
        [this, id = op.item](const QString& code) {
            itemErrors_[id] = code;
            nextBatchItem();
        });
}

QVariantList SiteAdministration::reconcileBatch(const QJsonArray& rows)
{
    QVariantList receipts;
    for (const auto& value : rows) {
        auto row = value.toObject().toVariantMap();
        const auto id = row.value("item_id").toString();
        const auto state = row.value("state").toString();
        const auto current = row.value("current").toMap();
        drafts_.remove(id);
        if (itemErrors_.contains(id))
            row["error"] = itemErrors_[id];
        const auto error = row.value("error").toString();
        row["canApply"] =
            state == "prepared" || state == "applying" ||
            (state == "failed" && error != "revision_conflict" && error != "camera_binding_conflict") ||
            (state == "saved" && current.value("state") == "rejected" &&
             current.value("desired_revision") == row.value("revision"));
        row["canRollback"] = state != "rolled_back";
        receipts.append(row);
    }
    return receipts;
}
} // namespace bacuri::vms::client
