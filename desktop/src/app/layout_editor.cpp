#include "app/layout_editor.hpp"
#include <QJsonArray>
#include <QJsonDocument>
#include <QUuid>

namespace bacuri::vms::client
{
void LayoutEditor::clear()
{
    if (!busy() && !error_.isEmpty()) {
        error_.clear();
        emit changed();
    }
}

void LayoutEditor::save(Workspace* workspace, const QString& site, const QVariantMap& original,
                        const QString& title, bool shared, const QStringList& ordered)
{
    if (!workspace || busy())
        return;
    const auto name = title.trimmed();
    const auto existing = original.value("id").toString();
    const auto id = existing.isEmpty() ? QUuid::createUuid().toString(QUuid::WithoutBraces) : existing;
    QSet<QString> unique;
    QJsonArray points;
    for (const auto& point : ordered) {
        const auto row = workspace->point(point);
        if (row.value("site_id") == site && validMediaId(point) && !unique.contains(point)) {
            unique.insert(point);
            points.append(point);
        }
    }
    if (name.isEmpty() || name.toUcs4().size() > 80 || points.isEmpty() || points.size() > 16 ||
        points.size() != ordered.size() || (!existing.isEmpty() && !original.value("editable").toBool()) ||
        (shared && !workspace->adminSites().contains(site))) {
        error_ = workspace->describeError("invalid_request");
        emit changed();
        return;
    }
    request(workspace, site, id, "PUT",
            {{"revision", original.value("revision", "0").toString()},
             {"name", name},
             {"shared", shared},
             {"points", points}});
}

void LayoutEditor::remove(Workspace* workspace, const QString& site, const QVariantMap& original)
{
    const auto revision = original.value("revision").toString();
    if (!workspace || busy() || !original.value("editable").toBool() || revision.toULongLong() == 0)
        return;
    request(workspace, site, original.value("id").toString(), "DELETE", {}, '"' + revision.toLatin1() + '"');
}

void LayoutEditor::request(Workspace* workspace, const QString& site, const QString& id, const QByteArray& method,
                           const QJsonObject& body, const QByteArray& condition)
{
    auto* reply = workspace->changeLayout(site, id, method, body, condition);
    if (!reply) {
        error_ = workspace->describeError("forbidden");
        emit changed();
        return;
    }
    error_.clear();
    reply_ = reply;
    connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, workspace = QPointer(workspace), generation = workspace->accessGeneration(), site, id,
             method] {
                reply_.clear();
                if (!workspace || generation != workspace->accessGeneration() || !workspace->ready()) {
                    emit changed();
                    return;
                }
                const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                if (reply->error() != QNetworkReply::NoError) {
                    error_ = workspace->actionFailure(reply);
                    if (status == 409 || status == 404)
                        workspace->loadLayouts(site, true);
                } else if ((method == "PUT" && status == 200) || (method == "DELETE" && status == 204)) {
                    workspace->loadLayouts(site, true);
                    emit changed();
                    if (method == "PUT")
                        emit saved("layout/" + site + "/" + id);
                    else
                        emit removed();
                    return;
                } else
                    error_ = workspace->describeError("invalid_request");
                emit changed();
            });
    emit changed();
}
} // namespace bacuri::vms::client
