#include "site/site_access.hpp"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QUuid>

namespace bacuri::vms::client
{
bool validMediaId(const QString& id)
{
    return !id.isEmpty() && QUuid::fromString(id).toString(QUuid::WithoutBraces) == id;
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
