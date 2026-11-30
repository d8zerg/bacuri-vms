#include "site/site_access.hpp"
#include "domain/text.hpp"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QUuid>
#include <QTimer>

namespace bacuri::vms::client
{
bool validMediaId(const QString& id)
{
    return !id.isEmpty() && QUuid::fromString(id).toString(QUuid::WithoutBraces) == id;
}
bool fitsText(QStringView text, std::size_t limit)
{
    return text.isValidUtf16() && domain::fits_text(std::u16string_view{text}, limit);
}

void boundReply(QNetworkReply* reply, qint64 limit)
{
    reply->setReadBufferSize(limit + 1);
    const auto enforce = [reply, limit] {
        if (reply->isRunning() && (reply->bytesAvailable() > limit ||
                                   reply->header(QNetworkRequest::ContentLengthHeader).toLongLong() > limit))
            reply->abort();
    };
    QObject::connect(reply, &QIODevice::readyRead, reply, enforce);
    QObject::connect(reply, &QNetworkReply::metaDataChanged, reply, enforce);
}

bool SiteAccess::openMediaSession(const QString& id, const QJsonObject& selection,
                                  std::function<void(QNetworkReply*)> finished)
{
    const auto key = QUuid::createUuid().toByteArray(QUuid::WithoutBraces);
    const auto post = [this, id, selection, key] {
        auto* reply = pointRequest(id, "media-sessions", {}, selection, key);
        if (reply && selection.value("mode") == "live") {
            QTimer::singleShot(10000, reply, [reply] {
                if (reply->isRunning())
                    reply->abort();
            });
        }
        return reply;
    };
    auto* first = post();
    if (!first)
        return false;
    const auto deliver = [finished = std::move(finished)](QNetworkReply* reply) {
        reply->deleteLater();
        finished(reply);
    };
    const auto revision = point(id).value("access_revision");
    connect(first, &QNetworkReply::finished, this,
            [this, first, id, revision, generation = accessGeneration(), post, deliver] {
                const auto status = first->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                const auto error = first->error();
                const bool interrupted = error == QNetworkReply::RemoteHostClosedError ||
                                         error == QNetworkReply::TimeoutError ||
                                         error == QNetworkReply::TemporaryNetworkFailureError ||
                                         error == QNetworkReply::OperationCanceledError;
                // Recover a committed allocation whose acknowledgement was lost, including after the view closes.
                if (interrupted && (status == 0 || status == 201) && ready() && generation == accessGeneration() &&
                    point(id).value("access_revision") == revision) {
                    if (auto* replay = post()) {
                        first->deleteLater();
                        connect(replay, &QNetworkReply::finished, this, [deliver, replay] { deliver(replay); });
                        return;
                    }
                }
                deliver(first);
            });
    return true;
}

QString SiteAccess::actionFailure(QNetworkReply* reply, QString* cause) const
{
    QString code;
    if (reply->isOpen())
        code = QJsonDocument::fromJson(reply->readAll()).object().value("code").toString();
    if (code.isEmpty() && reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 403)
        code = "forbidden";
    if (cause)
        *cause = code;
    if (!code.isEmpty())
        return describeError(code);
    return QCoreApplication::translate("Shell", "The site could not complete the action.");
}
} // namespace bacuri::vms::client
