#include "app/help_portal.hpp"
#include "app/server_directory.hpp"
#include "site/help.hpp"

namespace bacuri::vms::client
{
void HelpPortal::cancel()
{
    if (auto* previous = pending_.data()) {
        pending_.clear();
        previous->abort();
    }
}

void HelpPortal::open(Workspace* workspace, const QString& address, const QString& language, const QString& theme,
                      const QString& article, const QString& cause)
{
    cancel();
    if (!workspace)
        return;
    const auto& options = workspace->siteOptions();
    const auto origin = workspace->signedIn() ? options.site : ServerDirectory::origin(address);
    const auto url = help_url(origin, language, theme, article, cause);
    if (url.isEmpty()) {
        emit failed(tr("Enter the HTTPS address of the site."));
        return;
    }
    auto request = site_request(url.adjusted(QUrl::RemoveFragment), options.ca_file);
    request.setTransferTimeout(std::chrono::seconds{5});
    // The site may publish a canonical browser hostname for its HTTPS portal.
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::UserVerifiedRedirectPolicy);
    auto* reply = network_.get(request);
    pending_ = reply;
    connect(reply, &QNetworkReply::redirected, this, [reply](const QUrl& target) {
        if (target.scheme() == "https" && target.path() == "/help" && !target.host().isEmpty() &&
            !target.authority().contains('@') && !target.hasQuery() && !target.hasFragment())
            emit reply->redirectAllowed();
        else
            reply->abort();
    });
    boundReply(reply, 256 * 1024);
    connect(reply, &QNetworkReply::finished, this, [this, reply, url, browser = options.browser] {
        reply->deleteLater();
        if (pending_ != reply)
            return;
        pending_.clear();
        if (reply->error() == QNetworkReply::SslHandshakeFailedError)
            emit failed(tr("The site certificate is not trusted."));
        else if (reply->error() != QNetworkReply::NoError ||
                 reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200)
            emit failed(tr("Site help is unavailable. Restore the connection and try again."));
        else {
            QUrl verified = reply->url();
            verified.setFragment(url.fragment());
            if (!open_browser(verified, browser))
                emit failed(tr("The system browser could not be opened."));
        }
    });
}
} // namespace bacuri::vms::client
