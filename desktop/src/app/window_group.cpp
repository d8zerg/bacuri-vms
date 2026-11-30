#include "app/window_group.hpp"
#include "app/navigation.hpp"
#include "app/server_directory.hpp"
#include "app/wall_layout.hpp"
#include "app/window_commands.hpp"
#include <QSettings>
#include <QCryptographicHash>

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
    if (!catalog) {
        checkpoint_.setInterval(500);
        connect(&checkpoint_, &QTimer::timeout, this, [this] {
            for (auto* source : workspaces_)
                savePost(source);
        });
        checkpoint_.start();
    }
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
    connect(source, &Workspace::leavingReady, this, [this, source] { savePost(source); });
    connect(source, &Workspace::layoutsChanged, this, [this, source] { restorePost(source); });
    connect(source, &Workspace::changed, this, [this, source] {
        if (!source->signedIn() || source->signingOut()) {
            restoredPosts_.remove(source);
            lastPlacements_.remove(source);
            for (auto* window : windows_.keys(source))
                lastView_.remove(window);
        }
    });
    return source;
}

void WindowGroup::retire(Workspace* source)
{
    if (!workspaces_.contains(source) || (!finishing_ && windows_.values().contains(source)) ||
        source->exports()->busy() || signingOut_.contains(source))
        return;
    restoredPosts_.remove(source);
    lastPlacements_.remove(source);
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

QQuickWindow* WindowGroup::openExport(const QUrl& bundle, const QUrl& trustedKey)
{
    QQmlComponent component(&engine_);
    component.loadFromModule("Bacuri.Vms.Client.App", "OfflineExportWindow");
    auto* object = component.createWithInitialProperties({{"bundle", bundle}, {"trustedKey", trustedKey}});
    auto* window = qobject_cast<QQuickWindow*>(object);
    if (!window) {
        qWarning() << component.errors();
        delete object;
        return nullptr;
    }
    window->QObject::setParent(&engine_);
    connect(window, SIGNAL(closing(QQuickCloseEvent*)), window, SLOT(deleteLater()));
    window->show();
    return window;
}

void WindowGroup::openOfflineExport(QUrl bundle)
{
    openExport(bundle);
}

void WindowGroup::openWindow()
{
    createWindow(windows_.value(qobject_cast<QQuickWindow*>(sender())));
}

void WindowGroup::presentWall(QQuickWindow* window, const QString& key, const QString& screen, bool fullScreen)
{
    if (auto* target = wallScreen(screen); target && window->screen() != target) {
        window->setScreen(target);
        window->resize(window->size().boundedTo(target->availableGeometry().size()));
        window->setPosition(target->availableGeometry().topLeft());
    }
    QMetaObject::invokeMethod(window, "presentWall", Q_ARG(QVariant, key));
    if (fullScreen)
        if (auto* commands = window->findChild<WindowCommands*>())
            commands->invoke("expand");
}

void WindowGroup::openWallWindow(QString key, QString screen)
{
    auto* source = windows_.value(qobject_cast<QQuickWindow*>(sender()));
    if (!source || !source->ready() || source->index().object(key).value("kind") != "layout")
        return;
    if (auto* window = createWindow(source))
        presentWall(window, key, screen);
}

void WindowGroup::restoreLegacyWalls(Workspace* source)
{
    const auto profile = source->profile({});
    if (profile.isEmpty())
        return;
    const auto layouts = QSettings().value("profiles/" + profile + "/wall-windows").toList();
    if (layouts.isEmpty())
        return;
    QQuickWindow* overview{};
    for (auto* window : windows_.keys(source)) {
        const auto* nav = window->property("navigation").value<Navigation*>();
        if (nav && nav->page() == Navigation::Layout)
            return;
        if (nav && nav->page() == Navigation::Overview)
            overview = window;
    }
    if (!overview)
        return;
    restoringPosts_.insert(source);
    for (const auto& entry : layouts) {
        const auto row = entry.toMap();
        const auto key = row.value("layout").toString();
        if (source->index().object(key).value("kind") != "layout")
            continue;
        auto* window = overview ? std::exchange(overview, nullptr) : createWindow(source);
        if (window)
            presentWall(window, key, row.value("screen").toString(), row.value("fullScreen").toBool());
    }
    restoringPosts_.remove(source);
}

namespace
{
QString stationKey(Workspace* source)
{
    const auto hash = QCryptographicHash::hash(source->address().toUtf8(), QCryptographicHash::Sha256).toHex();
    return "stations/" + QString::fromLatin1(hash) + "/windows";
}
} // namespace

void WindowGroup::restorePost(Workspace* source)
{
    if (!source->ready() || source->loadingLayouts() || restoredPosts_.contains(source))
        return;
    const auto profile = source->profile({});
    if (profile.isEmpty())
        return;
    restoredPosts_.insert(source);
    for (auto* window : creationOrder_)
        if (windows_.value(window) == source) {
            QMetaObject::invokeMethod(window, "checkHandover", Qt::QueuedConnection);
            break;
        }
    // An operator may choose a camera before the layout request finishes.
    for (auto* window : windows_.keys(source))
        if (window->property("operatedBeforeRestore").toBool()) {
            window->setProperty("operatedBeforeRestore", false);
            savePost(source);
            return;
        }
    QSettings settings;
    auto saved = settings.value(stationKey(source), settings.value("profiles/" + profile + "/windows")).toList();
    if (saved.isEmpty()) {
        restoreLegacyWalls(source);
        return;
    }
    QList<QQuickWindow*> existing;
    for (auto* window : creationOrder_)
        if (windows_.value(window) == source)
            existing.append(window);
    if (existing.isEmpty())
        return;
    restoringPosts_.insert(source);
    for (const auto& entry : saved) {
        const auto place = entry.toMap();
        auto* window = existing.isEmpty() ? createWindow(source) : existing.takeFirst();
        if (!window)
            continue;
        if (auto* screen = wallScreen(place.value("screen").toString())) {
            if (window->screen() != screen) {
                window->setScreen(screen);
                window->setPosition(screen->availableGeometry().topLeft());
            }
        }
        QMetaObject::invokeMethod(window, "restoreWorkstation", Q_ARG(QString, place.value("state").toString()));
    }
    restoringPosts_.remove(source);
}

void WindowGroup::savePost(Workspace* source)
{
    if (!source->ready() || !restoredPosts_.contains(source) || restoringPosts_.contains(source) || finishing_)
        return;
    QVariantList placements;
    for (auto* window : creationOrder_) {
        if (windows_.value(window) != source || !window->isVisible())
            continue;
        QString state;
        if (window->property("graphicsSuspended").toBool())
            state = lastView_.value(window);
        else if (!QMetaObject::invokeMethod(window, "workstationState", Q_RETURN_ARG(QString, state)))
            continue;
        if (state.isEmpty())
            continue;
        lastView_.insert(window, state);
        placements.append(QVariantMap{{"screen", wallScreenId(window->screen())}, {"state", state}});
    }
    if (placements.isEmpty() || placements == lastPlacements_.value(source))
        return;
    lastPlacements_[source] = placements;
    QSettings settings;
    settings.setValue("profiles/" + source->profile({}) + "/windows", placements);
    settings.setValue(stationKey(source), placements);
    settings.sync();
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
    if (!show_catalog_) {
        creationOrder_.append(window);
        if (auto* nav = window->property("navigation").value<Navigation*>())
            connect(nav, &Navigation::changed, window, [this, window, source, nav] {
                if (source->ready() && !restoredPosts_.contains(source))
                    window->setProperty("operatedBeforeRestore", true);
                window->setProperty("namedWall", nav->page() == Navigation::Layout);
                QTimer::singleShot(0, window, [this, source] { savePost(source); });
            });
        connect(
            window, &QQuickWindow::sceneGraphInvalidated, window,
            [window] { window->setProperty("graphicsSuspended", true); }, Qt::QueuedConnection);
        connect(
            window, &QQuickWindow::sceneGraphInitialized, window,
            [this, source, window] {
                if (!window->property("graphicsSuspended").toBool())
                    return;
                window->setProperty("graphicsSuspended", false);
                if (source->ready() && !lastView_.value(window).isEmpty())
                    QMetaObject::invokeMethod(window, "restoreWorkstation",
                                              Q_ARG(QString, lastView_.value(window)));
            },
            Qt::QueuedConnection);
        connect(qGuiApp, &QGuiApplication::screenRemoved, window, [window](QScreen* removed) {
            if (!window->property("namedWall").toBool())
                return;
            auto* target = QGuiApplication::primaryScreen();
            if (!target || target == removed)
                return;
            if (!window->screen() || window->screen() == removed)
                window->setScreen(target);
            if (window->visibility() == QWindow::Windowed &&
                !window->screen()->availableGeometry().contains(window->geometry().center()))
                window->setPosition(window->screen()->availableGeometry().topLeft());
        });
    }
    connect(window, &QObject::destroyed, this, [this, window, source] {
        creationOrder_.removeAll(window);
        lastView_.remove(window);
        windows_.remove(window);
        if (!show_catalog_)
            QTimer::singleShot(0, this, [this, source] { retire(source); });
    });
    connect(window, SIGNAL(connectServer(QString, bool)), this, SLOT(connectServer(QString, bool)));
    connect(window, SIGNAL(newWindow()), this, SLOT(openWindow()));
    if (!show_catalog_) {
        connect(window, SIGNAL(newWallWindow(QString, QString)), this, SLOT(openWallWindow(QString, QString)));
        connect(window, SIGNAL(offlineExport(QUrl)), this, SLOT(openOfflineExport(QUrl)));
    }
    connect(window, SIGNAL(closing(QQuickCloseEvent*)), window, SLOT(deleteLater()));
    return window;
}
} // namespace bacuri::vms::client
