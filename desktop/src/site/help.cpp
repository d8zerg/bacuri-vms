#include "site/help.hpp"

#include <QDesktopServices>
#include <QUrlQuery>
#include <QFile>
#include <QJsonDocument>

namespace bacuri::vms::client
{
const QJsonObject& public_site_messages()
{
    static const QJsonObject catalog = [] {
        QFile file(":/site/messages.json");
        if (!file.open(QIODevice::ReadOnly))
            qFatal("Missing site error catalog");
        return QJsonDocument::fromJson(file.readAll()).object();
    }();
    return catalog;
}

QUrl help_url(const QUrl& site, QStringView language, QStringView theme, QStringView article, QStringView cause)
{
    if (!site.isValid() || site.scheme() != "https" || site.host().isEmpty() || site.authority().contains('@') ||
        site.port() == 0 || site.hasQuery() || site.hasFragment() ||
        (!site.path().isEmpty() && site.path() != "/") || (language != u"en" && language != u"ru") ||
        (theme != u"light" && theme != u"dark" && theme != u"system"))
        return {};

    QUrl result = site.resolved(QUrl{QStringLiteral("/help")});
    QUrlQuery fragment;
    fragment.addQueryItem("lang", language.toString());
    fragment.addQueryItem("theme", theme.toString());
    if (!cause.isEmpty() && public_site_messages().contains(cause.toString()))
        fragment.addQueryItem("code", cause.toString());
    else if (cause == u"site_unreachable" || cause == u"certificate_untrusted")
        fragment.addQueryItem("article", "connection-lost");
    else if (!cause.isEmpty() && cause != u"invalid_site" && cause != u"browser_unavailable" &&
             cause != u"sign_in_timeout" && cause != u"access_denied" && cause != u"incompatible_api")
        fragment.addQueryItem("search", "1");
    else if (article == u"sign-in" || article == u"camera-on-map" || article == u"start-monitoring" ||
             article == u"ptz-control" || article == u"archive-playback" || article == u"export-fragment")
        fragment.addQueryItem("article", article.toString());
    else if (!article.isEmpty())
        fragment.addQueryItem("search", "1");
    result.setFragment(fragment.toString());
    return result;
}

bool open_help(const QUrl& site, QStringView language, QStringView theme, QStringView article, QStringView cause)
{
    const auto url = help_url(site, language, theme, article, cause);
    return !url.isEmpty() && QDesktopServices::openUrl(url);
}
} // namespace bacuri::vms::client
