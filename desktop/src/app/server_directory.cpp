#include "app/server_directory.hpp"

#include <QDBusArgument>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>
#include <QHostAddress>
#include <QSettings>
#include <QUuid>
#include <algorithm>

namespace bacuri::vms::client
{
namespace
{
const QString service = QStringLiteral("org.freedesktop.Avahi");
const QString browser = service + ".ServiceBrowser";
const QString typeName = QStringLiteral("_bacuri-vms._tcp");
QDBusMessage method(const QString& path, const QString& interface, const QString& name,
                    const QVariantList& args = {})
{
    auto m = QDBusMessage::createMethodCall(service, path, interface, name);
    m.setArguments(args);
    return m;
}
QString key(int interface, int protocol, const QString& name)
{
    return QString::number(interface) + '/' + QString::number(protocol) + '/' + name;
}
} // namespace
QUrl ServerDirectory::origin(const QString& text)
{
    QUrl url(text.trimmed(), QUrl::StrictMode);
    if (!url.isValid() || url.scheme() != "https" || url.host().isEmpty() || url.authority().contains('@') ||
        url.hasQuery() || url.hasFragment() || (!url.path().isEmpty() && url.path() != "/") || url.port() == 0)
        return {};
    url.setPath({});
    if (url.port() == 443)
        url.setPort(-1);
    return url;
}
ServerDirectory::ServerDirectory(QObject* parent) : QObject(parent)
{
    QSettings settings;
    known_ = settings.value("site/servers").toMap();
    preferred_ = origin(settings.value("site/origin").toString()).toString();
    if (!preferred_.isEmpty() && !known_.contains(preferred_))
        known_.insert(preferred_, QUrl(preferred_).authority());
    retry_.setSingleShot(true);
    connect(&retry_, &QTimer::timeout, this, &ServerDirectory::browse);
    auto* watcher = new QDBusServiceWatcher(service, bus_, QDBusServiceWatcher::WatchForOwnerChange, this);
    connect(watcher, &QDBusServiceWatcher::serviceOwnerChanged, this, &ServerDirectory::restart);
    retry_.start(0);
}
ServerDirectory::~ServerDirectory()
{
    if (!path_.isEmpty())
        bus_.asyncCall(method(path_, browser, "Free"));
}
void ServerDirectory::restart()
{
    ++generation_;
    if (!path_.isEmpty()) {
        bus_.disconnect(service, path_, browser, {}, this, nullptr);
        bus_.asyncCall(method(path_, browser, "Free"));
        path_.clear();
    }
    records_.clear();
    emit changed();
    retry_.start(2500);
}
void ServerDirectory::browse()
{
    auto* call =
        new QDBusPendingCallWatcher(bus_.asyncCall(method("/", service + ".Server2", "ServiceBrowserPrepare",
                                                          {-1, -1, typeName, "local", 0u})),
                                    this);
    connect(call, &QDBusPendingCallWatcher::finished, this, [this, call, epoch = generation_] {
        call->deleteLater();
        QDBusPendingReply<QDBusObjectPath> reply = *call;
        if (reply.isError()) {
            if (epoch == generation_)
                retry_.start(5000);
            return;
        }
        auto path = reply.value().path();
        if (epoch != generation_) {
            bus_.asyncCall(method(path, browser, "Free"));
            return;
        }
        path_ = path;
        bus_.connect(service, path, browser, "ItemNew", this,
                     SLOT(found(int, int, QString, QString, QString, uint)));
        bus_.connect(service, path, browser, "ItemRemove", this,
                     SLOT(removed(int, int, QString, QString, QString, uint)));
        bus_.connect(service, path, browser, "Failure", this, SLOT(restart()));
        auto* start = new QDBusPendingCallWatcher(bus_.asyncCall(method(path, browser, "Start")), this);
        connect(start, &QDBusPendingCallWatcher::finished, this, [this, start, epoch] {
            start->deleteLater();
            if (epoch == generation_ && start->isError())
                restart();
        });
    });
}
void ServerDirectory::found(int interface, int protocol, QString name, QString type, QString domain, uint)
{
    if (type != typeName || domain != "local" || records_.size() >= 256)
        return;
    const auto slot = key(interface, protocol, name);
    const auto ticket = ++nextRecord_;
    records_.insert(slot, {ticket, {}, {}});
    auto* call =
        new QDBusPendingCallWatcher(bus_.asyncCall(method("/", service + ".Server", "ResolveService",
                                                          {interface, protocol, name, type, domain, -1, 0u})),
                                    this);
    connect(call, &QDBusPendingCallWatcher::finished, this, [this, call, slot, ticket] {
        call->deleteLater();
        auto it = records_.find(slot);
        if (it == records_.end() || it->generation != ticket)
            return;
        const auto args = call->reply().arguments();
        if (call->isError() || args.size() != 11) {
            records_.erase(it);
            return;
        }
        QMap<QByteArray, QByteArray> fields;
        for (const auto& txt : qdbus_cast<QList<QByteArray>>(args[9])) {
            const auto split = txt.indexOf('=');
            if (split > 0)
                fields.insert(txt.first(split), txt.sliced(split + 1));
        }
        const auto host = QString::fromUtf8(fields["host"] + fields["suffix"]);
        const auto label = QString::fromUtf8(fields["name"]);
        QHostAddress ip(host);
        if (host.isEmpty() || host.compare("localhost", Qt::CaseInsensitive) == 0 ||
            host.endsWith(".localhost", Qt::CaseInsensitive) || ip.isLoopback() || ip.isMulticast() ||
            ip == QHostAddress::AnyIPv4 || ip == QHostAddress::AnyIPv6 ||
            QUuid(QString::fromLatin1(fields["id"])).isNull() || label.trimmed().isEmpty() ||
            std::ranges::any_of(label, [](QChar c) { return !c.isPrint(); }))
            return;
        QUrl url;
        url.setScheme("https");
        url.setHost(host, QUrl::StrictMode);
        url.setPort(args[8].toInt());
        if (origin(url.toString()).isEmpty())
            return;
        it->address = origin(url.toString()).toString();
        it->name = label;
        emit changed();
    });
}
void ServerDirectory::removed(int interface, int protocol, QString name, QString, QString, uint)
{
    if (records_.remove(key(interface, protocol, name)))
        emit changed();
}
QVariantList ServerDirectory::servers() const
{
    auto sites = known_;
    for (const auto& record : records_)
        if (!record.address.isEmpty())
            sites.insert(record.address, record.name);
    QHash<QString, int> counts;
    for (const auto& name : sites)
        ++counts[name.toString()];
    QVariantList rows;
    for (auto it = sites.cbegin(); it != sites.cend(); ++it) {
        auto label = it.value().toString();
        if (counts.value(label) > 1)
            label += " (" + QUrl(it.key()).authority() + ")";
        rows.append(QVariantMap{{"text", label}, {"value", it.key()}});
    }
    std::sort(rows.begin(), rows.end(), [this](const QVariant& a, const QVariant& b) {
        const auto x = a.toMap(), y = b.toMap();
        if ((x["value"] == preferred_) != (y["value"] == preferred_))
            return x["value"] == preferred_;
        auto order = QString::localeAwareCompare(x["text"].toString(), y["text"].toString());
        return order ? order < 0 : x["value"].toString() < y["value"].toString();
    });
    return rows;
}
void ServerDirectory::remember(const QString& address)
{
    const auto url = origin(address);
    if (url.isEmpty())
        return;
    preferred_ = url.toString();
    auto label = known_.value(preferred_, url.authority()).toString();
    for (const auto& record : records_)
        if (record.address == preferred_) {
            label = record.name;
            break;
        }
    known_[preferred_] = label;
    QSettings settings;
    settings.setValue("site/origin", preferred_);
    settings.setValue("site/servers", known_);
    emit changed();
}
} // namespace bacuri::vms::client
