#include "site/sign_in.hpp"
#include "site/site_access.hpp"

#include <QDesktopServices>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QProcess>
#include <QRegularExpression>
#include <QDateTime>
#include <QSslCertificate>
#include <QTcpSocket>
#include <QUrlQuery>

namespace bacuri::vms::client
{
namespace
{
constexpr auto callback_path = "/callback";
constexpr qsizetype request_limit = 8192;

// The page the browser shows after it delivered the code to the application.
QByteArray answer(int status, const QString& text)
{
    const auto body = QStringLiteral("<!doctype html><meta charset=\"utf-8\"><title>Bacuri VMS</title><p>%1</p>")
                          .arg(text.toHtmlEscaped())
                          .toUtf8();
    return QByteArray("HTTP/1.1 ") + QByteArray::number(status) + (status == 200 ? " OK" : " Bad Request") +
           "\r\nContent-Type: text/html; charset=utf-8\r\nCache-Control: no-store\r\nConnection: close\r\n"
           "Content-Length: " +
           QByteArray::number(body.size()) + "\r\n\r\n" + body;
}
} // namespace

bool open_browser(const QUrl& url, const QString& command)
{
    return command.isEmpty() ? QDesktopServices::openUrl(url)
                             : QProcess::startDetached(command, {url.toString(QUrl::FullyEncoded)});
}

QSslConfiguration site_tls(const QString& ca_file)
{
    auto tls = QSslConfiguration::defaultConfiguration();
    tls.setPeerVerifyMode(QSslSocket::VerifyPeer);
    if (!ca_file.isEmpty())
        tls.setCaCertificates(QSslCertificate::fromPath(ca_file));
    return tls;
}

QNetworkRequest site_request(const QUrl& url, const QString& ca_file, const QString& token)
{
    QNetworkRequest request(url);
    request.setSslConfiguration(site_tls(ca_file));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    if (!token.isEmpty())
        request.setRawHeader("Authorization", "Bearer " + token.toLatin1());
    return request;
}

SignIn::SignIn(SignInOptions options, QObject* parent)
    : QObject{parent}, options_{std::move(options)}, pkce_{new_pkce()}
{
    connect(&server_, &QTcpServer::newConnection, this, &SignIn::accept);
    timeout_.setSingleShot(true);
    connect(&timeout_, &QTimer::timeout, this, [this] { finish_with(QStringLiteral("sign_in_timeout")); });
}

QUrl SignIn::confirmation_url() const
{
    auto url = options_.site.resolved(QUrl{QStringLiteral("/desktop-sign-in")});
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("code_challenge"), pkce_.challenge);
    query.addQueryItem(QStringLiteral("code_challenge_method"), QStringLiteral("S256"));
    query.addQueryItem(QStringLiteral("redirect_uri"), redirect_);
    query.addQueryItem(QStringLiteral("state"), pkce_.state);
    url.setQuery(query);
    return url;
}

void SignIn::start()
{
    if (phase_ != Phase::Idle)
        return;
    phase_ = Phase::Probing;
    if (!server_.listen(QHostAddress::LocalHost, 0)) {
        finish_with(QStringLiteral("browser_unavailable"));
        return;
    }
    redirect_ = QStringLiteral("http://127.0.0.1:%1%2").arg(server_.serverPort()).arg(callback_path);
    timeout_.start(options_.timeout_seconds * 1000);
    // Verify the selected HTTPS endpoint before handing the sign-in URL to the browser.
    auto* probe = network_.head(site_request(options_.site.resolved(QUrl("/desktop-sign-in")), options_.ca_file));
    connect(probe, &QNetworkReply::finished, this, [this, probe] {
        probe->deleteLater();
        if (phase_ != Phase::Probing) return;
        if (probe->error() == QNetworkReply::SslHandshakeFailedError)
            return finish_with(QStringLiteral("certificate_untrusted"));
        if (!probe->attribute(QNetworkRequest::HttpStatusCodeAttribute).isValid())
            return finish_with(QStringLiteral("site_unreachable"));
        phase_ = Phase::WaitingForCallback;
        const auto url = confirmation_url();
        if (!open_browser(url, options_.browser)) finish_with(QStringLiteral("browser_unavailable"));
    });
}

void SignIn::accept()
{
    while (auto* socket = server_.nextPendingConnection()) {
        connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
        connect(socket, &QTcpSocket::readyRead, this, [this, socket] {
            if (socket->bytesAvailable() > request_limit || !socket->canReadLine()) {
                if (socket->bytesAvailable() > request_limit)
                    socket->abort();
                return;
            }
            const auto callback =
                read_callback(socket->readLine(), QString::fromLatin1(callback_path), pkce_.state);
            if (!callback || phase_ != Phase::WaitingForCallback) {
                // A stray request does not end the sign-in.
                socket->write(answer(400, tr("This address belongs to the sign-in of Bacuri VMS.")));
                socket->disconnectFromHost();
                return;
            }
            phase_ = Phase::Completing;
            server_.close();
            connect(socket, &QTcpSocket::disconnected, this, [this, result = *callback] {
                if (phase_ != Phase::Completing)
                    return;
                if (!result.error.isEmpty())
                    finish_with(QStringLiteral("access_denied"));
                else
                    exchange(result.code);
            });
            socket->write(answer(200, tr("Bacuri VMS received the sign-in. You can close this tab.")));
            socket->disconnectFromHost();
        });
    }
}

void SignIn::exchange(const QString& code)
{
    auto request =
        site_request(options_.site.resolved(QUrl{QStringLiteral("/api/v1/session/desktop")}), options_.ca_file);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    const QJsonObject body{{"code", code}, {"code_verifier", pkce_.verifier}, {"redirect_uri", redirect_}};
    auto* reply = network_.post(request, QJsonDocument{body}.toJson(QJsonDocument::Compact));
    boundReply(reply, 1024 * 1024);
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto json = QJsonDocument::fromJson(reply->readAll()).object();
        if (phase_ == Phase::Finished)
            return;
        static const QRegularExpression tokenFormat(QStringLiteral("^d1\\.[0-9a-f]{64}$"));
        if (status == 201 && json.contains("api_major") && json.value("api_major") != 1) {
            finish_with("incompatible_api");
            return;
        }
        const auto expires = QDateTime::fromString(json.value("expires_at").toString(), Qt::ISODateWithMs);
        if (reply->error() == QNetworkReply::NoError && status == 201 && tokenFormat.match(json.value("token").toString()).hasMatch() &&
            !json.value("user_id").toString().isEmpty() && json.value("site_roles").isArray() &&
            expires.isValid() && expires > QDateTime::currentDateTimeUtc()) {
            phase_ = Phase::Finished;
            timeout_.stop();
            emit signed_in({json.value("token").toString(), json.value("user_id").toString(),
                            json.value("username").toString(), json.value("site_roles").toArray(),
                            json.value("expires_at").toString()});
            return;
        }
        if (reply->error() == QNetworkReply::SslHandshakeFailedError)
            finish_with(QStringLiteral("certificate_untrusted"));
        else if (status == 0)
            finish_with(QStringLiteral("site_unreachable"));
        else
            finish_with(json.value("code").toString(QStringLiteral("internal_error")));
    });
}

void SignIn::finish_with(const QString& cause)
{
    if (phase_ == Phase::Finished)
        return;
    phase_ = Phase::Finished;
    timeout_.stop();
    server_.close();
    emit failed(cause);
}
} // namespace bacuri::vms::client
