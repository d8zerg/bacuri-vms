#include "app/window_group.hpp"
#include "app/navigation.hpp"
#include "app/server_directory.hpp"
#include <QSettings>

#include "settings/preferences.hpp"
#include "media/video_stream.hpp"

#include <QFontDatabase>
#include <QGuiApplication>
#include <QScreen>
#include <algorithm>

namespace bacuri::vms::client
{
WindowGroup::WindowGroup(SignInOptions options, bool catalog)
    : options_{std::move(options)}, shell_{&engine_}, show_catalog_{catalog}
{
    static const int latin = QFontDatabase::addApplicationFont(":/design/assets/inter-latin.woff2");
    static const int cyrillic = QFontDatabase::addApplicationFont(":/design/assets/inter-cyrillic.woff2");
    if (latin >= 0 && cyrillic >= 0) {
        QFont font = QGuiApplication::font();
        font.setFamily("Inter");
        QGuiApplication::setFont(font);
    }
    static const bool videoItem = VideoStream::registerVideoItem();
    if (!videoItem)
        qWarning("The OpenGL video item is unavailable");
    if (show_catalog_)
        shell_.loadFromModule("Bacuri.Vms.Client.Catalog", "Catalog");
    else
        shell_.loadFromModule("Bacuri.Vms.Client.App", "Shell");
}

WindowGroup::~WindowGroup()
{
    for (auto* window : windows_.keys())
        window->disconnect(this);
}

Workspace* WindowGroup::workspaceFor(const QUrl& site)
{
    for (auto* source : workspaces_)
        if (!source->signingOut() && !signingOut_.contains(source) &&
            ServerDirectory::origin(source->address()) == site)
            return source;
    auto options = options_;
    options.site = site;
    auto* source = new Workspace(options, this);
    workspaces_.insert(source);
    auto* preferences = engine_.singletonInstance<Preferences*>("Bacuri.Vms.Client.Settings", "Preferences");
    auto* directory = engine_.singletonInstance<ServerDirectory*>("Bacuri.Vms.Client.App", "ServerDirectory");
    connect(preferences, &Preferences::languageChanged, source, &Workspace::messageChanged);
    connect(source, &Workspace::authenticated, directory, &ServerDirectory::remember);
    connect(
        source->exports(), &ExportJobs::changed, this, [this, source] { retire(source); }, Qt::QueuedConnection);
    return source;
}

void WindowGroup::retire(Workspace* source)
{
    if (!workspaces_.contains(source) || (!finishing_ && windows_.values().contains(source)) ||
        source->exports()->busy() || signingOut_.contains(source))
        return;
    if (source->signedIn()) {
        signingOut_.insert(source);
        connect(source, &Workspace::changed, this, [this, source] {
            if (source->signingOut() || !signingOut_.remove(source))
                return;
            workspaces_.remove(source);
            if (!windows_.values().contains(source))
                source->deleteLater();
            if (finishing_ && workspaces_.isEmpty())
                QCoreApplication::quit();
        });
        source->signOut();
    } else {
        source->cancel();
        workspaces_.remove(source);
        if (!windows_.values().contains(source))
            source->deleteLater();
        if (finishing_ && workspaces_.isEmpty())
            QCoreApplication::quit();
    }
}

void WindowGroup::finish()
{
    finishing_ = true;
    const auto all = workspaces_;
    if (all.isEmpty())
        QCoreApplication::quit();
    for (auto* source : all)
        retire(source);
}

QQuickWindow* WindowGroup::open(const QVariantList& intents)
{
    auto site = options_.site.isEmpty() ? QSettings().value("site/origin").toUrl() : options_.site;
    return createWindow(show_catalog_ ? nullptr : workspaceFor(ServerDirectory::origin(site.toString())), intents);
}

void WindowGroup::openWindow()
{
    createWindow(windows_.value(qobject_cast<QQuickWindow*>(sender())));
}

void WindowGroup::connectServer(QString address, bool newWindow)
{
    auto* current = qobject_cast<QQuickWindow*>(sender());
    auto* previous = windows_.value(current);
    if (!previous)
        return;
    auto url = ServerDirectory::origin(address);
    if (url.isEmpty()) {
        if (!previous->signedIn())
            previous->signIn(address);
        return;
    }
    if (!newWindow && !previous->signedIn() && previous->address().isEmpty() &&
        windows_.values().count(previous) == 1 && std::ranges::none_of(workspaces_, [&](Workspace* workspace) {
            return workspace->address() == url.toString();
        })) {
        previous->signIn(url.toString());
        return;
    }
    auto* source = workspaceFor(url);
    if (source != previous || newWindow) {
        auto* next = createWindow(source);
        if (!next) {
            retire(source);
            return;
        }
        if (!newWindow) {
            next->setProperty("cameraPanePreference", current->property("cameraPanePreference"));
            next->setScreen(current->screen());
            next->setGeometry(current->geometry());
            next->setVisibility(current->visibility());
            current->close();
        }
        next->requestActivate();
    }
    if (!source->signedIn())
        source->signIn(url.toString());
}

QQuickWindow* WindowGroup::createWindow(Workspace* source, const QVariantList& intents)
{
    finishing_ = false;
    auto* window = qobject_cast<QQuickWindow*>(
        show_catalog_ ? shell_.create()
                      : shell_.createWithInitialProperties({{"workspace", QVariant::fromValue(source)}}));
    if (!window) {
        qCritical().noquote() << shell_.errorString();
        return nullptr;
    }
    if (auto* screen = window->screen()) {
        const auto frame = window->frameMargins();
        // Some window managers publish the title bar size only after mapping the window.
        const QSize decoration(frame.left() + frame.right(), std::max(32, frame.top() + frame.bottom()));
        window->resize(window->size().boundedTo(screen->availableGeometry().size() - decoration));
    }
    if (show_catalog_) {
        source = window->property("workspace").value<Workspace*>();
        auto* preferences = engine_.singletonInstance<Preferences*>("Bacuri.Vms.Client.Settings", "Preferences");
        connect(preferences, &Preferences::languageChanged, source, &Workspace::messageChanged);
    }
    if (!intents.isEmpty()) {
        auto* navigation = window->property("navigation").value<Navigation*>();
        if (!navigation || !navigation->restore(intents)) {
            delete window;
            return nullptr;
        }
        QMetaObject::invokeMethod(window, "restoreFocus");
    }
    window->QObject::setParent(&shell_);
    windows_.insert(window, source);
    connect(window, &QObject::destroyed, this, [this, window, source] {
        windows_.remove(window);
        if (!show_catalog_)
            QTimer::singleShot(0, this, [this, source] { retire(source); });
    });
    connect(window, SIGNAL(connectServer(QString, bool)), this, SLOT(connectServer(QString, bool)));
    connect(window, SIGNAL(newWindow()), this, SLOT(openWindow()));
    connect(window, SIGNAL(closing(QQuickCloseEvent*)), window, SLOT(deleteLater()));
    return window;
}
} // namespace bacuri::vms::client
