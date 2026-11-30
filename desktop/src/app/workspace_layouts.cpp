#include "app/workspace.hpp"
#include <QJsonArray>
#include <QJsonDocument>
#include <algorithm>

namespace bacuri::vms::client
{
QVariantList Workspace::monitorLayouts() const
{
    QVariantList result;
    if (!ready())
        return result;
    for (const auto& entry : index_.objects()) {
        if (entry.kind != "layout")
            continue;
        auto row = index_.object(entry.key);
        row["key"] = entry.key;
        result.append(row);
    }
    std::ranges::sort(result, [](const QVariant& first, const QVariant& second) {
        return first.toMap().value("name").toString().localeAwareCompare(second.toMap().value("name").toString()) <
               0;
    });
    return result;
}

void Workspace::refreshLayouts()
{
    for (const auto& site : alertSites())
        loadLayouts(site, true);
}

QNetworkReply* Workspace::changeLayout(const QString& site, const QString& id, const QByteArray& method,
                                       const QJsonObject& body, const QByteArray& condition)
{
    if (!ready() || !alertSites().contains(site) || !validMediaId(id))
        return nullptr;
    return sendSiteRequest(site, "monitor-layouts/" + id, method, body, "If-Match", condition);
}

void Workspace::loadLayouts(const QString& site, bool refresh)
{
    const auto slot = site + "/layout";
    if (!ready() || !alertSites().contains(site) || (!refresh && loaded_.contains(slot)))
        return;
    if (auto* pending = layoutReads_.take(site)) {
        index_requests_.remove(pending);
        pending->abort();
    }
    loaded_.insert(slot);
    auto* reply = sendSiteRequest(site, "monitor-layouts", "GET", {}, {}, {});
    layoutReads_.insert(site, reply);
    index_requests_.insert(reply);
    connect(reply, &QNetworkReply::finished, this, [this, site, slot, reply] {
        reply->deleteLater();
        if (!index_requests_.remove(reply) || layoutReads_.value(site) != reply)
            return;
        layoutReads_.remove(site);
        const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto list = QJsonDocument::fromJson(reply->readAll());
        if (status == 401) {
            session_ = {};
            points_.apply({});
            update(Failed, "unauthenticated");
            return;
        }
        if ((!list.isArray() || reply->error() != QNetworkReply::NoError) && status != 403 && status != 404) {
            loaded_.remove(slot);
            emit commandIndexFailed(describeError("dependency_unavailable"));
            return;
        }
        QHash<QString, QVariantMap> previous, updated;
        for (const auto& entry : index_.objects())
            if (entry.kind == "layout" && entry.site == site)
                previous.insert(entry.key, index_.object(entry.key));
        for (const auto& item : list.array()) {
            const auto row = indexRow(site, "layout", item.toObject());
            if (!row.isEmpty())
                updated.insert("layout/" + site + "/" + row.value("id").toString(), row);
        }
        if (previous != updated) {
            for (const auto& key : previous.keys())
                index_.remove(key);
            for (const auto& row : updated)
                index_.upsert(row);
            emit layoutsChanged();
            emit commandObjectsChanged();
        } else if (!loadingLayouts())
            emit layoutsChanged();
    });
}
} // namespace bacuri::vms::client
