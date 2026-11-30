#include "alerts/alert_work.hpp"
#include "maps/map_scene.hpp"
#include "maps/map_management.hpp"
#include "administration/camera_setup.hpp"
#include "administration/site_administration.hpp"
#include "app/navigation.hpp"
#include "app/server_directory.hpp"
#include "archive/archive_player.hpp"
#include "archive/archive_timeline.hpp"
#include "archive/investigation.hpp"
#include "export/offline_export.hpp"
#include "app/window_commands.hpp"
#include "commands/command_time.hpp"
#include <QCryptographicHash>
#include <QProcess>
#include "app/window_group.hpp"
#include "app/investigation_cases.hpp"
#include "app/layout_editor.hpp"
#include "app/shift_handover.hpp"
#include "administration/video_rule_editor.hpp"
#include "app/missed_summary.hpp"
#include "app/wall_layout.hpp"
#include "media/stream_group.hpp"
#include "media/graphics_probe.hpp"
#include "live/live_preview.hpp"
#include "live/wall_preview.hpp"
#include "settings/preferences.hpp"

#include <QAccessible>
#include <QClipboard>
#include <QSignalSpy>
#include <QDBusInterface>
#include <QDesktopServices>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QGuiApplication>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QQmlProperty>
#include <QQuickItem>
#include <QScreen>
#include <QSaveFile>
#include <QSet>
#include <QStyleHints>
#include <QTest>
#include <QThreadPool>

#include <QUrlQuery>

#include <atomic>
#include <cmath>
#include <cstdlib>

#include <gst/gst.h>

void checkFourCameraArchive();

namespace
{
using namespace bacuri::vms::client;

QQuickItem* item(QQuickItem* parent, const QString& name, bool visibleOnly = false)
{
    if (parent->objectName() == name && (!visibleOnly || parent->isVisible()))
        return parent;
    for (auto* child : parent->childItems())
        if (auto* found = item(child, name, visibleOnly))
            return found;
    return nullptr;
}

QString horizontalOverflow(QQuickItem* parent, const QRectF& viewport)
{
    for (auto* control : parent->childItems()) {
        // Geographic markers can straddle the map viewport when the operator pans.
        if (!control->isVisible() || control->objectName().startsWith("map-marker-"))
            continue;
        if (control->inherits("QQuickAbstractButton") || control->inherits("QQuickComboBox") ||
            control->inherits("QQuickTextInput") || control->inherits("QQuickTextEdit") ||
            control->inherits("QQuickSlider")) {
            const auto rect = control->mapRectToScene(QRectF(0, 0, control->width(), control->height()));
            if (rect.left() < viewport.left() - 1 || rect.right() > viewport.right() + 1 || rect.width() < 1)
                return QString("%1 (%2, %3) [%4, %5], viewport [%6, %7]")
                    .arg(control->objectName(), control->metaObject()->className(),
                         control->property("label").toString() + control->property("text").toString())
                    .arg(rect.left()).arg(rect.right()).arg(viewport.left()).arg(viewport.right());
        } else if (const auto overflow = horizontalOverflow(control, viewport); !overflow.isEmpty()) {
            return overflow;
        }
    }
    return {};
}

void checkFormWidth(QQuickWindow* window, QQuickItem* scroll)
{
    QVERIFY(scroll);
    auto* viewport = scroll->property("contentItem").value<QQuickItem*>();
    QVERIFY(viewport);
    const auto region = QRectF(QPointF{}, window->size()).adjusted(-1, -1, 1, 1);
    QVERIFY2(QTest::qWaitFor([&] {
        return viewport->height() > 0 && region.contains(viewport->mapRectToScene(viewport->boundingRect()));
    }), qPrintable(scroll->objectName()));
    const auto overflow = [&] {
        return horizontalOverflow(viewport, viewport->mapRectToScene(viewport->boundingRect())
                                                .intersected(QRectF(QPointF{}, window->size())));
    };
    QVERIFY2(QTest::qWaitFor([&] { return overflow().isEmpty(); }, 1500), qPrintable(overflow()));
}

void checkCompactForm(QQuickWindow* window, const char* scrollName, const char* screenshot)
{
    auto* prefs = qmlEngine(window)->singletonInstance<Preferences*>("Bacuri.Vms.Client.Settings", "Preferences");
    const auto scale = prefs->textScale();
    const auto size = window->size();
    const auto restore = qScopeGuard([&] {
        prefs->setTextScale(scale);
        window->resize(size);
        QCoreApplication::processEvents();
    });
    window->resize(window->minimumWidth(), std::max(440, window->minimumHeight()));
    prefs->setTextScale(2.);
    QTest::qWait(160);
    checkFormWidth(window, item(window->contentItem(), scrollName, true));
    QVERIFY(window->grabWindow().save(QDir(qEnvironmentVariable("BACURI_SHELL_REPORT")).filePath(screenshot)));
}

void selectOption(QQuickWindow* window, QQuickItem* choice, int index)
{
    QVERIFY(choice && choice->isVisible());
    choice->forceActiveFocus(Qt::TabFocusReason);
    QTest::keyClick(window, Qt::Key_Space);
    auto* popup = choice->property("popup").value<QObject*>();
    QVERIFY(popup && QTest::qWaitFor([&] { return popup->property("opened").toBool(); }));
    QTest::keyClick(window, Qt::Key_Home);
    for (int i = 0; i < index; ++i)
        QTest::keyClick(window, Qt::Key_Down);
    QTest::keyClick(window, Qt::Key_Return);
    QCOMPARE(choice->property("currentIndex").toInt(), index);
}

QJsonObject tree(QAccessibleInterface* node)
{
    QJsonArray children;
    for (int i = 0; i < node->childCount(); ++i) {
        auto* child = node->child(i);
        if (child && !child->state().invisible)
            children.append(tree(child));
    }
    QJsonObject result{
        {"role", QAccessible::staticMetaObject.enumerator(QAccessible::staticMetaObject.indexOfEnumerator("Role"))
                     .valueToKey(node->role())},
        {"name", node->text(QAccessible::Name)},
        {"children", children}};
    if (node->role() == QAccessible::ComboBox)
        result.insert("description", node->text(QAccessible::Description));
    return result;
}

void capture(QQuickWindow* window, const QString& name, const QString& expected, QPoint cursor = {1, 1})
{
    QTest::mouseMove(window, cursor);
    QTest::qWait(140);
    QCoreApplication::processEvents();
    const QDir dir(qEnvironmentVariable("BACURI_SHELL_REPORT"));
    QImage image;
    QVERIFY(QTest::qWaitFor([&] {
        image = window->grabWindow();
        return image.size() == (window->size() * window->devicePixelRatio());
    }));
    QVERIFY(image.save(dir.filePath(name + ".png")));
    for (const auto* form : {"adminScroll", "commandScroll", "alertTaskScroll"})
        if (auto* scroll = item(window->contentItem(), form, true))
            checkFormWidth(window, scroll);
    auto* root = QAccessible::queryAccessibleInterface(window);
    QVERIFY(root);
    auto structure = tree(root);
    QJsonArray order;
    auto* start = window->contentItem();
    QSet<QQuickItem*> seen;
    for (auto* next = start->nextItemInFocusChain(true); next && !seen.contains(next);
         next = next->nextItemInFocusChain(true)) {
        seen.insert(next);
        if (!next->isVisible() || !next->isEnabled() || !next->activeFocusOnTab())
            continue;
        auto* accessible = QAccessible::queryAccessibleInterface(next);
        if (accessible)
            order.append(
                QJsonObject{{"name", accessible->text(QAccessible::Name)}, {"object", next->objectName()}});
    }
    structure.insert("focusOrder", order);
    if (name.startsWith("playback-")) {
        auto* media = item(window->contentItem(), "mediaSurface");
        QVERIFY(media && media->isVisible());
        const auto logical = media->mapRectToScene(media->boundingRect());
        const auto dpr = window->devicePixelRatio();
        structure.insert("videoRect", QJsonArray{qRound(logical.x() * dpr), qRound(logical.y() * dpr),
                                                 qRound(logical.width() * dpr), qRound(logical.height() * dpr)});
    }
    const auto bytes = QJsonDocument(structure).toJson();
    QVERIFY2(bytes.contains(expected.toUtf8()), bytes.constData());
    QFile file(dir.filePath(name + ".json"));
    QVERIFY(file.open(QFile::WriteOnly));
    QCOMPARE(file.write(bytes), bytes.size());
}

class ShellTest : public QObject
{
    Q_OBJECT
  public slots:
    void confirm(const QUrl& url)
    {
        if (url.path() == "/help") {
            helpVisits_.append(url);
            return;
        }
        const QUrlQuery query(url);
        QUrl callback(query.queryItemValue("redirect_uri", QUrl::FullyDecoded));
        QUrlQuery answer;
        answer.addQueryItem("state", query.queryItemValue("state"));
        answer.addQueryItem("code", "test-code");
        callback.setQuery(answer);
        auto* reply = browser_.get(QNetworkRequest(callback));
        connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
    }

  private:
    QNetworkAccessManager browser_;
    QList<QUrl> helpVisits_;

  private slots:
    void init()
    {
        QTest::failOnWarning(QRegularExpression("qrc:|QQml|Binding loop|recursive rearrange|Untrusted OpenGL"));
    }
    void modelsAndIntents()
    {
        QVERIFY(SearchMatcher("`krf").matches("ёлка"));
        PointModel model;
        const QVariantMap gate{{"id", "g"}, {"name", "Ворота Gate"}, {"recording", "current"}};
        const QVariantMap hall{{"id", "h"}, {"name", "Hall"}};
        model.apply({gate, hall});
        const QPersistentModelIndex index = model.index(0);
        PointFilterModel proxy;
        proxy.setSourceModel(&model);
        for (const auto& query : {"djhjnf", "ворта", "gte", "Gtae", "Gate"}) {
            proxy.setQuery(query);
            QCOMPARE(proxy.count(), QString(query) == "gte" ? 0 : 1);
        }
        auto changed = gate;
        changed["name"] = "South";
        model.apply({changed});
        QVERIFY(index.isValid());
        QCOMPARE(model.rowFor("g"), 0);
        QCOMPARE(proxy.count(), 0);
        QCOMPARE(model.lookup("g").value("name"), "South");
        QVariantList fleet;
        for (int id = 0; id < 4096; ++id)
            fleet.append(QVariantMap{{"id", QString::number(id)}, {"name", QString("Camera %1").arg(id)}});
        model.apply(fleet);
        const QPersistentModelIndex selected = model.index(model.rowFor("4095"));
        const auto before = model.version();
        model.apply(fleet);
        QCOMPARE(model.version(), before);
        fleet.removeFirst();
        model.apply(fleet);
        QVERIFY(selected.isValid());
        QCOMPARE(selected.row(), model.rowFor("4095"));
        proxy.setQuery("Сфьукф");
        QCOMPARE(proxy.count(), 4095);
        QCOMPARE(proxy.idAt(proxy.rowFor("4095")), "4095");
        Navigation nav;
        nav.push(Navigation::Point, "g", {{"role", "point"}, {"id", "g"}});
        nav.push(Navigation::Settings, "", {{"role", "control"}, {"id", "back"}});
        WindowGroup windows({}, true);
        auto* restored = windows.open(nav.save());
        QVERIFY(restored);
        auto* intents = restored->property("navigation").value<Navigation*>();
        QVERIFY(intents);
        QCOMPARE(intents->save(), nav.save());
        Navigation copy;
        QVERIFY(copy.restore(nav.save()));
        copy.back();
        QCOMPARE(copy.pointId(), "g");
        QCOMPARE(copy.focusTarget().value("id"), "back");
        copy.back();
        QCOMPARE(copy.focusTarget().value("id"), "g");
        QVERIFY(!copy.restore({QVariantMap{{"page", "bogus"}}}));
    }

    void componentPreview()
    {
        WindowGroup group({}, true);
        auto* window = group.open();
        QVERIFY(window && QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        auto* button = item(window->contentItem(), "componentPreview");
        QVERIFY(button);
        button->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(window, Qt::Key_Space);
        auto* component = item(window->contentItem(), "previewComponent");
        auto* state = item(window->contentItem(), "previewState");
        auto* loader = item(window->contentItem(), "previewItem");
        QVERIFY(component && state && loader);
        QCOMPARE(component->property("count").toInt(), 10);
        QCOMPARE(state->property("count").toInt(), 5);
        for (int type = 0; type < component->property("count").toInt(); ++type) {
            QVERIFY(component->setProperty("currentIndex", type));
            for (int scenario = 0; scenario < 5; ++scenario) {
                QVERIFY(state->setProperty("currentIndex", scenario));
                auto* example = loader->property("item").value<QQuickItem*>();
                QVERIFY(example && example->isVisible());
                QCOMPARE(example->isEnabled(), scenario == 0);
            }
        }
    }

    void inputLatency()
    {
        WindowGroup group({}, true);
        QJsonArray reports;
        const QList<QQuickWindow*> windows{group.open(), group.open()};
        for (int w = 0; w < windows.size(); ++w) {
            auto* window = windows[w];
            QVERIFY(window);
            window->requestActivate();
            QVERIFY(QTest::qWaitForWindowActive(window));
            auto* field = item(window->contentItem(), "filter");
            QVERIFY(field);
            field->forceActiveFocus(Qt::TabFocusReason);
            std::atomic_int requested{}, synchronized{}, presented{};
            std::atomic_llong elapsed{};
            QElapsedTimer timer;
            auto sync = connect(
                window, &QQuickWindow::afterSynchronizing, window, [&] { synchronized.store(requested.load()); },
                Qt::DirectConnection);
            auto swap = connect(
                window, &QQuickWindow::frameSwapped, window,
                [&] {
                    int frame = synchronized.load();
                    if (frame > presented.load()) {
                        elapsed.store(timer.nsecsElapsed());
                        presented.store(frame);
                    }
                },
                Qt::DirectConnection);
            QList<double> samples;
            for (int i = 1; i <= 100; ++i) {
                timer.start();
                QTest::keyClick(window, i % 2 ? Qt::Key_X : Qt::Key_Backspace);
                requested.store(i);
                window->update();
                if (!QTest::qWaitFor([&] { return presented.load() == i; }, 2000)) {
                    disconnect(sync);
                    disconnect(swap);
                    QFAIL("No presented frame after input");
                }
                samples.append(double(elapsed.load()) / 1e6);
            }
            disconnect(sync);
            disconnect(swap);
            std::ranges::sort(samples);
            reports.append(QJsonObject{
                {"window", w + 1}, {"samples", samples.size()}, {"p95_ms", samples[94]}, {"p99_ms", samples[98]}});
        }
        QFile report(QDir(qEnvironmentVariable("BACURI_SHELL_REPORT")).filePath("input-latency.json"));
        QVERIFY(report.open(QFile::WriteOnly));
        report.write(QJsonDocument(reports).toJson());
        for (const auto sample : reports) {
            const auto stats = sample.toObject();
            QVERIFY2(stats["p95_ms"].toDouble() <= 100 && stats["p99_ms"].toDouble() <= 150,
                     qPrintable(QString::fromUtf8(QJsonDocument(stats).toJson())));
        }
    }

    void largePalette()
    {
        class LargeWorkspace : public Workspace
        {
          public:
            using Workspace::setCommandObjects;
            using Workspace::update;
            bool signedIn() const override
            {
                return true;
            }
            void loadCommandObjects() override {}
        } workspace;
        QVariantList points, alerts;
        for (int i = 0; i < 10000; ++i) {
            const auto id = QString::number(i);
            points.append(QVariantMap{{"id", id},
                                      {"name", "Ворота " + id},
                                      {"site_id", "large"},
                                      {"connection", "online"},
                                      {"recording", "current"}});
        }
        workspace.points()->apply(points);
        for (int i = 0; i < 50000; ++i) {
            const auto id = QString::number(i);
            alerts.append(
                QVariantMap{{"kind", "alert"}, {"site", "large"}, {"id", id}, {"name", "Парковка " + id}});
        }
        workspace.setCommandObjects(alerts);
        workspace.update(Workspace::Ready);
        WindowGroup group({}, false);
        QQmlComponent shell(&group.engine());
        shell.loadFromModule("Bacuri.Vms.Client.App", "Shell");
        std::unique_ptr<QQuickWindow> window(qobject_cast<QQuickWindow*>(
            shell.createWithInitialProperties({{"workspace", QVariant::fromValue<Workspace*>(&workspace)}})));
        QVERIFY2(window, qPrintable(shell.errorString()));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window.get()));
        auto* commands = window->findChild<WindowCommands*>("commandRegistry");
        QSignalSpy swap(window.get(), &QQuickWindow::frameSwapped);
        QElapsedTimer clock;
        clock.start();
        QTest::keyClick(window.get(), Qt::Key_K, Qt::ControlModifier);
        auto* list = item(window->contentItem(), "commandResults");
        QVERIFY(list &&
                QTest::qWaitFor([&] { return list->isVisible() && list->property("count").toInt() == 50; }));
        window->update();
        QVERIFY(QTest::qWaitFor([&] { return swap.count() > 0; }));
        const auto first = clock.elapsed();
        clock.restart();
        const auto matches = commands->search("vorota 9999");
        const auto typed = clock.elapsed();
        QVERIFY(!matches.isEmpty());
        QCOMPARE(matches.first().toMap().value("key").toString(), "point/9999");
        QVERIFY(!commands->search("parkovka").isEmpty());
        QFile report(QDir(qEnvironmentVariable("BACURI_SHELL_REPORT")).filePath("large-palette.json"));
        QVERIFY(report.open(QIODevice::WriteOnly));
        report.write(QJsonDocument(QJsonObject{{"points", 10000},
                                               {"alerts", 50000},
                                               {"first_results_frame_ms", first},
                                               {"typed_search_ms", typed}})
                         .toJson());
    }
    void commandProfiles()
    {
        const QString first = "test-user-1-site-1", second = "test-user-1-site-2", other = "test-user-2-site-1";
        {
            CommandRegistry registry;
            registry.bind(first, "archive", "Alt+J");
            registry.remember(first, "point/gate");
            registry.remember(first, "point/gate");
            registry.remember(second, "point/lobby");
        }
        CommandRegistry restored;
        QCOMPARE(restored.bindings(first).value("archive").toString(), "Alt+J");
        QCOMPARE(restored.usage(first, "point/gate").count, 2);
        QCOMPARE(restored.usage(second, "point/gate").count, 0);
        QCOMPARE(restored.usage(second, "point/lobby").count, 1);
        QVERIFY(restored.bindings(second).isEmpty());
        QVERIFY(restored.bindings(other).isEmpty());
        QCOMPARE(restored.usage(other, "point/gate").count, 0);
    }
    void commandTimes()
    {
        const QTimeZone zone("Europe/Moscow");
        const auto now = QDateTime::fromString("2020-02-03T00:15:00+03:00", Qt::ISODate);
        for (const auto& text : {"14:30", "14:30 MSK", "вчера 14:30", "yesterday 2:30pm"}) {
            const auto time = commandTime(text, zone, now);
            QCOMPARE(time.toString(Qt::ISODate), "2020-02-02T11:30:00Z");
        }
        QCOMPARE(commandTime("-10m", zone, now), now.addSecs(-600));
        const auto range = commandInterval("23:50+5m", zone, now);
        QCOMPARE(range.start.secsTo(range.end), 300);
        const auto midnight = commandInterval("23:50/00:05", zone, now);
        QCOMPARE(midnight.start.secsTo(midnight.end), 900);
        const auto yesterday = commandInterval("вчера 14:30/yesterday 2:35pm", zone, now);
        QCOMPARE(yesterday.start.secsTo(yesterday.end), 300);
        const auto duringEvent = QDateTime::fromString("2020-02-03T14:32:00+03:00", Qt::ISODate);
        const auto ongoing = commandInterval("14:30/14:35", zone, duringEvent);
        QCOMPARE(ongoing.start.toString(Qt::ISODate), "2020-02-03T11:30:00Z");
        QCOMPARE(ongoing.end, duringEvent.toUTC());
        QCOMPARE(commandInterval("14:30+5m", zone, duringEvent).end, ongoing.end);
        const auto earlierDay = commandInterval("14:33/14:35", zone, duringEvent);
        QCOMPARE(earlierDay.start.toString(Qt::ISODate), "2020-02-02T11:33:00Z");
        QCOMPARE(earlierDay.end.toString(Qt::ISODate), "2020-02-02T11:35:00Z");
        const QTimeZone berlin("Europe/Berlin");
        const auto fall = QDateTime::fromString("2020-10-25T16:00:00Z", Qt::ISODate);
        QVERIFY(!commandTime("02:30", berlin, fall).isValid());
        QVERIFY(commandTime("2020-10-25T02:30:00+01:00", berlin, fall).isValid());
        QVERIFY(!commandTime("24:80", zone, now).isValid());
    }
    void commandWorkflow()
    {
        WindowGroup group(
            {QUrl(qEnvironmentVariable("BACURI_TEST_SITE")), qEnvironmentVariable("BACURI_TEST_CA"), {}, 8},
            false);
        auto* preferences =
            group.engine().singletonInstance<Preferences*>("Bacuri.Vms.Client.Settings", "Preferences");
        preferences->setLanguage("en");
        preferences->setTextScale(1.);
        preferences->setTheme("light");
        auto* first = group.open();
        auto* window = group.open();
        QVERIFY(first && window);
        auto* registry = window->findChild<WindowCommands*>("commandRegistry");
        auto* peer = first->findChild<WindowCommands*>("commandRegistry");
        auto* panel = window->findChild<QObject*>("commandPanel");
        auto* nav = window->property("navigation").value<Navigation*>();
        auto* site = window->property("workspace").value<Workspace*>();
        QVERIFY(registry && peer && panel && nav && site);
        auto find = [&](const QString& term, const QString& prefix) {
            for (const auto& row : registry->search(term)) {
                const auto key = row.toMap().value("key").toString();
                if (key.startsWith(prefix))
                    return key;
            }
            return QString{};
        };
        QVERIFY(find("Gate", "point/").isEmpty());
        QDesktopServices::setUrlHandler("https", this, "confirm");
        site->signIn(site->address());
        QVERIFY(QTest::qWaitFor([&] { return site->state() == Workspace::Ready; }));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QElapsedTimer timer;
        timer.start();
        QSignalSpy swaps(window, &QQuickWindow::frameSwapped);
        QTest::keyClick(window, Qt::Key_K, Qt::ControlModifier);
        auto* query = item(window->contentItem(), "commandQuery");
        auto* list = item(window->contentItem(), "commandResults");
        QVERIFY(query && list);
        QVERIFY(QTest::qWaitFor(
            [&] { return query->hasActiveFocus() && list->isVisible() && list->property("count").toInt() > 0; }));
        window->update();
        QVERIFY(swaps.wait(1000));
        const auto paletteMs = timer.elapsed();
        QVERIFY(QTest::qWaitFor([&] { return site->index().objects().size() == 3; }));
        QVERIFY(!find("Entrance", "layout/").isEmpty());
        QVERIFY(!find("alarm", "alert/").isEmpty());
        QVERIFY(!find("CASE-72", "case/").isEmpty());
        QVERIFY(!find("screen", "screen/").isEmpty());
        QVERIFY(find("forbidden-alarm", "alert/").isEmpty());
        const auto signalFeed = [&](QString name) {
            QFile signal(QDir(qEnvironmentVariable("BACURI_COMMAND_FILES")).filePath(name));
            return signal.open(QIODevice::WriteOnly);
        };
        QVERIFY(signalFeed("upsert"));
        QVERIFY(QTest::qWaitFor([&] { return !find("streamed", "alert/").isEmpty(); }));
        QVERIFY(signalFeed("remove"));
        QVERIFY(QTest::qWaitFor([&] { return find("streamed", "alert/").isEmpty(); }));
        QCOMPARE(find("Пфеу", "point/"), find("Gate", "point/"));
        QCOMPARE(find("Gtae", "point/"), find("Gate", "point/"));
        auto paste = [&](const QString& text) {
            QGuiApplication::clipboard()->setText(text);
            QTest::keyClick(window, Qt::Key_A, Qt::ControlModifier);
            QTest::keyClick(window, Qt::Key_V, Qt::ControlModifier);
        };
        QSignalSpy archive(registry, &WindowCommands::archiveLoaded);
        paste("Gate A @ 2000-01-01T12:15:00Z");
        capture(window, "command-palette-en", "Camera · Gate A");
        auto* panelBackground = panel->property("background").value<QQuickItem*>();
        QVERIFY(panelBackground);
        const auto lightPanel = panelBackground->property("color").value<QColor>();
        preferences->setTheme("dark");
        QVERIFY(QTest::qWaitFor([&] { return panelBackground->property("color").value<QColor>() != lightPanel; }));
        capture(window, "command-palette-dark-en", "Camera · Gate A");
        QVERIFY(query->hasActiveFocus());
        preferences->setTheme("light");
        timer.restart();
        QTest::keyClick(window, Qt::Key_Return);
        QVERIFY(QTest::qWaitFor([&] { return archive.size() == 1; }));
        QCOMPARE(panel->property("mode").toString(), "intervals");
        QCOMPARE(archive.last()[1].toString().mid(11), "12:15:00.000Z");
        QVERIFY(archive.last()[2].toList().size() == 1);
        const auto recorded = archive.last()[2].toList().first().toMap();
        QVERIFY(recorded.value("mixed_quality").toBool());
        QCOMPARE(recorded.value("interval").toMap().value("end").toString().mid(11), "12:16:00.000Z");
        const auto archiveMs = timer.elapsed();
        const auto id = nav->pointId();
        QCOMPARE(nav->page(), Navigation::Point);
        QTest::keyClick(window, Qt::Key_Escape);
        QVERIFY(QTest::qWaitFor([&] { return !panel->property("visible").toBool(); }));
        const auto firstKey = registry->search("").first().toMap().value("key").toString();
        QVERIFY(firstKey.startsWith("command/"));
        QVERIFY(!registry->setBinding("archive", "Ctrl+K").isEmpty());
        QVERIFY(!registry->setBinding("archive", "Ctrl+C").isEmpty());
        registry->invoke("bindings");
        QCOMPARE(nav->page(), Navigation::Settings);
        auto* disclosure = item(window->contentItem(), "shortcutDisclosure");
        auto* table = item(window->contentItem(), "shortcutTable");
        QVERIFY(disclosure && table);
        QVERIFY(QTest::qWaitFor([&] { return table->isVisible() && disclosure->hasActiveFocus(); }));
        QVERIFY(!panel->property("visible").toBool());
        QTest::keyClick(window, Qt::Key_Space);
        QVERIFY(!table->isVisible());
        QTest::keyClick(window, Qt::Key_Space);
        QVERIFY(table->isVisible());
        capture(window, "shortcut-table-en", "Change shortcut for Command palette");
        auto* edit = item(table, "shortcut-archive");
        QVERIFY(edit);
        edit->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(window, Qt::Key_Space);
        QTest::keyClick(window, Qt::Key_K, Qt::ControlModifier);
        QCOMPARE(nav->page(), Navigation::Settings);
        QCOMPARE(edit->property("text").toString(), "Press a shortcut");
        const auto accessibleTable = tree(QAccessible::queryAccessibleInterface(table));
        QVERIFY(QJsonDocument(accessibleTable).toJson().contains("Already assigned to Command palette."));
        QVERIFY(!panel->property("visible").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QCOMPARE(nav->page(), Navigation::Settings);
        QCOMPARE(edit->property("text").toString(), "Unassigned");
        QTest::keyClick(window, Qt::Key_Space);
        QTest::keyClick(window, Qt::Key_J, Qt::ControlModifier | Qt::AltModifier);
        QCOMPARE(edit->property("text").toString(), "Ctrl+Alt+J");
        auto* reset = item(table, "restore-archive");
        QVERIFY(reset && reset->isVisible());
        reset->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(window, Qt::Key_Space);
        QCOMPARE(edit->property("text").toString(), "Unassigned");
        QVERIFY(!reset->isVisible() && edit->hasActiveFocus());
        QTest::keyClick(window, Qt::Key_Space);
        QTest::keyClick(window, Qt::Key_J, Qt::ControlModifier | Qt::AltModifier);
        QTest::keyClick(window, Qt::Key_Escape);
        QCOMPARE(nav->page(), Navigation::Point);
        QCOMPARE(peer->entries()["archive"].toMap()["bindings"].toStringList().first(), "Ctrl+Alt+J");
        QVERIFY(site->registry()->bindings(site->profile(id)).contains("archive"));
        QTest::keyClick(window, Qt::Key_J, Qt::ControlModifier | Qt::AltModifier);
        QVERIFY(QTest::qWaitFor([&] { return panel->property("mode").toString() == "archive"; }));
        QTest::keyClick(window, Qt::Key_Escape);
        auto* area = item(window->contentItem(), "cameraContextArea");
        QVERIFY(area && area->isVisible());
        const auto center = area->mapToScene(area->boundingRect().center()).toPoint();
        QSignalSpy tools(registry, &WindowCommands::tool);
        QTest::mousePress(window, Qt::RightButton, {}, center);
        QTest::mouseRelease(window, Qt::RightButton, {}, center + QPoint(60, 0));
        QVERIFY(QTest::qWaitFor([&] { return tools.size() == 1; }));
        QCOMPARE(tools.last()[0], "archive");
        QTest::keyClick(window, Qt::Key_Escape);
        QTest::mouseClick(window, Qt::RightButton, {}, center);
        auto* action = item(window->contentItem(), "radial-archive");
        QVERIFY2(QTest::qWaitFor([&] { return action && action->isVisible(); }),
                 qPrintable(QString("radial %1, panel %2, page %3")
                                .arg(item(window->contentItem(), "cameraMenu")->isVisible())
                                .arg(panel->property("visible").toBool())
                                .arg(nav->page())));
        QCOMPARE(action->property("shortcutHint").toString(), "Ctrl+Alt+J");
        auto* menu = item(window->contentItem(), "cameraMenu");
        auto* description = item(menu, "radialDescription");
        QVERIFY(description && description->isVisible());
        const QPoint hub =
            menu->mapToScene({menu->property("cx").toDouble(), menu->property("cy").toDouble()}).toPoint();
        const int radius = qRound(menu->property("outerRadius").toDouble()) - 6;
        const QPoint archiveSector = hub + QPoint(radius, 0);
        QVERIFY(!action->contains(action->mapFromScene(archiveSector)));
        QTest::mouseMove(window, hub - QPoint(0, radius));
        QVERIFY(QTest::qWaitFor([&] { return description->property("text") == "Save the current frame"; }));
        QTest::mouseClick(window, Qt::LeftButton, {}, hub - QPoint(0, radius));
        QVERIFY(menu->isVisible());
        QCOMPARE(tools.size(), 1);
        QTest::mouseMove(window, archiveSector);
        QVERIFY(QTest::qWaitFor([&] { return description->property("text") == "Open the camera archive"; }));
        auto* ring = item(menu, "cameraActionRing");
        QVERIFY(ring);
        const auto sectorPixel = hub + QPoint(radius - 6, 0);
        const auto pointerRadius = menu->property("innerRadius").toDouble() * 0.93;
        const auto archivePointer = hub + QPoint(qRound(pointerRadius), 0);
        const auto diagonal = qRound(pointerRadius / std::sqrt(2.));
        const auto fullScreenPointer = hub + QPoint(diagonal, -diagonal);
        auto selectedArchive = [&] {
            const auto image = window->grabWindow();
            const auto scale = window->devicePixelRatio();
            return image.pixelColor(sectorPixel * scale).rgb() ==
                       ring->property("highlight").value<QColor>().rgb() &&
                   image.pixelColor(archivePointer * scale).rgb() ==
                       ring->property("focusOutline").value<QColor>().rgb();
        };
        QVERIFY(QTest::qWaitFor(selectedArchive));
        capture(window, "camera-actions-en", "Open archive", archiveSector);
        QTest::keyClick(window, Qt::Key_Left);
        QCOMPARE(description->property("text").toString(), "Show camera full screen");
        QVERIFY(QTest::qWaitFor([&] {
            const auto image = window->grabWindow();
            const auto scale = window->devicePixelRatio();
            const auto outline = ring->property("focusOutline").value<QColor>().rgb();
            return image.pixelColor(fullScreenPointer * scale).rgb() == outline &&
                   image.pixelColor(archivePointer * scale).rgb() != outline;
        }));
        QTest::keyClick(window, Qt::Key_Right);
        QVERIFY(QTest::qWaitFor(selectedArchive));
        const auto lightInk = description->property("color").value<QColor>();
        preferences->setTheme("dark");
        QVERIFY(QTest::qWaitFor([&] { return description->property("color").value<QColor>() != lightInk; }));
        QVERIFY(QTest::qWaitFor(selectedArchive));
        capture(window, "camera-actions-dark-en", "Open archive", archiveSector);
        QCOMPARE(menu->property("selection").toString(), "archive");
        preferences->setTheme("light");
        QTest::mouseClick(window, Qt::LeftButton, {}, archiveSector);
        QVERIFY(QTest::qWaitFor([&] { return tools.size() == 2; }));
        QCOMPARE(tools.last(), tools.first());
        QTest::keyClick(window, Qt::Key_Escape);
        QTest::mousePress(window, Qt::RightButton, {}, center);
        QVERIFY(QTest::qWaitFor([&] { return action->isVisible(); }));
        QTest::mouseRelease(window, Qt::RightButton, {}, archiveSector);
        QVERIFY(QTest::qWaitFor([&] { return tools.size() == 3; }));
        QCOMPARE(tools.last(), tools.first());
        QTest::keyClick(window, Qt::Key_Escape);
        QTest::keyClick(window, Qt::Key_Menu);
        QVERIFY(QTest::qWaitFor([&] { return action->isVisible(); }));
        QTest::keyClick(window, Qt::Key_Escape);
        QTest::keyClick(window, Qt::Key_F10, Qt::ShiftModifier);
        QVERIFY(QTest::qWaitFor([&] { return action->isVisible(); }));
        QCOMPARE(description->property("text").toString(), "Show camera full screen");
        QTest::keyClick(window, Qt::Key_Right);
        QCOMPARE(description->property("text").toString(), "Open the camera archive");
        QTest::keyClick(window, Qt::Key_Return);
        QVERIFY(QTest::qWaitFor([&] { return !action->isVisible(); }));
        QTest::keyClick(window, Qt::Key_Escape);
        QCOMPARE(registry->setBinding("archive", "", true), QString{});
        QSignalSpy feedback(registry, &WindowCommands::feedback);
        registry->pointAction("bookmark", id, "12:15", "", "Shift note");
        const auto bookmark = find("Shift note", "bookmark/");
        QVERIFY(!bookmark.isEmpty());
        registry->choose(bookmark);
        QVERIFY(QTest::qWaitFor([&] { return archive.size() == 2; }));
        QTest::keyClick(window, Qt::Key_Escape);
        auto* timeline = item(window->contentItem(), "timelinePosition");
        QVERIFY(timeline && timeline->isVisible());
        timeline->forceActiveFocus();
        const auto beforeStep = QDateTime::fromString(registry->archiveTime(), Qt::ISODateWithMs);
        QTest::keyClick(window, Qt::Key_Left);
        QVERIFY(QTest::qWaitFor([&] {
            return QDateTime::fromString(registry->archiveTime(), Qt::ISODateWithMs) == beforeStep.addSecs(-60);
        }));
        QVERIFY(!panel->property("visible").toBool());
        registry->pointAction("ptz", id, "right");
        QCOMPARE(feedback.last().first().toString(), "This action is unavailable.");
        auto* camera = item(window->contentItem(), "cameraCard");
        QVERIFY(camera);
        auto* cameraInput = item(camera, "cameraInput");
        QVERIFY(cameraInput);
        cameraInput->forceActiveFocus();
        QCOMPARE(window->activeFocusItem(), cameraInput);
        auto motionLog = [] {
            QFile file(QDir(qEnvironmentVariable("BACURI_COMMAND_FILES")).filePath("ptz.log"));
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
        };
        QTest::keyPress(window, Qt::Key_Left);
        QVERIFY2(QTest::qWaitFor([&] { return motionLog().count("left") >= 2; }),
                 qPrintable(QString("PTZ log %1; focus %2; modal %3")
                                .arg(QString::fromUtf8(motionLog()), window->activeFocusItem()->objectName())
                                .arg(registry->property("modal").toBool())));
        QVERIFY(!motionLog().contains("stop"));
        QTest::keyRelease(window, Qt::Key_Left);
        QVERIFY(QTest::qWaitFor([&] { return motionLog().contains("stop"); }));
        const auto movesBeforeDeactivate = motionLog().count("left");
        QTest::keyPress(window, Qt::Key_Left);
        QVERIFY(QTest::qWaitFor([&] { return motionLog().count("left") > movesBeforeDeactivate; }));
        const auto stopsBeforeDeactivate = motionLog().count("stop");
        first->requestActivate();
        QVERIFY(QTest::qWaitFor([&] { return !window->isActive(); }));
        QVERIFY(QTest::qWaitFor([&] { return motionLog().count("stop") > stopsBeforeDeactivate; }));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QTest::keyRelease(window, Qt::Key_Left);
        const auto cardCenter = camera->mapToScene(camera->boundingRect().center()).toPoint();
        const QList<QPoint> presetDirections{{0, -60}, {60, -60}, {60, 0},  {60, 60},
                                             {0, 60},  {-60, 60}, {-60, 0}, {-60, -60}};
        QCOMPARE(registry->presets().size(), presetDirections.size());
        for (int index = 0; index < presetDirections.size(); ++index) {
            const auto pivot = cardCenter + QPoint(-75, 0);
            const auto direction = presetDirections.at(index);
            QTest::mousePress(window, Qt::RightButton, {}, cardCenter);
            QTest::mouseMove(window, pivot);
            // Two strokes in the same direction are separated by a dwell.
            if (direction == QPoint(-60, 0))
                QVERIFY(QTest::qWaitFor([&] { return menu->property("presets").toBool(); }));
            for (int step = 1; step <= 10; ++step)
                QTest::mouseMove(window, pivot + direction * step / 10);
            QTest::mouseRelease(window, Qt::RightButton, {}, pivot + direction);
            QCOMPARE(panel->property("mode").toString(), "ptz");
            const auto command = "preset_goto position-" + QByteArray::number(index + 1);
            QVERIFY(!motionLog().contains(command));
            QVERIFY(QMetaObject::invokeMethod(panel, "submit"));
            QVERIFY2(QTest::qWaitFor([&] { return motionLog().contains(command); }), command.constData());
        }
        registry->choose("command/export", "12:15/12:16");
        QVERIFY(QTest::qWaitFor([&] { return feedback.last().first().toString().startsWith("Saved to "); }));
        QDir files(qEnvironmentVariable("BACURI_COMMAND_FILES"));
        auto packages = files.entryList({"*.tar"});
        QCOMPARE(packages.size(), 1);
        QFile package(files.filePath(packages.first()));
        QVERIFY(package.open(QIODevice::ReadOnly));
        QVERIFY(package.readAll().contains("test export payload"));
        // Closing the origin window leaves both the download and its queue in the workspace.
        auto* origin = group.open();
        auto* originCommands = origin->findChild<WindowCommands*>("commandRegistry");
        originCommands->choose("point/" + id);
        originCommands->choose("command/export", "2001-01-01T15:00:00Z/2001-01-01T16:00:00Z");
        originCommands->choose("command/export", "2001-01-01T16:00:00Z/2001-01-01T17:00:00Z");
        auto exportRows = site->exports()->rows();
        QCOMPARE(exportRows.size(), 3);
        QCOMPARE(exportRows.at(1).toMap().value("state").toString(), "running");
        const auto queued = exportRows.last().toMap().value("id").toString();
        site->exports()->cancel(queued);
        QCOMPARE(site->exports()->rows().last().toMap().value("state").toString(), "cancelled");
        site->exports()->retry(queued);
        QPointer<QQuickWindow> closing = origin;
        origin->close();
        QVERIFY(QTest::qWaitFor([&] { return !closing && !site->exports()->busy(); }));
        for (const auto& job : site->exports()->rows())
            QCOMPARE(job.toMap().value("state").toString(), "complete");
        for (const QByteArray fault :
             {QByteArray("truncated"), QByteArray("oversize"), QByteArray("wrong-point")}) {
            QFile marker(files.filePath("invalid-export"));
            QVERIFY(marker.open(QFile::WriteOnly | QFile::Truncate));
            QCOMPARE(marker.write(fault), fault.size());
            marker.close();
            const auto target = files.filePath("invalid.tar");
            QVERIFY(site->exports()->submit(id, "12:15", "12:16", QUrl::fromLocalFile(target), {}).isEmpty());
            QVERIFY(QTest::qWaitFor([&] { return !site->exports()->busy(); }));
            QCOMPARE(site->exports()->rows().last().toMap().value("state").toString(), "failed");
            if (fault == "oversize")
                QCOMPARE(site->exports()->rows().last().toMap().value("error").toString(),
                         "The export exceeds the size limit.");
            QVERIFY(!QFile::exists(target));
            QVERIFY(marker.remove());
        }
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QVERIFY(find("snapshot", "command/snapshot").isEmpty());
        auto* surface = item(window->contentItem(), "mediaSurface");
        QVERIFY(surface);
        QQmlComponent frame(&group.engine());
        frame.setData("import QtQuick; Rectangle { width: 64; height: 48; color: 'red' }", QUrl{});
        std::unique_ptr<QQuickItem> video(qobject_cast<QQuickItem*>(frame.create()));
        QVERIFY(video);
        video->setParentItem(surface);
        QVERIFY(find("snapshot", "command/snapshot").isEmpty());
        NativeFrame native;
        auto* pipeline = gst_parse_launch("videotestsrc num-buffers=1 pattern=red ! "
                                          "video/x-raw,format=RGBA,width=320,height=180 ! fakesink name=capture",
                                          nullptr);
        QVERIFY(pipeline);
        gst_element_set_state(pipeline, GST_STATE_PAUSED);
        QCOMPARE(gst_element_get_state(pipeline, nullptr, nullptr, 3 * GST_SECOND), GST_STATE_CHANGE_SUCCESS);
        auto* sink = gst_bin_get_by_name(GST_BIN(pipeline), "capture");
        GstSample* sample{};
        g_object_get(sink, "last-sample", &sample, nullptr);
        QVERIFY(sample);
        auto* pad = gst_element_get_static_pad(sink, "sink");
        native.receive(pad, gst_sample_get_buffer(sample));
        native.attach(video.get());
        gst_sample_unref(sample);
        gst_object_unref(pad);
        gst_object_unref(sink);
        gst_element_set_state(pipeline, GST_STATE_NULL);
        gst_object_unref(pipeline);
        QVERIFY(!find("snapshot", "command/snapshot").isEmpty());
        registry->invoke("snapshot");
        QVERIFY(QTest::qWaitFor([&] { return files.entryList({"*.png"}).size() == 1; }));
        QImage image(files.filePath(files.entryList({"*.png"}).first()));
        QCOMPARE(image.size(), QSize(320, 180));
        QCOMPARE(image.text("point_id"), id);
        QCOMPARE(image.text("access_revision"), "1");
        QCOMPARE(image.text("pts_ns"), "0");
        QCOMPARE(image.text("audit_receipt"), "e8af2570-ef06-42f4-a70a-5831317a9e7b");
        const auto rgba = image.convertToFormat(QImage::Format_RGBA8888);
        QCOMPARE(image.text("sha256_rgba8").toLatin1(),
                 QCryptographicHash::hash(
                     QByteArrayView(reinterpret_cast<const char*>(rgba.constBits()), rgba.sizeInBytes()),
                     QCryptographicHash::Sha256)
                     .toHex());
        video.reset();
        registry->openPalette();
        auto* preview = window->property("previewStream").value<LivePreview*>();
        QVERIFY(preview);
        QVERIFY(QTest::qWaitFor([&] { return query->hasActiveFocus(); }));
        paste("Gate A");
        // Hover the result and transfer the same decoded stream to the camera card.
        auto* currentRow = list->property("currentItem").value<QQuickItem*>();
        QVERIFY(currentRow);
        QTest::mouseMove(window, currentRow->mapToScene(currentRow->boundingRect().center()).toPoint());
        QVERIFY(QTest::qWaitFor([&] { return preview->property("ready").toBool(); }, 12000));
        auto* source = NativeFrame::source(preview);
        QVERIFY(source && source->sample());
        const auto decoded = preview->report();
        const auto copies = decoded.value("system_memory_copies_per_frame").toInt(-1);
        QVERIFY(copies == 0 || copies == 1);
        if (qEnvironmentVariableIsSet("BACURI_TEST_REQUIRE_GPU_VIDEO"))
            QCOMPARE(copies, 0);
        auto showsVideo = [&] {
            const auto viewport = preview->boundingRect();
            const auto width = std::min(viewport.width(), viewport.height() * 16. / 9.);
            const auto videoPosition = viewport.center() + QPointF(width * .3, -viewport.height() * .28);
            const auto rendered = window->grabWindow();
            const auto pixel =
                rendered.pixelColor((preview->mapToScene(videoPosition) * window->devicePixelRatio()).toPoint());
            return pixel.red() > 150 && pixel.green() < 100 && pixel.blue() < 100;
        };
        QVERIFY(QTest::qWaitFor(showsVideo));
        QTest::keyClick(window, Qt::Key_Return);
        QVERIFY(QTest::qWaitFor([&] { return preview->parentItem() == surface && preview->isVisible(); }));
        QVERIFY(preview->ready());
        QCOMPARE(NativeFrame::source(preview), source);
        QCOMPARE(preview->report().value("first_frame"), decoded.value("first_frame"));
        QVERIFY(showsVideo());
        registry->invoke("snapshot");
        QVERIFY(QTest::qWaitFor([&] { return files.entryList({"*.png"}).size() == 2; }));
        for (const auto& file : files.entryList({"*.png"})) {
            const QImage saved(files.filePath(file));
            QCOMPARE(saved.size(), QSize(320, 180));
            QCOMPARE(saved.text("point_id"), id);
            QCOMPARE(saved.text("audit_receipt"), "e8af2570-ef06-42f4-a70a-5831317a9e7b");
        }
        const auto cameraGestures = registry->gestureCounts();
        registry->choose("point/second");
        QVERIFY(!registry->entries().value("export").toMap().value("available").toBool());
        QVERIFY(find("ptz", "command/ptz").isEmpty());
        registry->pointAction("export", "second", "12:00", "12:01");
        QCOMPARE(feedback.last().first().toString(), "This action is unavailable.");
        preferences->setLanguage("ru");
        preferences->setTextScale(2.);
        window->resize(420, 350);
        QTest::keyClick(window, Qt::Key_F10, Qt::ShiftModifier);
        QVERIFY(QTest::qWaitFor([&] { return menu->isVisible(); }));
        QCOMPARE(description->property("text").toString(), "Развернуть камеру на весь экран");
        QVERIFY(QTest::qWaitFor([&] {
            return description->property("contentWidth").toDouble() <= description->width() + 1 &&
                   description->property("contentHeight").toDouble() <= description->height() + 1;
        }));
        QTest::keyClick(window, Qt::Key_Escape);
        preferences->setLanguage("en");
        preferences->setTextScale(1.);
        QTest::keyClick(window, Qt::Key_K, Qt::ControlModifier);
        QVERIFY(QTest::qWaitFor([&] { return query->hasActiveFocus(); }));
        paste("Gate A");
        QTest::keyClick(window, Qt::Key_Space, Qt::ControlModifier);
        paste("South");
        QTest::keyClick(window, Qt::Key_Space, Qt::ControlModifier);
        QCOMPARE(panel->property("selectedPoints").toStringList().size(), 2);
        QTest::keyClick(window, Qt::Key_Return);
        QCOMPARE(nav->page(), Navigation::Layout);
        QCOMPARE(registry->layout().value("data").toMap().value("points").toList().size(), 2);
        auto* liveTile = item(window->contentItem(), "layoutVideo-0");
        QVERIFY(liveTile);
        QVERIFY(QTest::qWaitFor([&] { return liveTile->property("ready").toBool(); }, 12000));
        QTest::keyClick(window, Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(nav->page(), Navigation::Point);
        QTest::keyPress(window, Qt::Key_Control);
        QVERIFY(QTest::qWaitFor([&] { return registry->hints(); }));
        QTest::keyRelease(window, Qt::Key_Control);
        QVERIFY(!registry->hints());
        QVERIFY(!registry->setBinding("archive", "Alt+Tab").isEmpty());
        QVERIFY(!registry->setBinding("archive", "Ctrl+Alt+T").isEmpty());
        registry->choose(find("Entrance", "layout/"), "1");
        QCOMPARE(nav->page(), Navigation::Layout);
        QCOMPARE(registry->layout().value("data").toMap().value("points").toList().size(), 2);
        registry->choose(find("CASE-72", "case/"));
        auto* cases = window->findChild<InvestigationCases*>("investigationCases");
        QVERIFY(cases && QTest::qWaitFor([&] { return cases->current().value("notes") == "Gate inspection"; }));
        const auto gestures = cameraGestures;
        QVERIFY(gestures.value("archive").toMap().value("stroke").toInt() > 0);
        QVERIFY(gestures.value("archive").toMap().value("menu").toInt() > 0);
        site->signOut();
        QVERIFY(QTest::qWaitFor([&] { return site->state() == Workspace::Disconnected; }));
        QVERIFY(!panel->property("visible").toBool());
        QVERIFY(registry->layout().isEmpty() && registry->search("Gate").isEmpty());
        QFile report(QDir(qEnvironmentVariable("BACURI_SHELL_REPORT")).filePath("commands.json"));
        QVERIFY(report.open(QIODevice::WriteOnly));
        report.write(QJsonDocument(QJsonObject{{"palette_first_frame_ms", paletteMs},
                                               {"parameter_archive_response_ms", archiveMs},
                                               {"marking_menu", QJsonObject::fromVariantMap(gestures)},
                                               {"webrtc", decoded}})
                         .toJson());
        QDesktopServices::unsetUrlHandler("https");
    }

    void workstationPtz()
    {
        const QString id = qEnvironmentVariable("BACURI_TRANSPORT_POINT");
        if (id.isEmpty())
            QSKIP("Requires a selected development camera");
        WindowGroup group({QUrl(qEnvironmentVariable("BACURI_TEST_SITE")), qEnvironmentVariable("BACURI_TEST_CA"),
                           "tests/desktop/hand-over-url", 90},
                          false);
        auto* window = group.open();
        auto* site = window->property("workspace").value<Workspace*>();
        auto* commands = window->findChild<WindowCommands*>("commandRegistry");
        site->signIn(site->address());
        QVERIFY2(QTest::qWaitFor([&] { return site->ready(); }, 90000), qPrintable(site->failureText()));
        commands->choose("point/" + id);
        window->requestActivate();
        auto* frame = item(window->contentItem(), "framePtz");
        QVERIFY2(frame && QTest::qWaitFor([&] { return frame->isVisible() && frame->isEnabled(); }, 30000),
                 "Live PTZ frame unavailable");
        const auto origin = frame->mapToScene(frame->boundingRect().center()).toPoint();
        QDir evidence(qEnvironmentVariable("BACURI_COMMAND_FILES"));
        const auto mark = [&](const QString& name) {
            QFile file(evidence.filePath(name));
            return file.open(QIODevice::WriteOnly);
        };
        auto* live = window->property("displayedStream").value<LivePreview*>();
        QPointer<NativeFrame> source = NativeFrame::source(live);
        QVERIFY(source);
        QTimer samples;
        quint64 lastPts{};
        connect(&samples, &QTimer::timeout, window, [&] {
            const auto sample = source ? source->sample() : NativeFrame::Sample{};
            if (!sample)
                return;
            const auto pts = GST_BUFFER_PTS(gst_sample_get_buffer(sample.get()));
            if (pts == lastPts)
                return;
            const auto picture = NativeFrame::decode(sample)
                                     .image.scaled(320, 180, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                                     .convertToFormat(QImage::Format_Grayscale8);
            if (picture.isNull())
                return;
            QSaveFile file(evidence.filePath("luminance"));
            if (file.open(QIODevice::WriteOnly)) {
                file.write(QByteArray::number(pts) + '\n');
                file.write(reinterpret_cast<const char*>(picture.constBits()), picture.sizeInBytes());
                if (file.commit())
                    lastPts = pts;
            }
        });
        samples.start(65);
        for (const QString& mode : {QString("release"), QString("focus"), QString("disconnect")}) {
            QVERIFY(mark(mode + "-begin"));
            QVERIFY(QTest::qWaitFor([&] { return evidence.exists(mode + "-observe"); }, 12000));
            QTest::mousePress(window, Qt::LeftButton, {}, origin);
            QFile direction(evidence.filePath(mode + "-observe"));
            QVERIFY(direction.open(QIODevice::ReadOnly));
            QTest::mouseMove(window, origin + QPoint(direction.readAll() == "right" ? 70 : -70, 0));
            QVERIFY2(
                QTest::qWaitFor([&] { return evidence.exists(mode + "-observed"); }, 12000),
                qPrintable(
                    QString("Movement unconfirmed: pressed=%1 direction=%2 offered=%3")
                        .arg(frame->property("pressed").toBool())
                        .arg(frame->property("direction").toString(),
                             site->point(id).value("ptz").toMap().value("commands").toStringList().join(","))));
            if (mode == "focus") {
                auto* other = group.open();
                other->requestActivate();
                QVERIFY(QTest::qWaitFor([&] { return !window->isActive(); }));
                QTest::mouseRelease(window, Qt::LeftButton, {}, origin);
                other->close();
                window->requestActivate();
                QVERIFY(QTest::qWaitForWindowActive(window));
            } else
                QTest::mouseRelease(window, Qt::LeftButton, {}, origin);
            QVERIFY(mark(mode + "-released"));
            QVERIFY2(QTest::qWaitFor([&] { return evidence.exists(mode + "-stopped"); }, 12000),
                     "Independent camera stop feedback missing");
        }
        samples.stop();
        commands->invoke("ptz");
        auto* panel = window->findChild<QObject*>("commandPanel");
        QVERIFY(QTest::qWaitFor([&] { return panel->property("visible").toBool(); }));
        QTest::qWait(200);
        QVERIFY(window->grabWindow().save(evidence.filePath("controls.png")));
        window->close();
        group.finish();
    }
    void operatorControls()
    {
        QDir files(qEnvironmentVariable("BACURI_COMMAND_FILES"));
        QFile marker(files.filePath("operator-controls"));
        QVERIFY(marker.open(QIODevice::WriteOnly));
        marker.close();
        WindowGroup group(
            {QUrl(qEnvironmentVariable("BACURI_TEST_SITE")), qEnvironmentVariable("BACURI_TEST_CA"), {}, 10},
            false);
        QDesktopServices::setUrlHandler("https", this, "confirm");
        auto* window = group.open();
        auto* site = window->property("workspace").value<Workspace*>();
        auto* commands = window->findChild<WindowCommands*>("commandRegistry");
        site->signIn(site->address());
        QVERIFY(QTest::qWaitFor([&] { return site->ready(); }));
        const QString id = "00000000-0000-4000-8000-000000000003";
        commands->choose("point/" + id);
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        auto* frame = item(window->contentItem(), "framePtz");
        QVERIFY(frame && QTest::qWaitFor([&] { return frame->isVisible() && frame->isEnabled(); }, 15000));
        const auto center = [](QQuickItem* item) {
            return item->mapToScene(item->boundingRect().center()).toPoint();
        };
        const auto log = [&](const char* path) {
            QFile f(files.filePath(path));
            return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray{};
        };
        const auto previous = log("ptz.log").size();
        const auto origin = center(frame);
        QTest::mousePress(window, Qt::LeftButton, {}, origin);
        QTest::mouseMove(window, origin - QPoint(80, 0));
        QVERIFY(QTest::qWaitFor([&] { return log("ptz.log").mid(previous).contains("left"); }));
        QTest::mouseRelease(window, Qt::LeftButton, {}, origin - QPoint(80, 0));
        QVERIFY(QTest::qWaitFor([&] { return log("ptz.log").mid(previous).contains("stop"); }));
        QFile loseReply(files.filePath("lose-ptz-reply"));
        QVERIFY(loseReply.open(QIODevice::WriteOnly));
        loseReply.close();
        QSignalSpy errors(commands, &WindowCommands::actionError);
        QTest::mousePress(window, Qt::LeftButton, {}, origin);
        QTest::mouseMove(window, origin - QPoint(80, 0));
        QVERIFY(QTest::qWaitFor([&] { return files.exists("lost-ptz"); }));
        QTest::mouseRelease(window, Qt::LeftButton, {}, origin - QPoint(80, 0));
        QVERIFY(QTest::qWaitFor([&] {
            return std::ranges::any_of(
                errors, [](const auto& event) { return event.last().toString() == "camera_ptz_unknown"; });
        }));
        QVERIFY(loseReply.remove());
        auto* notice = window->findChild<QObject*>("helpNotice");
        QVERIFY(notice && notice->property("cause").toString() == "camera_ptz_unknown");
        QTest::keyClick(window, Qt::Key_Escape);
        QVERIFY(QTest::qWaitFor([&] { return !notice->property("visible").toBool(); }));
        // The same local hour occurs twice when the site switches back to standard time.
        const auto summer = commands->localTime("2024-10-27T00:59:59.123456Z", true, true);
        const auto winter = commands->localTime("2024-10-27T01:59:59.123456Z", true, true);
        QVERIFY(summer.startsWith("2024-10-27 02:59:59.123456 "));
        QVERIFY(winter.startsWith("2024-10-27 02:59:59.123456 "));
        QVERIFY(summer != winter);
        QFile incompleteInterval(files.filePath("incomplete-index-interval"));
        QVERIFY(incompleteInterval.open(QIODevice::WriteOnly));
        incompleteInterval.close();
        ArchiveTimeline timeline;
        const auto from = QDateTime::fromString("2024-10-27T00:59:59Z", Qt::ISODate).toMSecsSinceEpoch();
        timeline.load(site, id, from, from + 2000);
        QVERIFY2(QTest::qWaitFor([&] { return timeline.bands().size() == 8; }),
                 qPrintable(timeline.error() +
                            QString::fromUtf8(
                                QJsonDocument::fromVariant(timeline.bands()).toJson(QJsonDocument::Compact))));
        QHash<QString, QVariantMap> bands;
        for (const auto& value : timeline.bands()) {
            const auto band = value.toMap();
            bands.insert(band.value("kind").toString(), band);
        }
        QCOMPARE(bands.size(), 8);
        QVERIFY(!bands.contains("indexed"));
        QVERIFY(incompleteInterval.remove());
        QCOMPARE(bands.value("recorded").value("end").toLongLong(), from + 500);
        QCOMPARE(bands.value("gap").value("start").toLongLong(), from + 500);
        QCOMPARE(bands.value("pending_catalog").value("start").toLongLong(), from + 1000);
        QCOMPARE(bands.value("unavailable").value("end").toLongLong(), from + 2000);
        QCOMPARE(bands.value("uncertain").value("end").toLongLong(), from + 500);
        QCOMPARE(bands.value("index_gap").value("end").toLongLong(), from + 2000);
        QCOMPARE(bands.value("events").value("start").toLongLong(), from);
        QCOMPARE(bands.value("frames").value("start").toLongLong(), from);
        timeline.clear();
        const auto button = [&](const char* name) { return item(window->contentItem(), name, true); };
        auto* record = button("cameraRecordSound");
        auto* manual = button("cameraManualRecording");
        auto* listen = button("cameraListen");
        auto* talk = button("cameraTalk");
        QVERIFY(record && manual && listen && talk);
        const auto click = [&](QQuickItem* control) {
            QTest::mouseClick(window, Qt::LeftButton, {}, center(control));
        };
        if (qEnvironmentVariableIsSet("BACURI_WORKSPACE_CAPTURES"))
            window->grabWindow().save(
                QDir(qEnvironmentVariable("BACURI_WORKSPACE_CAPTURES")).filePath("live-controls.png"));
        click(manual);
        QVERIFY2(QTest::qWaitFor([&] { return commands->manualRecording().value("active").toBool(); }),
                 QJsonDocument::fromVariant(commands->manualRecording()).toJson().constData());
        click(manual);
        QVERIFY(QTest::qWaitFor([&] { return !commands->manualRecording().value("active").toBool(); }));
        click(listen);
        QVERIFY(QTest::qWaitFor([&] { return log("audio.log").count("listen") >= 2; }));
        click(listen);
        click(record);
        QVERIFY(QTest::qWaitFor([&] { return log("audio.log").count("record") >= 2; }));
        click(record);
        QVERIFY(QTest::qWaitFor([&] { return log("audio.log").contains("record_stop"); }));
        QTest::mousePress(window, Qt::LeftButton, {}, center(talk));
        QVERIFY(QTest::qWaitFor([&] { return log("audio.log").contains("talk 1"); }));
        QTest::mouseRelease(window, Qt::LeftButton, {}, center(talk));
        QVERIFY(QTest::qWaitFor([&] { return log("audio.log").contains("mute"); }));
        QTest::mousePress(window, Qt::LeftButton, {}, center(talk));
        QVERIFY(QTest::qWaitFor([&] { return log("audio.log").count("talk 0") == 2; }));
        const auto stops = log("audio.log").count("mute");
        auto* second = group.open();
        second->requestActivate();
        QVERIFY(QTest::qWaitFor([&] { return !window->isActive() && log("audio.log").count("mute") > stops; }));
        second->close();
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QTest::mouseRelease(window, Qt::LeftButton, {}, center(talk));
        QTest::mousePress(window, Qt::LeftButton, {}, center(talk));
        QVERIFY(QTest::qWaitFor([&] { return log("audio.log").count("talk 0") == 3; }));
        QFile deny(files.filePath("deny-talk"));
        QVERIFY(deny.open(QIODevice::WriteOnly));
        deny.close();
        QVERIFY2(QTest::qWaitFor([&] { return !talk->isVisible() && !talk->property("checked").toBool(); }),
                 qPrintable(QString("site=%1 cause=%2 talk=%3 visible=%4 checked=%5")
                                .arg(site->state()).arg(site->cause())
                                .arg(site->point(id).value("audio").toMap().value("talk").toBool())
                                .arg(talk->isVisible()).arg(talk->property("checked").toBool())));
        QTest::mouseRelease(window, Qt::LeftButton, {}, center(talk));
        QVERIFY(deny.remove());
        QFile lostAllocation(files.filePath("lose-allocation"));
        QVERIFY(lostAllocation.open(QIODevice::WriteOnly));
        lostAllocation.close();
        const QJsonObject selection{
            {"mode", "archive"},
            {"accept_masked", true},
            {"interval", QJsonObject{{"start", "2024-10-27T00:59:59Z"}, {"end", "2024-10-27T01:00:00Z"}}}};
        const auto recovered = std::make_shared<QString>();
        QVERIFY(site->openMediaSession(id, selection, [recovered](QNetworkReply* reply) {
            *recovered = QJsonDocument::fromJson(reply->readAll()).object().value("id").toString();
        }));
        QTRY_VERIFY(validMediaId(*recovered));
        QCOMPARE(recovered->toUtf8(), log("archive-created"));
        QVERIFY(files.exists("allocation-replayed"));
        site->releaseMedia(*recovered);
        QTRY_VERIFY(files.exists("released-" + *recovered));
        QFile refusals(files.filePath("session-responses"));
        QVERIFY(refusals.open(QIODevice::WriteOnly));
        refusals.close();
        QSignalSpy leaving(site, &Workspace::leavingReady);
        auto* forbidden = site->pointRequest(id, "holds", {});
        QVERIFY(forbidden && QTest::qWaitFor([&] { return forbidden->isFinished(); }));
        QCOMPARE(forbidden->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), 403);
        forbidden->deleteLater();
        QTRY_VERIFY(files.exists("session-rechecked"));
        QVERIFY(site->ready());
        QCOMPARE(leaving.count(), 0);
        auto* revoked = site->mapRequest(site->point(id).value("site_id").toString(), {});
        QVERIFY(revoked && QTest::qWaitFor([&] { return revoked->isFinished(); }));
        QCOMPARE(revoked->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), 401);
        revoked->deleteLater();
        QTRY_COMPARE(site->state(), Workspace::Failed);
        QVERIFY(!site->signedIn());
        QCOMPARE(site->points()->count(), 0);
        QCOMPARE(leaving.count(), 1);
        QVERIFY(refusals.remove());
        QVERIFY(marker.remove());
        window->close();
        group.finish();
        QDesktopServices::unsetUrlHandler("https");
    }

    void wallLayouts()
    {
        WallLayout shapes;
        shapes.configure({}, {}, {"wide", "portrait", "panorama"});
        shapes.observeSize("wide", {1920, 1080});
        shapes.observeSize("portrait", {720, 1280});
        shapes.observeSize("panorama", {3840, 960});
        const QSizeF area(1280, 720);
        const auto fixed = shapes.geometry(area, 4);
        shapes.setAdaptive(true);
        const auto adaptive = shapes.geometry(area, 4);
        QCOMPARE(adaptive.size(), 3);
        const auto coverage = [](const QVariantList& positions) {
            const std::array<double, 3> aspect{16. / 9., 9. / 16., 4.};
            double sum = 0;
            for (qsizetype i = 0; i < positions.size(); ++i) {
                const auto box = positions.at(i).toRectF();
                const auto ratio = aspect.at(size_t(i));
                const auto height = std::min(box.height(), box.width() / ratio);
                sum += height * height * ratio;
            }
            return sum;
        };
        QVERIFY(coverage(adaptive) >= coverage(fixed));
        for (qsizetype i = 0; i < adaptive.size(); ++i)
            for (qsizetype j = i + 1; j < adaptive.size(); ++j)
                QVERIFY(!adaptive.at(i).toRectF().intersects(adaptive.at(j).toRectF()));
        QDir files(qEnvironmentVariable("BACURI_COMMAND_FILES"));
        QFile marker(files.filePath("wall-layouts"));
        QVERIFY(marker.open(QIODevice::WriteOnly));
        marker.close();
        const QString camera = "00000000-0000-4000-8000-000000000003";
        const QString other = "00000000-0000-4000-8000-000000000009";
        QDesktopServices::setUrlHandler("https", this, "confirm");
        WindowGroup group({QUrl(qEnvironmentVariable("BACURI_TEST_SITE")), qEnvironmentVariable("BACURI_TEST_CA"),
                           {}, 90}, false);
        auto* first = group.open();
        QVERIFY(first);
        auto* workspace = first->property("workspace").value<Workspace*>();
        QVERIFY(workspace);
        workspace->signIn(workspace->address());
        QVERIFY(QTest::qWaitFor([&] { return workspace->ready() && workspace->monitorLayouts().size() == 1; }, 8000));
        const auto shared = workspace->monitorLayouts().first().toMap().value("data").toMap();
        QVERIFY(shared.value("shared").toBool());
        QVERIFY(!shared.value("editable").toBool());
        QCOMPARE(shared.value("points").toList().size(), 2);

        LayoutEditor editor;
        QSignalSpy saved(&editor, &LayoutEditor::saved);
        QSignalSpy removed(&editor, &LayoutEditor::removed);
        const auto site = workspace->point(camera).value("site_id").toString();
        editor.save(workspace, site, shared, "Forbidden edit", true, {camera});
        QVERIFY(!editor.error().isEmpty());
        QVERIFY(!editor.busy());
        editor.save(workspace, site, {}, "Operator layout", false, {camera, other});
        QVERIFY(saved.wait(5000));
        const auto key = saved.first().first().toString();
        QVERIFY(QTest::qWaitFor([&] { return !workspace->index().object(key).isEmpty(); }));
        auto read = [&] { return workspace->index().object(key).value("data").toMap(); };
        const auto v1 = read();
        QCOMPARE(v1.value("revision").toString(), "1");
        QCOMPARE(v1.value("points").toStringList(), (QStringList{camera, other}));
        editor.save(workspace, site, v1, "Operator layout", false, {other, camera});
        QVERIFY(saved.wait(5000));
        QVERIFY(QTest::qWaitFor([&] { return read().value("revision") == "2"; }));
        QCOMPARE(read().value("points").toStringList(), (QStringList{other, camera}));
        editor.save(workspace, site, v1, "Stale edit", false, {camera});
        QVERIFY(QTest::qWaitFor([&] { return !editor.busy(); }));
        QVERIFY(!editor.error().isEmpty());
        QCOMPARE(read().value("name").toString(), "Operator layout");

        QVERIFY(QMetaObject::invokeMethod(first, "presentWall", Q_ARG(QVariant, key)));
        const auto present = QGuiApplication::allWindows();
        QVERIFY(QMetaObject::invokeMethod(first, "newWallWindow", Q_ARG(QString, key),
                                          Q_ARG(QString, wallScreenId(first->screen()))));
        QQuickWindow* second{};
        QVERIFY(QTest::qWaitFor([&] {
            for (auto* window : QGuiApplication::allWindows())
                if (!present.contains(window))
                    if (auto* candidate = qobject_cast<QQuickWindow*>(window); candidate && candidate->isVisible())
                        second = candidate;
            return second;
        }));
        const auto picture = [](QQuickWindow* window, int index) -> WallPreview* {
            return qobject_cast<WallPreview*>(item(window->contentItem(), QString("layoutVideo-%1").arg(index)));
        };
        QVERIFY(QTest::qWaitFor([&] {
            return picture(first, 0) && picture(second, 0) && picture(first, 1) && picture(second, 1) &&
                   picture(first, 0)->ready() && picture(second, 0)->ready() &&
                   picture(first, 1)->ready() && picture(second, 1)->ready();
        }, 18000));
        QFile sessions(files.filePath("wall-sessions"));
        QVERIFY(sessions.open(QIODevice::ReadOnly));
        QCOMPARE(sessions.readAll().count("secondary"), 2);
        sessions.close();
        const auto havePixels = [](QQuickWindow* window, WallPreview* tile) {
            const auto screen = window->grabWindow();
            const auto image = QSizeF(tile->frameSize()).scaled(tile->size(), Qt::KeepAspectRatio);
            const auto point = tile->mapToScene(QPointF(tile->width() / 2 + image.width() * 0.28,
                                                        tile->height() / 2 - image.height() * 0.32));
            const auto pixel = screen.pixelColor((point * window->devicePixelRatio()).toPoint());
            return pixel.red() > 200 && pixel.green() < 70 && pixel.blue() < 70;
        };
        QVERIFY(QTest::qWaitFor([&] { return havePixels(first, picture(first, 0)); }, 4000));
        QVERIFY(QTest::qWaitFor([&] { return havePixels(second, picture(second, 0)); }, 4000));
        QVERIFY(picture(first, 0)->videoReport().value("shared_gl_texture").toBool());
        QVERIFY(picture(second, 0)->videoReport().value("shared_gl_texture").toBool());
        const auto report = QDir(qEnvironmentVariable("BACURI_SHELL_REPORT"));
        QVERIFY(first->grabWindow().save(report.filePath("wall.png")));
        const auto before = picture(second, 0)->videoReport().value("frames").toLongLong();
        first->close();
        QVERIFY(QTest::qWaitFor([&] {
            return picture(second, 0)->videoReport().value("frames").toLongLong() > before;
        }, 3000));
        QVERIFY(sessions.open(QIODevice::ReadOnly));
        QCOMPARE(sessions.readAll().count("secondary"), 2);

        auto* grid = second->findChild<WallLayout*>();
        QVERIFY(grid);
        auto* caption = item(second->contentItem(), "wallCell-0");
        QVERIFY(caption);
        QVERIFY(QMetaObject::invokeMethod(caption, "clicked"));
        QCOMPARE(grid->expanded(), 0);
        QVERIFY(QMetaObject::invokeMethod(caption, "clicked"));
        QCOMPARE(grid->expanded(), -1);
        auto* alarm = item(second->contentItem(), "wallAlarmSlot", true);
        QVERIFY(alarm && QMetaObject::invokeMethod(alarm, "clicked"));
        QVERIFY(grid->alarmSlot());
        const auto cellBounds = [](QQuickItem* tile) { return tile->mapRectToScene(tile->boundingRect()); };
        QVERIFY(picture(second, 0) && picture(second, 1));
        const auto bounds = cellBounds(picture(second, 0));
        const auto following = cellBounds(picture(second, 1));
        for (int i = 0; i < 3; ++i) {
            const auto id = QString("wall-alarm-%1").arg(i);
            QFile raised(files.filePath(id));
            QVERIFY(raised.open(QIODevice::WriteOnly));
            raised.close();
            QVERIFY(QTest::qWaitFor([&] {
                auto* alarmTile = picture(second, 2);
                return alarmTile && alarmTile->property("camera").toString() == (i == 1 ? camera : other) &&
                       std::ranges::any_of(workspace->alertFeed(site), [&](const QVariant& value) {
                           return value.toMap().value("id") == id;
                       });
            }, 5000));
            QCOMPARE(cellBounds(picture(second, 0)), bounds);
            QCOMPARE(cellBounds(picture(second, 1)), following);
        }
        QFile revoked(files.filePath("wall-revoked"));
        QVERIFY(revoked.open(QIODevice::WriteOnly));
        revoked.close();
        QVERIFY(QTest::qWaitFor([&] { return !picture(second, 1)->ready(); }, 6000));
        QVERIFY(picture(second, 0)->ready());
        QVERIFY(grid->renderReport().value("frames").toULongLong() > 0);
        auto* navigation = second->property("navigation").value<Navigation*>();
        QVERIFY(navigation);
        const auto screen = wallScreenId(second->screen());
        workspace->signOut();
        QVERIFY(QTest::qWaitFor([&] { return !workspace->signedIn() && navigation->page() == Navigation::Overview; }));
        workspace->signIn(workspace->address());
        QVERIFY(QTest::qWaitFor([&] {
            return workspace->ready() && navigation->page() == Navigation::Layout &&
                   navigation->currentId() == key && wallScreenId(second->screen()) == screen &&
                   second->findChild<WallLayout*>() && second->findChild<WallLayout*>()->alarmSlot();
        }, 8000));
        const auto tested = read();
        editor.remove(workspace, site, tested);
        QVERIFY(removed.wait(5000));
        QVERIFY(QTest::qWaitFor([&] { return workspace->index().object(key).isEmpty(); }));
        second->close();
        group.finish();
        QDesktopServices::unsetUrlHandler("https");
    }

    void wallDensity()
    {
        QDir files(qEnvironmentVariable("BACURI_COMMAND_FILES"));
        for (const auto& mode : {"wall-layouts", "wall-density"}) {
            QFile marker(files.filePath(mode));
            QVERIFY(marker.open(QIODevice::WriteOnly));
        }
        QDesktopServices::setUrlHandler("https", this, "confirm");
        WindowGroup group({QUrl(qEnvironmentVariable("BACURI_TEST_SITE")), qEnvironmentVariable("BACURI_TEST_CA"),
                           {}, 90}, false);
        auto* window = group.open();
        QVERIFY(window);
        auto* workspace = window->property("workspace").value<Workspace*>();
        QVERIFY(workspace);
        workspace->signIn(workspace->address());
        QVERIFY(QTest::qWaitFor([&] { return workspace->ready(); }, 8000));
        QStringList cameras;
        for (int index = 0; index < 16; ++index)
            cameras << QStringLiteral("00000000-0000-4000-8000-%1").arg(100 + index, 12, 10, QChar('0'));
        LayoutEditor editor;
        QSignalSpy saved(&editor, &LayoutEditor::saved);
        editor.save(workspace, workspace->point(cameras.first()).value("site_id").toString(), {}, "16 cameras",
                    false, cameras);
        QVERIFY(saved.wait(5000));
        const auto key = saved.first().first().toString();
        QVERIFY(QTest::qWaitFor([&] { return !workspace->index().object(key).isEmpty(); }));
        QElapsedTimer startup;
        startup.start();
        QVERIFY(QMetaObject::invokeMethod(window, "presentWall", Q_ARG(QVariant, key)));
        QList<WallPreview*> tiles;
        const QDir report(qEnvironmentVariable("BACURI_SHELL_REPORT"));
        const bool ready = QTest::qWaitFor([&] {
            tiles.clear();
            for (int i = 0; i < 16; ++i)
                if (auto* tile = qobject_cast<WallPreview*>(
                        item(window->contentItem(), QStringLiteral("layoutVideo-%1").arg(i))))
                    tiles.append(tile);
            return tiles.size() == 16 && std::ranges::all_of(tiles, [](WallPreview* tile) { return tile->ready(); });
        }, 25000);
        if (!ready) {
            QFile::copy(files.filePath("wall-sessions"), report.filePath("wall-sessions.log"));
            window->grabWindow().save(report.filePath("wall-loading.png"));
        }
        QVERIFY2(ready, qPrintable(QString("Visible wall tiles %1, ready %2").arg(tiles.size()).arg(
            std::ranges::count_if(tiles, [](const WallPreview* tile) { return tile->ready(); }))));
        const auto firstPictureMs = startup.elapsed();
        auto* grid = window->findChild<WallLayout*>();
        QVERIFY(grid);
        QVERIFY(QTest::qWaitFor([&] {
            return std::ranges::all_of(tiles, [](WallPreview* tile) {
                return tile->videoReport().value("frames").toLongLong() >= 20;
            });
        }, 10000));
        QFile sessions(files.filePath("wall-sessions"));
        QVERIFY(sessions.open(QIODevice::ReadOnly));
        QCOMPARE(sessions.readAll().count("secondary"), 16);
        QVariantList channels;
        for (const auto* tile : tiles)
            channels.append(tile->videoReport());
        QFile trace(report.filePath("wall-density.json"));
        QVERIFY(trace.open(QIODevice::WriteOnly));
        trace.write(QJsonDocument::fromVariant(QVariantMap{{"all_ready_ms", firstPictureMs},
            {"render", grid->renderReport()}, {"cells", channels}}).toJson());
        QVERIFY(window->grabWindow().save(report.filePath("wall-density.png")));
        window->close();
        group.finish();
        QDesktopServices::unsetUrlHandler("https");
    }

    void profileAndInvestigation()
    {
        const QString firstId = "00000000-0000-4000-8000-000000000003";
        const QString secondId = "00000000-0000-4000-8000-000000000009";
        QDir files(qEnvironmentVariable("BACURI_COMMAND_FILES"));
        QFile marker(files.filePath("comparison"));
        QVERIFY(marker.open(QIODevice::WriteOnly));
        marker.close();
        WindowGroup group({QUrl(qEnvironmentVariable("BACURI_TEST_SITE")), qEnvironmentVariable("BACURI_TEST_CA"),
                           {}, 90}, false);
        QDesktopServices::setUrlHandler("https", this, "confirm");
        auto* window = group.open();
        QVERIFY(window);
        auto* site = window->property("workspace").value<Workspace*>();
        auto* commands = window->findChild<WindowCommands*>("commandRegistry");
        QVERIFY(site && commands);
        site->signIn(site->address());
        QVERIFY2(QTest::qWaitFor([&] { return site->ready(); }, 8000), qPrintable(site->failureText()));
        commands->choose("point/" + firstId);
        LivePreview* live{};
        QVERIFY(QTest::qWaitFor([&] {
            live = window->property("displayedStream").value<LivePreview*>();
            return live && live->ready();
        }, 15000));
        const auto profile = [&] { return live->video().value("profile").toString(); };
        live->setQuality("secondary");
        QVERIFY(QTest::qWaitFor([&] { return profile() == "secondary"; }, 15000));
        QCOMPARE(live->video().value("codec").toString(), "h264");
        QCOMPARE(NativeFrame::source(live)->size(), QSize(320, 180));
        const auto shown = live->presentedSurface();
        live->setQuality("main");
        QVERIFY(live->ready());
        QCOMPARE(live->presentedSurface(), shown);
        QVERIFY(QTest::qWaitFor([&] { return profile() == "main" && live->presentedSurface() != shown; }, 15000));
        QCOMPARE(live->video().value("codec").toString(), "h265");
        QCOMPARE(NativeFrame::source(live)->size(), QSize(640, 360));
        QFile offline(files.filePath("comparison-camera-offline"));
        QVERIFY(offline.open(QIODevice::WriteOnly));
        offline.close();
        auto* retained = live->presentedSurface();
        QVERIFY(QTest::qWaitFor([&] { return live->stale(); }, 6000));
        QCOMPARE(live->presentedSurface(), retained);
        QVERIFY(live->ready());
        QFile bandwidth(files.filePath("main-bandwidth-limit"));
        QVERIFY(bandwidth.open(QIODevice::WriteOnly));
        bandwidth.close();
        QVERIFY(offline.remove());
        QVERIFY(QTest::qWaitFor([&] { return !live->stale() && profile() == "secondary"; }, 12000));
        QVERIFY(bandwidth.remove());
        live->setQuality("auto");

        auto* navigation = window->property("navigation").value<Navigation*>();
        QVERIFY(navigation);
        window->setProperty("investigationPoints", QStringList{firstId, secondId});
        window->setProperty("investigationTime", "2000-01-01T12:00:00Z");
        navigation->push(Navigation::Investigation, {}, {{"id", "back"}, {"role", "control"}});
        const auto find = [&](const QString& name) { return item(window->contentItem(), name, true); };
        QTRY_VERIFY(find("investigationStart"));
        QVERIFY(find("investigationEnd"));
        find("investigationStart")->setProperty("text", "2000-01-01T12:00:00Z");
        find("investigationEnd")->setProperty("text", "2000-01-01T12:00:06Z");
        QVERIFY(QMetaObject::invokeMethod(find("investigationSearch"), "clicked"));
        QTRY_VERIFY(find("investigationCell-" + firstId) && find("investigationCell-" + secondId));
        auto* first = find("investigationCell-" + firstId)->findChild<ArchivePlayer*>();
        auto* second = find("investigationCell-" + secondId)->findChild<ArchivePlayer*>();
        QVERIFY(first && second);
        QVERIFY2(QTest::qWaitFor([&] { return first->playbackState() == ArchivePlayer::Paused; }, 12000),
                 qPrintable(first->failure()));
        QCOMPARE(second->playbackState(), ArchivePlayer::Closed);
        QVERIFY(first->hasPicture());
        auto* clock = window->findChild<InvestigationClock*>();
        QVERIFY(clock);
        const auto origin = QDateTime::fromString("2000-01-01T12:00:00Z", Qt::ISODate).toMSecsSinceEpoch();
        clock->seek(origin + 1720);
        QVERIFY(first->hasPicture());
        QVERIFY2(QTest::qWaitFor([&] {
            return first->playbackState() == ArchivePlayer::Paused && second->playbackState() == ArchivePlayer::Paused;
        }, 12000), qPrintable(first->failure() + " " + second->failure()));
        QCOMPARE(first->position().toMSecsSinceEpoch(), origin + 1720);
        QCOMPARE(second->position().toMSecsSinceEpoch(), origin + 1720);
        QVERIFY(NativeFrame::source(first)->sample() && NativeFrame::source(second)->sample());
        QVERIFY(window->grabWindow().save(QDir(qEnvironmentVariable("BACURI_SHELL_REPORT")).filePath("investigation.png")));
        QVERIFY(QMetaObject::invokeMethod(find("investigationNext"), "clicked"));
        QTRY_COMPARE(first->position().toMSecsSinceEpoch(), origin + 1760);
        QTRY_COMPARE(second->position().toMSecsSinceEpoch(), origin + 1760);
        clock->seek(origin + 440);
        QVERIFY(first->hasPicture());
        QTRY_COMPARE(first->position().toMSecsSinceEpoch(), origin + 440);
        QCOMPARE(second->playbackState(), ArchivePlayer::Closed);
        clock->setRate(2);
        clock->setPlaying(true);
        QVERIFY2(QTest::qWaitFor([&] {
            return first->playbackState() == ArchivePlayer::Playing && second->playbackState() == ArchivePlayer::Playing
                   && first->position().toMSecsSinceEpoch() >= origin + 2000
                   && std::abs(first->position().msecsTo(second->position())) <= 120;
        }, 5000), qPrintable(QString("first state %1 at %2, second state %3 at %4, clock %5")
                                 .arg(first->playbackState()).arg(first->position().toMSecsSinceEpoch() - origin)
                                 .arg(second->playbackState()).arg(second->position().toMSecsSinceEpoch() - origin)
                                 .arg(clock->position() - origin)));
        window->close();
        group.finish();
        QDesktopServices::unsetUrlHandler("https");
    }

    void archiveTransport()
    {
        const bool stand = qEnvironmentVariableIsSet("BACURI_TRANSPORT_POINT");
        QDir files(qEnvironmentVariable("BACURI_COMMAND_FILES"));
        const QString id = qEnvironmentVariable("BACURI_TRANSPORT_POINT", "00000000-0000-4000-8000-000000000003");
        const QString at = qEnvironmentVariable("BACURI_TRANSPORT_START", "2000-01-01T12:00:00Z");
        WindowGroup group({QUrl(qEnvironmentVariable("BACURI_TEST_SITE")), qEnvironmentVariable("BACURI_TEST_CA"),
                           stand ? QStringLiteral("tests/desktop/hand-over-url") : QString{}, 90},
                          false);
        if (!stand)
            QDesktopServices::setUrlHandler("https", this, "confirm");
        auto* window = group.open();
        QVERIFY(window);
        auto* site = window->property("workspace").value<Workspace*>();
        auto* commands = window->findChild<WindowCommands*>("commandRegistry");
        auto* player = window->findChild<ArchivePlayer*>("archivePlayer");
        QVERIFY(commands && site && player);
        site->signIn(site->address());
        QVERIFY2(QTest::qWaitFor([&] { return site->ready(); }, stand ? 90000 : 8000),
                 qPrintable(site->failureText()));
        auto* second = group.open();
        QVERIFY(second && second->property("workspace").value<Workspace*>() == site);
        second->close();
        commands->choose("point/" + id);
        QVERIFY2(QTest::qWaitFor(
                     [&] {
                         const auto* live = window->property("displayedStream").value<LivePreview*>();
                         return live && live->ready();
                     },
                     15000),
                 "No live frame");
        auto* fullScreen = item(window->contentItem(), "videoFullScreen", true);
        QVERIFY(fullScreen);
        const auto click = [window](QQuickItem* button) {
            QTest::mouseClick(window, Qt::LeftButton, {},
                              button->mapToScene(button->boundingRect().center()).toPoint());
        };
        const auto previousVisibility = window->visibility();
        auto* initialLive = window->property("displayedStream").value<LivePreview*>();
        click(fullScreen);
        QVERIFY(QTest::qWaitFor(
            [&] { return commands->playerFullScreen() && window->visibility() == QWindow::FullScreen; }));
        QVERIFY(fullScreen->isVisible());
        QCOMPARE(window->property("displayedStream").value<LivePreview*>(), initialLive);
        QVERIFY(initialLive->ready());
        click(fullScreen);
        QVERIFY(QTest::qWaitFor(
            [&] { return !commands->playerFullScreen() && window->visibility() == previousVisibility; }));
        auto play = [&](bool byMouse = false) {
            commands->choose("point/" + id, at);
            auto button = [&] { return item(window->contentItem(), "recordingInterval", true); };
            QVERIFY(QTest::qWaitFor([&] { return button() && button()->isVisible(); }, 5000));
            if (byMouse) {
                QSignalSpy presented(window, &QQuickWindow::frameSwapped);
                window->update();
                QVERIFY(presented.wait(1500));
                if (qEnvironmentVariableIsSet("BACURI_WORKSPACE_CAPTURES"))
                    window->grabWindow().save(QDir(qEnvironmentVariable("BACURI_WORKSPACE_CAPTURES"))
                                                  .filePath("recording-selection.png"));
                QTest::mouseClick(window, Qt::LeftButton, {},
                                  button()->mapToScene(button()->boundingRect().center()).toPoint());
            } else {
                button()->forceActiveFocus(Qt::TabFocusReason);
                QTest::keyClick(window, Qt::Key_Space);
            }
        };
        play(true);
        QVERIFY2(QTest::qWaitFor([&] { return player->playbackState() == ArchivePlayer::Playing; }, 12000),
                 qPrintable(QString("state=%1 %2").arg(player->playbackState()).arg(player->failure())));
        auto* frame = NativeFrame::source(player);
        QVERIFY(frame && !NativeFrame::decode(frame->sample()).image.isNull());
        if (!stand) {
            QPointer<NativeFrame> firstBlock(frame);
            QVERIFY(QTest::qWaitFor(
                [&] {
                    return !firstBlock && player->playbackState() == ArchivePlayer::Playing &&
                           NativeFrame::source(player);
                },
                8000));
        }
        auto* view = item(window->contentItem(), "videoPlayerView");
        QVERIFY(view);
        auto* bar = item(view, "videoTransport");
        QVERIFY(bar);
        auto* surface = item(view, "mediaSurface");
        auto* pause = item(bar, "archivePause");
        QVERIFY(view && bar && surface && pause && pause->isVisible());
        const auto barBounds = bar->mapRectToScene(bar->boundingRect());
        const auto picture = surface->mapRectToScene(surface->boundingRect());
        QVERIFY(qAbs(barBounds.top() - picture.bottom()) <= 1);
        QVERIFY(barBounds.bottom() <= window->height() && barBounds.left() == picture.left());
        QCOMPARE(window->activeFocusItem(), surface);
        QTest::keyClick(window, Qt::Key_Space);
        QCOMPARE(player->playbackState(), ArchivePlayer::Paused);
        const auto pausedAt = player->position();
        QVERIFY(pausedAt.isValid());
        QTest::qWait(200);
        QCOMPARE(player->position(), pausedAt);
        const auto clickPause = [&] {
            QTest::mouseClick(window, Qt::LeftButton, {},
                              pause->mapToScene(pause->boundingRect().center()).toPoint());
        };
        clickPause();
        QCOMPARE(player->playbackState(), ArchivePlayer::Playing);
        clickPause();
        QCOMPARE(player->playbackState(), ArchivePlayer::Paused);
        if (!stand) {
            auto* preferences =
                group.engine().singletonInstance<Preferences*>("Bacuri.Vms.Client.Settings", "Preferences");
            auto* frameAfterPause = NativeFrame::source(player);
            const auto originalScale = preferences->textScale();
            const auto originalSize = window->size();
            const auto previousLanguage = preferences->language();
            preferences->setLanguage("ru");
            const auto pictureDirectory = qEnvironmentVariable("BACURI_WORKSPACE_CAPTURES");
            auto* records = item(bar, "recordingsButton", true);
            auto* toggle = item(window->contentItem(), "cameraPaneToggle", true);
            auto* sidebar = item(window->contentItem(), "cameraSidebar");
            auto* panel = window->findChild<QObject*>("commandPanel");
            QVERIFY(toggle && sidebar && panel && records);
            auto* slider = item(bar, "archiveSeek", true);
            auto* header = window->property("header").value<QQuickItem*>();
            QVERIFY(slider && header);
            slider->forceActiveFocus(Qt::TabFocusReason);
            QTest::keyClick(window, Qt::Key_F11);
            QVERIFY(QTest::qWaitFor(
                [&] { return commands->playerFullScreen() && !header->isVisible() && !sidebar->isVisible(); }));
            const auto bounds = [](QQuickItem* i) { return i->mapRectToScene(i->boundingRect()); };
            QVERIFY(QTest::qWaitFor([&] { return bounds(view) == QRectF(QPointF(0, 0), window->size()); }));
            QCOMPARE(bounds(bar).bottom(), bounds(view).bottom());
            QCOMPARE(bounds(surface).topLeft(), QPointF(0, 0));
            QCOMPARE(bounds(surface).bottom(), bounds(bar).top());
            QVERIFY(slider->isVisible() && pause->isVisible());
            QCOMPARE(QAccessible::queryAccessibleInterface(fullScreen)->text(QAccessible::Name),
                     QStringLiteral("Выйти из полноэкранного режима"));
            if (!pictureDirectory.isEmpty()) {
                QSignalSpy swaps(window, &QQuickWindow::frameSwapped);
                window->update();
                QVERIFY(swaps.wait(1500));
                QVERIFY(window->grabWindow().save(QDir(pictureDirectory).filePath("archive-fullscreen.png")));
            }
            click(records);
            QVERIFY(QTest::qWaitFor(
                [&] { return panel->property("visible").toBool() && !panel->property("docked").toBool(); }));
            QVERIFY(panel->property("y").toReal() + panel->property("height").toReal() <= bounds(bar).top() + 1);
            QTest::keyClick(window, Qt::Key_Escape);
            QVERIFY(QTest::qWaitFor([&] { return !panel->property("visible").toBool(); }));
            QVERIFY(commands->playerFullScreen());
            QTest::keyClick(window, Qt::Key_Escape);
            QVERIFY(QTest::qWaitFor(
                [&] { return !commands->playerFullScreen() && header->isVisible() && sidebar->isVisible(); }));
            QCOMPARE(window->visibility(), previousVisibility);
            QCOMPARE(player->position(), pausedAt);
            QCOMPARE(player->playbackState(), ArchivePlayer::Paused);
            QCOMPARE(NativeFrame::source(player), frameAfterPause);
            window->showMaximized();
            click(records);
            QVERIFY(QTest::qWaitFor([&] { return panel->property("visible").toBool(); }));
            QTest::keyClick(window, Qt::Key_F11);
            QVERIFY(QTest::qWaitFor(
                [&] { return commands->playerFullScreen() && !panel->property("visible").toBool(); }));
            QTest::keyClick(window, Qt::Key_F11);
            QVERIFY(QTest::qWaitFor(
                [&] { return !commands->playerFullScreen() && window->visibility() == QWindow::Maximized; }));
            window->setVisibility(previousVisibility);
            for (const auto& displaySize : {QSize(1366, 768), QSize(1440, 900)}) {
                const auto size = displaySize / window->devicePixelRatio();
                window->resize(size);
                const auto saveWindow = [&](const QString& viewName) {
                    QImage image;
                    QVERIFY(QTest::qWaitFor([&] {
                        image = window->grabWindow();
                        return image.size() == size * window->devicePixelRatio();
                    }));
                    QVERIFY(
                        image.save(QDir(pictureDirectory)
                                       .filePath(viewName + "-" + QString::number(displaySize.width()) + ".png")));
                };
                for (const double scale : {1., 1.25}) {
                    preferences->setTextScale(scale);
                    QVERIFY(QTest::qWaitFor([&] { return sidebar->isVisible(); }));
                    QVERIFY(QTest::qWaitFor([&] {
                        return qAbs(bounds(bar).bottom() - size.height()) <= 1 &&
                               bounds(bar).width() > size.width() / 2;
                    }));
                    QVERIFY(bounds(surface).top() < size.height() / 8);
                    if (!pictureDirectory.isEmpty() && scale == 1.)
                        saveWindow("archive");
                    click(records);
                    QVERIFY(QTest::qWaitFor([&] { return panel->property("visible").toBool(); }));
                    QVERIFY2(
                        QTest::qWaitFor([&] { return item(window->contentItem(), "recordingInterval", true); }),
                        qPrintable(
                            QString("%1 at %2%, mode %3: %4")
                                .arg(size.width())
                                .arg(scale * 100)
                                .arg(panel->property("mode").toString(), panel->property("notice").toString())));
                    QVERIFY(QTest::qWaitFor([&] {
                        if (panel->property("docked").toBool())
                            return bounds(bar).right() <= size.width() - panel->property("width").toReal() + 1;
                        return bounds(bar).top() + 1 >=
                               panel->property("y").toReal() + panel->property("height").toReal();
                    }));
                    if (!pictureDirectory.isEmpty() && scale == 1.)
                        saveWindow("records");
                    click(records);
                    QVERIFY(QTest::qWaitFor([&] { return !panel->property("visible").toBool(); }));
                    click(toggle);
                    QVERIFY(QTest::qWaitFor([&] { return !sidebar->isVisible(); }));
                    click(toggle);
                    QCOMPARE(player->playbackState(), ArchivePlayer::Paused);
                    QCOMPARE(player->position(), pausedAt);
                    QCOMPARE(NativeFrame::source(player), frameAfterPause);
                }
            }
            window->resize(680, 480);
            QVERIFY(QTest::qWaitFor([&] { return !sidebar->isVisible(); }));
            click(records);
            QVERIFY(QTest::qWaitFor(
                [&] { return panel->property("visible").toBool() && !panel->property("docked").toBool(); }));
            QTest::keyClick(window, Qt::Key_Escape);
            QVERIFY(QTest::qWaitFor([&] { return !panel->property("visible").toBool(); }));
            QTest::mouseClick(window, Qt::LeftButton, {},
                              slider->mapToScene({slider->width() * 0.52, slider->height() / 2}).toPoint());
            QVERIFY(QTest::qWaitFor([&] { return player->playbackState() == ArchivePlayer::Paused; }, 10000));
            QVERIFY(qAbs(player->position().toMSecsSinceEpoch() - player->rangeStart() - 3100) < 350);
            QVERIFY(NativeFrame::source(player));
            slider->forceActiveFocus(Qt::TabFocusReason);
            QTest::keyClick(window, Qt::Key_Left);
            QVERIFY(QTest::qWaitFor([&] { return player->playbackState() == ArchivePlayer::Paused; }, 10000));
            QVERIFY(qAbs(player->position().toMSecsSinceEpoch() - player->rangeStart() - 2100) < 500);
            auto* pointer = item(slider, "scalePointer", true);
            QVERIFY(pointer && pointer->width() > 0);
            const auto cursor = pointer->mapToScene({pointer->width() / 4, pointer->height() / 2});
            const auto timeAtCursor = [&] {
                return slider->property("startMs").toDouble() + slider->property("spanMs").toDouble() / 4;
            };
            const auto anchor = timeAtCursor(), span = slider->property("spanMs").toDouble();
            QWheelEvent zoom(cursor, window->mapToGlobal(cursor.toPoint()), {}, {0, 120}, Qt::NoButton,
                             Qt::NoModifier, Qt::ScrollUpdate, false);
            QCoreApplication::sendEvent(window, &zoom);
            QVERIFY(slider->property("spanMs").toDouble() < span);
            QVERIFY(std::abs(timeAtCursor() - anchor) < 1);
            const auto zoomed = slider->property("spanMs").toDouble();
            QTest::mousePress(window, Qt::LeftButton, {}, cursor.toPoint());
            QTest::mouseMove(window, cursor.toPoint() + QPoint(0, -20));
            QTest::mouseRelease(window, Qt::LeftButton, {}, cursor.toPoint() + QPoint(0, -20));
            QVERIFY(slider->property("spanMs").toDouble() < zoomed);
            QCOMPARE(player->playbackState(), ArchivePlayer::Paused);
            preferences->setLanguage(previousLanguage);
            preferences->setTextScale(originalScale);
            window->resize(originalSize);
        }
        if (stand || qEnvironmentVariableIsSet("BACURI_PLAYER_SCREENSHOT")) {
            const auto graphics = probe_graphics();
            qInfo().noquote() << graphics.renderer << graphics.version;
            const auto dir = QDir(qEnvironmentVariable("BACURI_SHELL_REPORT"));
            QVERIFY(window->grabWindow().save(dir.filePath("archive-paused.png")));
        }
        const auto marker = [&](const QString& name) {
            QFile flag(files.filePath(name));
            return flag.open(QFile::WriteOnly);
        };
        QVERIFY(marker(stand ? "paused" : "archive-revoked"));
        QVERIFY(QTest::qWaitFor([&] { return player->playbackState() != ArchivePlayer::Paused; }, 12000));
        QVERIFY(!NativeFrame::source(player));
        if (stand) {
            site->signOut();
            QVERIFY(QTest::qWaitFor([&] { return !site->signedIn(); }));
            return;
        }
        QCOMPARE(player->playbackState(), ArchivePlayer::Unavailable);
        QVERIFY(files.remove("archive-revoked"));
        QVERIFY(files.remove("archive-created"));
        QVERIFY(marker("delay-archive"));
        play();
        commands->choose("point/second");
        QVERIFY(QTest::qWaitFor([&] {
            QFile sid(files.filePath("archive-created"));
            return sid.open(QFile::ReadOnly) && files.exists("released-" + QString::fromLatin1(sid.readAll()));
        }));
        QCOMPARE(player->playbackState(), ArchivePlayer::Closed);
        QVERIFY(!NativeFrame::source(player));
        QVERIFY(marker("site-offline"));
        QVERIFY(QTest::qWaitFor([&] { return site->state() == Workspace::Failed; }, 8000));
        QVERIFY(files.remove("site-offline"));
        site->refresh();
        QVERIFY(QTest::qWaitFor([&] { return site->ready(); }));
        QVERIFY(marker("session-expired"));
        QVERIFY(QTest::qWaitFor([&] { return !site->signedIn(); }, 8000));
        QVERIFY(files.remove("session-expired"));
        QVERIFY(marker("incompatible"));
        site->signIn(site->address());
        QVERIFY(QTest::qWaitFor([&] { return site->cause() == "incompatible_api"; }));
        QVERIFY(files.remove("incompatible"));
        site->signIn(site->address());
        QVERIFY(QTest::qWaitFor([&] { return site->ready(); }));
        QVERIFY(files.remove("delay-archive"));
        QVERIFY(files.remove("archive-created"));
        play();
        QVERIFY(QTest::qWaitFor([&] { return player->playbackState() == ArchivePlayer::Playing; }, 12000));
        // Reaching the end reuses the same transport control for a fresh, authorized replay.
        QVERIFY(QTest::qWaitFor([&] { return player->playbackState() == ArchivePlayer::Finished; }, 12000));
        bar = item(window->contentItem(), "videoTransport", true);
        QVERIFY(bar);
        pause = item(bar, "archivePause", true);
        QVERIFY(pause && pause->isEnabled());
        clickPause();
        QVERIFY(QTest::qWaitFor([&] { return player->playbackState() == ArchivePlayer::Playing; }, 8000));
        auto* liveButton = item(bar, "returnToLive", true);
        QVERIFY(liveButton);
        QTest::mouseClick(window, Qt::LeftButton, {},
                          liveButton->mapToScene(liveButton->boundingRect().center()).toPoint());
        QVERIFY(QTest::qWaitFor(
            [&] {
                const auto* live = window->property("displayedStream").value<LivePreview*>();
                return live && live->ready() && player->playbackState() == ArchivePlayer::Closed;
            },
            12000));
        QVERIFY(!pause->isVisible() && !liveButton->isVisible());
        play();
        QVERIFY(QTest::qWaitFor([&] { return player->playbackState() == ArchivePlayer::Playing; }, 8000));
        QFile created(files.filePath("archive-created"));
        QVERIFY(created.open(QFile::ReadOnly));
        const auto released = "released-" + QString::fromLatin1(created.readAll());
        QPointer<Workspace> closingSite = site;
        window->close();
        QVERIFY(QTest::qWaitFor([&] { return files.exists(released); }));
        group.finish();
        QVERIFY(QTest::qWaitFor([&] { return !closingSite || !closingSite->signedIn(); }));
        QDesktopServices::unsetUrlHandler("https");
    }
    void siteSession()
    {
        const QUrl origin(qEnvironmentVariable("BACURI_TEST_SITE"));
        QVERIFY(!site_request(origin, {}).hasRawHeader("Authorization"));
        QCOMPARE(site_request(origin, {}, "sample").rawHeader("Authorization"), QByteArray("Bearer sample"));
        Workspace site({origin, qEnvironmentVariable("BACURI_TEST_CA"), {}, 8});
        QDesktopServices::setUrlHandler("https", this, "confirm");
        site.signIn(origin.toString());
        QCOMPARE(site.state(), Workspace::Authorizing);
        QVERIFY(QTest::qWaitFor([&] { return site.state() == Workspace::Ready; }));
        QVERIFY(site.signedIn());
        QCOMPARE(site.points()->count(), 2);
        QCOMPARE(site.username(), "operator");
        QCOMPARE(site.points()->index(0).data(PointModel::Point).toMap().value("name").toString(), "Gate A");
        const QPersistentModelIndex stable = site.points()->index(0);
        const auto revision = site.points()->version();
        site.refresh();
        QVERIFY(stable.isValid() && site.points()->count() == 2);
        QVERIFY(QTest::qWaitFor([&] { return site.state() == Workspace::Failed; }));
        QCOMPARE(site.points()->count(), 2);
        QCOMPARE(site.cause(), "dependency_unavailable");
        QCOMPARE(site.failureText(), "A site service is unavailable. Try again later.");
        site.refresh();
        QVERIFY(QTest::qWaitFor([&] { return site.state() == Workspace::Ready; }));
        QVERIFY(stable.isValid());
        QCOMPARE(site.points()->version(), revision);
        site.refresh();
        site.signOut();
        QVERIFY(QTest::qWaitFor([&] { return site.state() == Workspace::Disconnected; }));
        QVERIFY(!site.signedIn());
        QVERIFY(site.username().isEmpty());
        QCOMPARE(site.points()->count(), 0);
        site.signIn(origin.toString());
        site.cancel();
        QCOMPARE(site.state(), Workspace::Disconnected);
        Workspace untrusted({origin, {}, {}, 8});
        untrusted.signIn(origin.toString());
        QVERIFY(QTest::qWaitFor([&] { return untrusted.state() == Workspace::Failed; }));
        QCOMPARE(untrusted.cause(), "certificate_untrusted");
        QCOMPARE(untrusted.failureText(), "The site certificate is not trusted.");
        QVERIFY(!untrusted.signedIn());

        WindowGroup windows({origin, qEnvironmentVariable("BACURI_TEST_CA"), {}, 8}, false);
        auto* first = windows.open();
        auto* second = windows.open();
        QVERIFY(first && second);
        auto* shared = first->property("workspace").value<Workspace*>();
        QCOMPARE(shared, second->property("workspace").value<Workspace*>());
        shared->signIn(origin.toString());
        QVERIFY(QTest::qWaitFor([&] { return shared->state() == Workspace::Ready; }));
        for (auto* window : {first, second}) {
            auto* account = item(window->contentItem(), "accountName", true);
            auto* search = item(window->contentItem(), "palette", true);
            auto* menu = item(window->contentItem(), "windowMenu", true);
            QVERIFY(account && search && menu);
            QCOMPARE(account->property("text").toString(), shared->username());
            QVERIFY(QTest::qWaitFor([&] {
                const auto box = account->mapRectToScene(account->boundingRect());
                return !box.isEmpty() && search->mapRectToScene(search->boundingRect()).right() <= box.left() &&
                       box.right() <= menu->mapRectToScene(menu->boundingRect()).left();
            }));
        }
        auto* list = item(second->contentItem(), "pointList");
        QVERIFY(list);
        QVERIFY2(QTest::qWaitFor([&] { return list->isVisible(); }),
                 qPrintable(QString("model %1, view %2, connected %3, page %4")
                                .arg(shared->points()->count())
                                .arg(list->property("count").toInt())
                                .arg(second->property("connected").toBool())
                                .arg(second->property("overview").toBool())));
        QCOMPARE(list->property("count").toInt(), 2);
        auto* search = item(second->contentItem(), "filter");
        QVERIFY(search && search->isVisible());
        search->setProperty("text", "003  gAtE");
        QCOMPARE(list->property("count").toInt(), 1);
        list->forceActiveFocus(Qt::TabFocusReason);
        const auto scroll = list->property("contentY");
        shared->refresh();
        QVERIFY(list->isVisible() && list->hasActiveFocus());
        QVERIFY(QTest::qWaitFor([&] { return shared->state() == Workspace::Ready; }));
        QVERIFY(list->hasActiveFocus());
        QCOMPARE(list->property("contentY"), scroll);
        QCOMPARE(search->property("text").toString(), "003  gAtE");
        search->setProperty("text", "unmatched");
        QCOMPARE(list->property("count").toInt(), 0);
        QCOMPARE(item(first->contentItem(), "pointList")->property("count").toInt(), 2);
        windows.finish();
        QVERIFY(QTest::qWaitFor([&] { return !shared->signedIn(); }));
        QVERIFY(!list->isVisible());
        QDesktopServices::unsetUrlHandler("https");
    }
    void cameraRegistrationRetry()
    {
        const QDir files(qEnvironmentVariable("BACURI_COMMAND_FILES"));
        QFile admin(files.filePath("commission-admin")), wrongBinding(files.filePath("wrong-binding"));
        QVERIFY(admin.open(QFile::WriteOnly));
        const auto cleanup = qScopeGuard([&] {
            admin.remove();
            wrongBinding.remove();
            QDesktopServices::unsetUrlHandler("https");
        });
        QDesktopServices::setUrlHandler("https", this, "confirm");
        WindowGroup windows(
            {QUrl(qEnvironmentVariable("BACURI_TEST_SITE")), qEnvironmentVariable("BACURI_TEST_CA"), {}, 8},
            false);
        auto* window = windows.open();
        QVERIFY(window);
        auto* site = window->property("workspace").value<Workspace*>();
        site->signIn(site->address());
        QVERIFY(QTest::qWaitFor([&] { return site->ready(); }));
        QVERIFY(QMetaObject::invokeMethod(window, "openCameraSetup"));
        auto* setup = window->findChild<CameraSetup*>("cameraSetup");
        QVERIFY(setup && QTest::qWaitFor([&] { return !setup->busy(); }));
        setup->save("Gate", "rtsps://camera/main", "rtsps://camera/sub", {}, {}, false, false, false);
        QVERIFY(QTest::qWaitFor([&] { return setup->retryPending() && !setup->busy(); }));
        QCOMPARE(setup->cause(), "dependency_unavailable");
        setup->retryRegistration();
        QVERIFY(QTest::qWaitFor([&] { return !setup->busy() && !setup->retryPending(); }));
        QCOMPARE(setup->cameras().size(), 1);
        QCOMPARE(setup->camera().value("name").toString(), "Gate");
        QVERIFY(wrongBinding.open(QFile::WriteOnly));
        auto* player = window->findChild<ArchivePlayer*>("commissioningPlayer");
        auto* button = item(window->contentItem(), "newCameraRecording", true);
        QVERIFY(player && button && button->isEnabled() && QMetaObject::invokeMethod(button, "click"));
        QVERIFY(QTest::qWaitFor([&] { return player->playbackState() == ArchivePlayer::Unavailable; }));
        QVERIFY(!item(window->contentItem(), "confirmRecording")->isEnabled());
    }

    void siteAdministration()
    {
        const QDir shared(qEnvironmentVariable("BACURI_COMMISSION_RUNTIME"));
        const QString address = "https://localhost:8443";
        const SignInOptions options{QUrl(address), shared.filePath("site.crt"), "tests/desktop/hand-over-url", 45};
        auto readFile = [&](const QString& name) {
            QFile file(shared.filePath(name));
            return file.open(QFile::ReadOnly) ? QString::fromUtf8(file.readAll()).trimmed() : QString{};
        };
        const auto stage = [&](const QString& name, bool wait = true) {
            QFile marker(shared.filePath(name));
            if (!marker.open(QFile::WriteOnly))
                return false;
            marker.close();
            return !wait || QTest::qWaitFor([&] { return shared.exists(name + "-ok"); }, 60000);
        };
        WindowGroup windows(options, false);
        auto* window = windows.open();
        QVERIFY(window && QTest::qWaitForWindowExposed(window));
        auto* prefs =
            windows.engine().singletonInstance<Preferences*>("Bacuri.Vms.Client.Settings", "Preferences");
        prefs->setLanguage("ru");
        auto* workspace = window->property("workspace").value<Workspace*>();
        workspace->signIn(address);
        QVERIFY(QTest::qWaitFor([&] { return workspace->ready(); }, 45000));
        auto* registry = window->findChild<WindowCommands*>("commandRegistry");
        registry->invoke("administration");
        auto* admin = window->findChild<SiteAdministration*>("siteAdministration");
        auto* root = window->contentItem();
        auto* page = item(root, "siteAdministrationPage");
        QVERIFY(admin && page);
        const auto ready = [&] {
            return QTest::qWaitFor([&] { return !admin->busy(); }, 12000) && admin->editable() &&
                   admin->cause().isEmpty();
        };
        const auto section = [&](const QString& name) { return page->setProperty("section", name) && ready(); };
        const auto cardsAligned = [&](const char* leftName, const char* rightName) {
            const auto* left = item(root, leftName, true);
            const auto* right = item(root, rightName, true);
            return left && right && left->width() > 0 && right->x() >= left->x() + left->width() &&
                   left->y() == right->y() && left->height() > 0 && left->height() == right->height();
        };
        const auto setText = [&](const char* name, const QString& text) {
            auto* field = item(root, name, true);
            return field && field->setProperty("text", text);
        };
        const auto click = [&](const char* name) {
            auto* b = item(root, name, true);
            return b && b->isEnabled() && QMetaObject::invokeMethod(b, "click");
        };
        const auto openEditor = [&](const char* button, const char* field) {
            return click(button) &&
                   QTest::qWaitFor([&] { return page->property("editing").toBool() && item(root, field, true); });
        };
        const auto idFor = [&](const QString& key, const QString& field, const QString& value) {
            for (const auto& v : admin->data().value(key).toList())
                if (v.toMap().value(field) == value)
                    return v.toMap().value("id").toString();
            return QString{};
        };
        const auto save = [&](const QString& op, const QString& id, const QVariantMap& values) {
            admin->save(op, id, values);
            if (ready())
                return true;
            qWarning() << op << admin->cause();
            return false;
        };
        QVERIFY2(ready(), qPrintable(admin->cause()));
        QVERIFY(!item(root, "adminUsername", true));
        QVERIFY(openEditor("addAdminRecord", "adminUsername"));
        QVERIFY(setText("adminUsername", "discarded"));
        QTest::keyClick(window, Qt::Key_Escape);
        QVERIFY(QTest::qWaitFor([&] { return !page->property("editing").toBool(); }));
        QVERIFY(openEditor("addAdminRecord", "adminUsername"));
        QCOMPARE(item(root, "adminUsername", true)->property("text").toString(), QString{});
        QVERIFY(stage("other-edit"));
        QVERIFY(setText("adminUsername", "desk-user") && setText("adminPassword", QUuid::createUuid().toString()));
        QVERIFY(click("saveAdminUser"));
        QVERIFY(QTest::qWaitFor([&] { return !admin->busy(); }));
        QCOMPARE(admin->cause(), "precondition_failed");
        QVERIFY(!admin->editable());
        admin->reload();
        QVERIFY(ready());
        QVERIFY(openEditor("addAdminRecord", "adminUsername"));
        QVERIFY(setText("adminUsername", "desk-user") && setText("adminPassword", QUuid::createUuid().toString()));
        QVERIFY(click("saveAdminUser") && ready());
        const auto user = idFor("users", "username", "desk-user"),
                   observer = idFor("users", "username", "observer");
        QVERIFY(!user.isEmpty() && !observer.isEmpty());
        QVERIFY(save("user", user, {{"role", "operator"}, {"enabled", false}}));
        capture(window, "admin-users-ru", "Пользователи");
        QVERIFY(section("groups"));
        const auto point = readFile("point");
        QVERIFY(save("group", "", {{"name", "Entrances"}, {"points", QStringList{point}}}));
        const auto group = idFor("resource-groups", "name", "Entrances");
        QVERIFY(!group.isEmpty());
        QVERIFY(stage("login-operator", false));
        WindowGroup operators(options, false);
        auto* other = operators.open();
        auto* operatorSite = other->property("workspace").value<Workspace*>();
        operatorSite->signIn(address);
        QVERIFY(QTest::qWaitFor([&] { return operatorSite->ready(); }, 45000));
        QVERIFY(operatorSite->adminSites().isEmpty());
        other->findChild<WindowCommands*>("commandRegistry")->invoke("administration");
        QVERIFY(!other->findChild<SiteAdministration*>());
        QVERIFY(section("grants"));
        QVERIFY(save("grant", "", {{"user_id", observer}, {"group_id", group}, {"action", "view"}}));
        QVERIFY(stage("granted"));
        QVERIFY(QTest::qWaitFor([&] { return !operatorSite->point(point).isEmpty(); }, 12000));
        for (const QString action :
             {"audio", "audio_record", "audio_talk", "ptz", "protect", "export", "export_masked"}) {
            QVERIFY(save("grant", "", {{"user_id", observer}, {"point_id", point}, {"action", action}}));
            QString grant;
            for (const auto& entry : admin->data()["grants"].toList()) {
                const auto row = entry.toMap();
                if (row.value("user_id") == observer && row.value("point_id") == point &&
                    row.value("action") == action) {
                    grant = row.value("id").toString();
                    break;
                }
            }
            QVERIFY(!grant.isEmpty() && save("grant", grant, {}));
        }
        QVERIFY(stage("live-access"));
        const auto revision = readFile("live-revision");
        QVERIFY(QTest::qWaitFor(
            [&] {
                const auto row = operatorSite->point(point);
                return row.value("connection") == "online" && row.value("can_preview").toBool() &&
                       row.value("access_revision") == revision;
            },
            30000));
        other->findChild<WindowCommands*>("commandRegistry")->choose("point/" + point);
        auto playing = [&] {
            auto* live = other->property("displayedStream").value<LivePreview*>();
            return live && live->ready();
        };
        QVERIFY(QTest::qWaitFor(playing, 30000));
        QElapsedTimer cutoff;
        cutoff.start();
        QVERIFY(save("grant", idFor("grants", "action", "view"), {}));
        QVERIFY(QTest::qWaitFor([&] { return !playing(); }, 5000));
        qInfo() << "Native live view closed after revocation (ms)" << cutoff.elapsed();
        QVERIFY(stage("revoked"));
        QVERIFY(QTest::qWaitFor([&] { return operatorSite->point(point).isEmpty(); }, 12000));
        QVERIFY(section("privacy"));
        window->requestActivate();
        auto* frame = item(root, "maskFrame", true);
        QVERIFY(frame);
        for (const auto* output : {"mask-live", "mask-archive", "mask-thumbnail", "mask-export"})
            QVERIFY(click(output));
        QCOMPARE(item(root, "mask-live")->y(), item(root, "mask-export")->y());
        QVERIFY(QTest::qWaitForWindowActive(window));
        auto* reference = frame->findChild<LivePreview*>("maskReference");
        QVERIFY(reference && QTest::qWaitFor([&] { return reference->ready(); }, 20000));
        QVERIFY(frame->width() > 100 && frame->height() > 100);
        const auto origin = frame->mapToScene(QPointF(frame->width() * .1, frame->height() * .05)).toPoint();
        const auto limit = origin + QPoint(80, 50);
        QTest::mousePress(window, Qt::LeftButton, {}, origin);
        QTest::mouseMove(window, limit);
        QTest::mouseRelease(window, Qt::LeftButton, {}, limit);
        QVERIFY(QTest::qWaitFor([&] {
            return item(root, "maskForm")->property("boxes").value<QJSValue>().property("length").toInt() == 1;
        }));
        capture(window, "admin-mask-ru", "Маски приватности");
        checkCompactForm(window, "workspaceScroll", "admin-mask-ru-compact.png");
        QVERIFY(click("saveMask") && ready());
        const auto policy = admin->data()["privacy-policies"].toList().first().toMap();
        QCOMPARE(policy.value("regions").toList().size(), 1);
        QVERIFY(policy.value("live").toBool() && policy.value("export").toBool());
        auto fullMask = policy;
        fullMask.remove("point_id");
        fullMask["regions"] = QVariantList{QVariantMap{{"left", 0}, {"top", 0}, {"right", 1}, {"bottom", 1}}};
        QVERIFY(save("privacy", point, fullMask));
        QVERIFY(section("identity"));
        QVERIFY(stage("masked"));
        const auto maskRevision = readFile("mask-revision");
        QVERIFY(QTest::qWaitFor(
            [&] {
                const auto row = workspace->point(point);
                return row.value("connection") == "online" && row.value("access_revision") == maskRevision &&
                       row.value("can_live").toBool() && !row.value("can_preview", true).toBool();
            },
            12000));
        auto* viewer = windows.open();
        QVERIFY(viewer && QTest::qWaitForWindowExposed(viewer));
        viewer->findChild<WindowCommands*>("commandRegistry")->choose("point/" + point);
        auto blackFrame = [&](QObject* player, const QString& filename) {
            const auto* source = NativeFrame::source(player);
            if (!source)
                return false;
            const auto frame =
                NativeFrame::decode(source->sample()).image.convertToFormat(QImage::Format_Grayscale8);
            if (frame.isNull())
                return false;
            for (int y = 0; y < frame.height(); ++y)
                if (*std::max_element(frame.constScanLine(y), frame.constScanLine(y) + frame.width()) > 20)
                    return false;
            return frame.save(QDir(qEnvironmentVariable("BACURI_SHELL_REPORT")).filePath(filename));
        };
        QVERIFY(QTest::qWaitFor(
            [&] {
                auto* live = viewer->property("displayedStream").value<LivePreview*>();
                return live && live->ready() && blackFrame(live, "masked-live.png");
            },
            20000));
        QMetaObject::invokeMethod(viewer, "closeDisplayedStream");
        auto* archive = viewer->findChild<ArchivePlayer*>("archivePlayer");
        const auto span = QJsonDocument::fromJson(readFile("mask-interval").toUtf8()).object().toVariantMap();
        archive->open(workspace, point, span);
        QVERIFY2(QTest::qWaitFor([&] { return blackFrame(archive, "masked-archive.png"); }, 20000),
                 qPrintable(archive->failure()));
        archive->close();
        viewer->close();
        QVERIFY(section("identity"));
        const QString issuer = "https://keycloak:8443/realms/bacuri";
        const QVariantMap provider{{"enabled", true},
                                   {"issuer", issuer},
                                   {"client_id", "bacuri-site"},
                                   {"admin_acr", "2"},
                                   {"client_secret", readFile("idp-secret")}};
        QVERIFY(save("provider", "", provider));
        auto invalid = provider;
        invalid["issuer"] = "https://localhost:1/unavailable";
        admin->save("provider", "", invalid);
        QVERIFY(QTest::qWaitFor([&] { return !admin->busy(); }));
        QCOMPARE(admin->cause(), "identity_unavailable");
        QVERIFY(save("bind", observer, {{"issuer", issuer}, {"subject", "desk-subject"}}));
        QVERIFY(stage("bound"));
        admin->reload();
        QVERIFY(ready());
        QCOMPARE(idFor("users", "subject", "console-subject"), observer);
        QVERIFY(save("unbind", observer, {}));
        QVERIFY(section("audit"));
        admin->searchAudit({}, QDateTime::currentDateTimeUtc().addSecs(-300).toString(Qt::ISODate), {});
        QVERIFY(ready());
        QVERIFY(!admin->data().value("audit/search").toList().isEmpty());
        QVERIFY(item(root, "auditHistory", true) && !item(root, "auditHistory")->property("checked").toBool());
        QVERIFY(click("auditHistory"));
        QVERIFY(item(root, "auditHistory")->property("checked").toBool());
        QVERIFY(section("storage"));
        QVERIFY(QTest::qWaitFor([&] { return cardsAligned("volumeCard", "retentionCard"); }));
        capture(window, "admin-storage-ru", "Политика хранения");
        QVERIFY(!admin->retentionImpact(1).isEmpty());
        QVERIFY(!item(root, "retentionDays", true));
        QVERIFY(openEditor("editRetention", "retentionDays"));
        QVERIFY(item(root, "retentionDays")->width() < window->width() / 4);
        QCOMPARE(item(root, "retentionDays")->mapToScene({}).y(),
                 item(root, "retentionReserve")->mapToScene({}).y());
        QVERIFY(setText("retentionDays", "1") && setText("retentionReserve", "21"));
        capture(window, "admin-retention-ru", "Применить сокращённый срок");
        checkCompactForm(window, "adminScroll", "admin-retention-ru-compact.png");
        QVERIFY(click("saveRetention") && ready());
        QCOMPARE(admin->data()["storage/volumes"].toMap()["days"].toInt(), 1);
        QVERIFY(stage("low-space"));
        admin->reload();
        QVERIFY(ready());
        QCOMPARE(admin->data()["storage/volumes"].toMap()["volume"].toMap()["state"], "low_space");
        QVERIFY(stage("offline"));
        admin->reload();
        QVERIFY(ready());
        QVERIFY(admin->data()["storage/volumes"].toMap()["volume"].isNull());
        prefs->setLanguage("en");
        prefs->setTheme("dark");
        capture(window, "admin-recorder-offline-en", "Recorder unavailable");
        QVERIFY2(section("node"), qPrintable(admin->cause()));
        QVERIFY(!admin->data()["settings"].toMap()["mode"].toString().isEmpty());
        admin->probe("administrator");
        QVERIFY2(ready(), qPrintable(admin->cause()));
        admin->probe("cancel");
        QVERIFY2(ready(), qPrintable(admin->cause()));
        auto jobState = [&] { return admin->data()["probe"].toMap()["job"].toMap()["state"].toString(); };
        QCOMPARE(jobState(), "cancelled");
        const auto bounds = [&](const char* name) -> QRectF {
            const auto* control = item(root, name, true);
            return control ? control->mapRectToScene(QRectF(0, 0, control->width(), control->height())) : QRectF{};
        };
        const auto nodeActionsFit = [&](bool paired) {
            const auto hardware = bounds("hardwareCheckCard");
            const auto assignments = bounds("assignmentsCard");
            const auto check = bounds("runHardwareCheck");
            const auto steps = bounds("probeHistory");
            const auto configure = bounds("editAcceleration");
            const auto details = bounds("assignmentDetails");
            if (check.isEmpty() || steps.isEmpty() || configure.isEmpty() || details.isEmpty() ||
                !hardware.contains(check) || !hardware.contains(steps) ||
                !assignments.contains(configure) || !assignments.contains(details))
                return false;
            if (!paired)
                return assignments.top() >= hardware.bottom() && hardware.left() == assignments.left() &&
                       hardware.left() >= 0 && std::max(hardware.right(), assignments.right()) <= window->width();
            const auto sameRow = [](const QRectF& left, const QRectF& right) {
                return std::abs(left.top() - right.top()) <= 1 && std::abs(left.bottom() - right.bottom()) <= 1;
            };
            return cardsAligned("hardwareCheckCard", "assignmentsCard") &&
                   sameRow(check, configure) && sameRow(steps, details);
        };
        QTRY_VERIFY(nodeActionsFit(true));
        capture(window, "admin-probe-cancelled-en", "Cancelled");
        {
            const auto size = window->size();
            const auto scale = prefs->textScale();
            const auto language = prefs->language();
            const auto restore = qScopeGuard([&] {
                prefs->setLanguage(language);
                prefs->setTextScale(scale);
                window->resize(size);
            });
            prefs->setLanguage("ru");
            window->resize(860, 640);
            prefs->setTextScale(1.25);
            QTRY_VERIFY(nodeActionsFit(true));
            capture(window, "admin-node-actions-ru", "Проверка оборудования");
            window->resize(window->minimumWidth(), 680);
            prefs->setTextScale(2.);
            QTRY_VERIFY(nodeActionsFit(false));
            checkFormWidth(window, item(root, "workspaceScroll", true));
            capture(window, "admin-node-actions-compact-ru", "Проверка оборудования");
        }
        admin->probe("prepare_gpu");
        QVERIFY2(ready(), qPrintable(admin->cause()));
        QVERIFY(item(root, "probeHistory", true) && !item(root, "probeHistory")->property("checked").toBool());
        QVERIFY(item(root, "assignmentDetails", true) &&
                !item(root, "assignmentDetails")->property("checked").toBool());
        capture(window, "admin-probe-active-en", "Cancel hardware check");
        QTRY_VERIFY(nodeActionsFit(true));
        const auto collapsedHeight = item(root, "hardwareCheckCard")->height();
        QVERIFY(click("probeHistory"));
        QVERIFY(QTest::qWaitFor([&] {
            return nodeActionsFit(true) && item(root, "hardwareCheckCard")->height() > collapsedHeight;
        }));
        QVERIFY(click("assignmentDetails"));
        capture(window, "admin-node-details-en", "Applied assignments");
        QTRY_VERIFY(nodeActionsFit(true));
        QVERIFY(click("probeHistory") && click("assignmentDetails"));
        QVERIFY(QTest::qWaitFor([&] { return jobState() == "completed" || jobState() == "failed"; }, 240000));
        QCOMPARE(jobState(), "completed");
        const QVariantMap automatic{{"mode", "auto"}};
        admin->previewNode(automatic);
        if (!shared.exists("expect-gpu") && !ready()) {
            QCOMPARE(admin->cause(), "acceleration_device_unavailable");
            return;
        }
        QVERIFY2(ready(), qPrintable(admin->cause()));
        const auto decisions = admin->data()["preview"].toMap()["decisions"].toList();
        QString task;
        for (const auto& row : decisions)
            if (row.toMap()["device_id"] != "cpu") {
                task = row.toMap()["task"].toString();
                break;
            }
        QVERIFY(!task.isEmpty());
        QVERIFY(save("node", "", automatic));
        QCOMPARE(admin->data()["settings"].toMap()["mode"], "auto");
        const QVariantMap manual{{"mode", "manual"}, {"gpu_tasks", QStringList{task}}};
        admin->previewNode(manual);
        QVERIFY2(ready(), qPrintable(admin->cause()));
        QVERIFY(save("node", "", manual));
        prefs->setLanguage("ru");
        prefs->setTheme("light");
        capture(window, "admin-node-manual-ru", "Ручное назначение");
        QVERIFY(openEditor("editAcceleration", "gpu-export"));
        auto* firstTask = item(root, "gpu-archive_analysis", true);
        auto* secondTask = item(root, "gpu-export", true);
        QVERIFY(firstTask && secondTask);
        QCOMPARE(firstTask->y(), secondTask->y());
        capture(window, "admin-node-editor-ru", "Анализ архива");
        const auto originalSize = window->size();
        window->resize(440, 680);
        QVERIFY(QTest::qWaitFor([&] {
            auto* last = item(root, "gpu-thumbnail", true);
            if (!last)
                return false;
            const auto lastPosition = last->mapToScene({});
            return lastPosition.x() >= 0 && lastPosition.x() + last->width() <= window->width();
        }));
        capture(window, "admin-node-editor-narrow-ru", "Анализ архива");
        window->resize(originalSize);
        QTest::keyClick(window, Qt::Key_Escape);
        QVERIFY(QTest::qWaitFor([&] { return !page->property("editing").toBool(); }));
        QVERIFY(save("node", "", {{"mode", "cpu_only"}}));
    }

    void offlineExport()
    {
        const QDir files(qEnvironmentVariable("BACURI_OFFLINE_EXPORT_FILES"));
        const auto local = [&](const QString& name) { return QUrl::fromLocalFile(files.filePath(name)); };
        const auto trust = local("trusted-key.json");
        OfflineExport replacement;
        replacement.open(local("h264.tar"), trust);
        QCOMPARE(replacement.status(), "verifying");
        replacement.stop();
        replacement.open(local("h265.tar"), trust);
        QTRY_COMPARE(replacement.status(), "verified");
        QCOMPARE(replacement.codec(), "h265");
        WindowGroup group({}, false);
        group.engine().singletonInstance<Preferences*>("Bacuri.Vms.Client.Settings", "Preferences")->setLanguage("ru");
        auto* window = group.openExport(local("h264.tar"), trust);
        QVERIFY(window && QTest::qWaitForWindowExposed(window));
        {
            QQmlComponent component(&group.engine());
            component.setData("import org.freedesktop.gstreamer.Qt6GLVideoItem\nGstGLQt6VideoItem {}", {});
            std::unique_ptr<QObject> object(component.create());
            auto* surface = qobject_cast<QQuickItem*>(object.get());
            QVERIFY2(surface, qPrintable(component.errorString()));
            replacement.attach(surface);
            surface->setSize(QSizeF(160, 90));
            surface->setParentItem(window->contentItem());
            QVERIFY2(QTest::qWaitFor([&] { return replacement.frame(); }, 20000), qPrintable(replacement.error()));
            surface->setParentItem(nullptr);
            QVERIFY(!replacement.frame() && !replacement.playing());
        }
        auto* player = window->findChild<OfflineExport*>("offlineExportPlayer");
        QVERIFY(player);
        auto* bundleName = item(window->contentItem(), "offlineBundleName", true);
        QVERIFY(bundleName);
        const QString special = "Camera %20 (50%) #1.tar";
        QVERIFY(window->setProperty("bundle", local(special)));
        QCOMPARE(bundleName->property("text").toString(), special);
        QCOMPARE(bundleName->property("path").toString(), files.filePath(special));
        QVERIFY(window->setProperty("bundle", local("h264.tar")));
        const QDir report(qEnvironmentVariable("BACURI_SHELL_REPORT"));
        for (const auto& codec : {QString("h264"), QString("h265")}) {
            if (codec == "h265") {
                window->setProperty("bundle", local("h265.tar"));
                player->open(local("h265.tar"), trust);
            }
            QVERIFY2(QTest::qWaitFor([&] { return player->frame() || !player->error().isEmpty(); }, 20000),
                     qPrintable(player->status()));
            QCOMPARE(player->error(), QString{});
            QCOMPARE(player->status(), "verified");
            QCOMPARE(player->codec(), codec);
            QCOMPARE(player->position(), player->begin());
            QTest::qWait(120);
            QVERIFY(window->grabWindow().save(report.filePath(codec + ".png")));
            player->toggle();
            QVERIFY(QTest::qWaitFor([&] { return player->position() >= player->begin() + 100; }));
            QVERIFY(QTest::qWaitFor([&] { return player->gap(); }));
            QVERIFY(!player->playing() && !player->frame());
            const auto split = player->begin() + (codec == "h264" ? 1000 : 600);
            QCOMPARE(player->position(), split);
            if (codec == "h265")
                QVERIFY(window->grabWindow().save(report.filePath("gap.png")));
            player->seek(split + 200);
            QVERIFY(player->gap());
            player->next();
            QVERIFY(QTest::qWaitFor([&] { return player->frame(); }));
            QCOMPARE(player->position(), split + 700);
            player->seek(player->begin() + 400);
            QVERIFY(QTest::qWaitFor([&] { return player->frame(); }));
            QCOMPARE(player->position(), player->begin() + 400);
        }
        for (const auto& name : {"signature", "media", "extra", "missing", "traversal", "h265"}) {
            const auto bundle = local(QString(name) + ".tar");
            const auto key = QByteArrayView(name) == "h265" ? local("wrong-key.json") : trust;
            window->setProperty("bundle", bundle);
            window->setProperty("trustedKey", key);
            player->open(bundle, key);
            QVERIFY(QTest::qWaitFor([&] { return player->status() == "failed"; }));
            QVERIFY(!player->frame() && player->point().isEmpty() && !player->error().isEmpty());
        }
        checkCompactForm(window, "offlineScroll", "offline-compact.png");
        QVERIFY(window->grabWindow().save(report.filePath("refused.png")));
        window->close();
    }

    void exportQueue()
    {
        const auto phase = qEnvironmentVariable("BACURI_QUEUE_PHASE");
        QVERIFY(phase == "prepare" || phase == "interrupt" || phase == "restore");
        const QDir files(qEnvironmentVariable("BACURI_COMMAND_FILES"));
        const auto marker = [&](const QString& name) {
            QFile file(files.filePath(name));
            return file.open(QIODevice::WriteOnly | QIODevice::NewOnly);
        };
        const auto requests = [&] {
            QFile log(files.filePath("export-requests"));
            return log.open(QIODevice::ReadOnly) ? log.readAll().count('\n') : 0;
        };
        if (phase == "interrupt")
            QVERIFY(marker("export-denied"));
        if (phase == "restore")
            QVERIFY(QFile::remove(files.filePath("hold-exports")));
        const auto address = qEnvironmentVariable("BACURI_TEST_SITE");
        WindowGroup group({QUrl(address), qEnvironmentVariable("BACURI_TEST_CA"), {}, 90}, false);
        QDesktopServices::setUrlHandler("https", this, "confirm");
        auto* window = group.open();
        QVERIFY(window && QTest::qWaitForWindowExposed(window));
        auto* site = window->property("workspace").value<Workspace*>();
        site->signIn(address);
        QVERIFY2(QTest::qWaitFor([&] { return site->ready(); }, 8000), qPrintable(site->failureText()));
        auto* queue = site->exports();
        const QStringList cameras{"00000000-0000-4000-8000-000000000003", "00000000-0000-4000-8000-000000000009",
                                  "00000000-0000-4000-8000-000000000100"};
        const QString from = "2000-01-01T12:00:00.000Z", to = "2000-01-01T12:00:06.000Z";
        const auto state = [&](qsizetype index) { return queue->rows().at(index).toMap().value("state").toString(); };
        const auto count = [&](const QString& wanted) {
            return std::ranges::count_if(queue->rows(), [&](const auto& row) { return row.toMap().value("state") == wanted; });
        };
        const auto archives = [&] { return files.entryList({"*.tar"}, QDir::Files); };
        const auto partials = [&] { return files.entryList({".bacuri-export-*"}, QDir::Files | QDir::Hidden); };
        const auto first = files.filePath("first.tar");
        if (phase == "prepare") {
            QCOMPARE(queue->rows().size(), 0);
            QVERIFY(queue->submit(cameras[0], from, to, QUrl::fromLocalFile(first), {}).isEmpty());
            QVERIFY(QTest::qWaitFor([&] { return !queue->busy(); }));
            QCOMPARE(state(0), "complete");
            const auto originalStamp = QFileInfo(first).lastModified();
            QFile stamp(files.filePath("first-written"));
            QVERIFY(stamp.open(QIODevice::WriteOnly));
            const auto bytes = QByteArray::number(originalStamp.toMSecsSinceEpoch());
            QCOMPARE(stamp.write(bytes), bytes.size());
            stamp.close();
            queue->setPaused(true);
            QVERIFY(queue->paused());
            auto* nav = window->property("navigation").value<Navigation*>();
            window->setProperty("investigationPoints", cameras);
            window->setProperty("investigationTime", from);
            nav->push(Navigation::Investigation, {}, {{"id", "back"}, {"role", "control"}});
            const auto find = [&](const QString& name) { return item(window->contentItem(), name, true); };
            QVERIFY(QTest::qWaitFor([&] { return find("investigationStart") && find("investigationEnd"); }));
            find("investigationStart")->setProperty("text", from);
            find("investigationEnd")->setProperty("text", to);
            QVERIFY(QMetaObject::invokeMethod(find("investigationSearch"), "click"));
            QVERIFY(QTest::qWaitFor([&] {
                const auto* button = find("investigationExportGroup");
                return button && button->isEnabled();
            }));
            auto* folder = window->findChild<QObject*>("groupExportFolder");
            QVERIFY(folder && folder->setProperty("currentFolder", QUrl::fromLocalFile(files.path())));
            QVERIFY(QMetaObject::invokeMethod(find("investigationExportGroup"), "click"));
            QVERIFY(QTest::qWaitFor([&] { return folder->property("visible").toBool(); }));
            QVERIFY(folder->setProperty("selectedFolder", QUrl::fromLocalFile(files.path())));
            QVERIFY(QMetaObject::invokeMethod(folder, "accept"));
            QVERIFY(QTest::qWaitFor([&] { return queue->rows().size() == 4; }));
            QCOMPARE(count("queued"), 3);
            const auto last = queue->rows().last().toMap();
            QCOMPARE(last.value("group"), queue->rows().at(1).toMap().value("group"));
            QVERIFY(!last.value("group").toString().isEmpty());
            QCOMPARE(last.value("start").toString(), from);
            QCOMPARE(last.value("end").toString(), to);
            queue->cancel(last.value("id").toString());
            QCOMPARE(state(3), "cancelled");
            queue->retry(last.value("id").toString());
            QCOMPARE(state(3), "queued");
            QVERIFY(marker("hold-exports"));
            queue->setPaused(false);
            QCOMPARE(count("running"), 2);
            QVERIFY(QTest::qWaitFor([&] { return requests() == 3; }));
            queue->setPaused(true);
            QCOMPARE(count("queued"), 3);
            QCOMPARE(archives(), QStringList{"first.tar"});
            QVERIFY(partials().isEmpty());
            QVERIFY(window->grabWindow().save(QDir(qEnvironmentVariable("BACURI_SHELL_REPORT")).filePath("queue-paused.png")));
            site->signOut();
            QVERIFY(QTest::qWaitFor([&] { return site->state() == Workspace::Disconnected; }));
            QVERIFY(queue->rows().isEmpty());
        } else {
            QCOMPARE(queue->rows().size(), 4);
            QCOMPARE(state(0), "complete");
            QCOMPARE(state(3), "cancelled");
            if (phase == "interrupt") {
                QVERIFY(queue->paused());
                QCOMPARE(count("queued"), 2);
                queue->setPaused(false);
                QCOMPARE(count("running"), 2);
                QVERIFY(QTest::qWaitFor([&] { return requests() == 5; }));
                QCOMPARE(partials().size(), 2);
                QVERIFY(marker("client-interrupted"));
                // Leave the journal and staging files exactly as after an interrupted client process.
                std::_Exit(EXIT_SUCCESS);
            }
            QVERIFY(!queue->paused());
            QVERIFY(QTest::qWaitFor([&] { return !queue->busy(); }));
            QCOMPARE(count("complete"), 3);
            QCOMPARE(requests(), 7);
            QCOMPARE(archives().size(), 3);
            QVERIFY(partials().isEmpty());
            QFile stamp(files.filePath("first-written"));
            QVERIFY(stamp.open(QIODevice::ReadOnly));
            QCOMPARE(QFileInfo(first).lastModified().toMSecsSinceEpoch(), stamp.readAll().toLongLong());
        }
        QDesktopServices::unsetUrlHandler("https");
    }

    void videoRules()
    {
        const QDir files(qEnvironmentVariable("BACURI_COMMISSION_RUNTIME"));
        const auto read = [&](const QString& name) {
            QFile file(files.filePath(name));
            return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()).trimmed() : QString{};
        };
        const auto notifySite = [&](const QString& name, const QString& ack) {
            QFile signal(files.filePath(name));
            QVERIFY(signal.open(QIODevice::WriteOnly));
            signal.close();
            QVERIFY2(QTest::qWaitFor([&] { return read(ack) == "ok"; }, 25000), qPrintable(ack));
        };
        const auto point = read("point");
        const QString address = "https://localhost:8443";
        WindowGroup group({QUrl(address), files.filePath("site.crt"), "tests/desktop/hand-over-url", 45}, false);
        auto* window = group.open();
        QVERIFY(window && QTest::qWaitForWindowExposed(window));
        window->showMaximized();
        group.engine()
            .singletonInstance<Preferences*>("Bacuri.Vms.Client.Settings", "Preferences")
            ->setLanguage("ru");
        auto* site = window->property("workspace").value<Workspace*>();
        QVERIFY(site);
        site->signIn(address);
        QVERIFY(QTest::qWaitFor([&] { return site->ready() && !site->point(point).isEmpty(); }, 30000));
        QVERIFY(QMetaObject::invokeMethod(window, "openPoint", Q_ARG(QVariant, point), Q_ARG(QVariant, true)));
        const auto find = [&](const QString& name) { return item(window->contentItem(), name, true); };
        const auto click = [&](const QString& name) {
            auto* button = find(name);
            QVERIFY2(button && button->isEnabled(), qPrintable(name));
            QVERIFY(QMetaObject::invokeMethod(button, "click"));
        };
        click("cameraVideoRule");
        VideoRuleEditor* editor{};
        QVERIFY(QTest::qWaitFor(
            [&] {
                editor = window->findChild<VideoRuleEditor*>("videoRuleEditor");
                return editor && editor->revision() == "0" && find("ruleDrawing");
            },
            25000));
        const auto draw = [&](QPointF a, QPointF b) {
            auto* area = find("ruleDrawing");
            QVERIFY(area && area->isEnabled());
            const auto pos = [&](QPointF p) {
                return area->mapToScene({p.x() * area->width(), p.y() * area->height()}).toPoint();
            };
            QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, pos(a));
            QTest::mouseMove(window, pos(b), 30);
            QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, pos(b));
        };
        draw({.04, .04}, {.96, .96});
        QTRY_COMPARE(editor->rule().value("include").toList().size(), 1);
        capture(window, "rule-live", "Локальный детектор движения");
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(find("keepEditing") && find("keepEditing")->hasActiveFocus());
        QTest::keyClick(window, Qt::Key_Space);
        QTRY_VERIFY(!find("keepEditing"));
        QCOMPARE(editor->rule().value("include").toList().size(), 1);
        selectOption(window, find("ruleSource"), 1);
        QCOMPARE(editor->rule().value("include").toList().size(), 0);
        selectOption(window, find("ruleSource"), 0);
        QCOMPARE(editor->rule().value("include").toList().size(), 1);
        click("ruleTabs-2");
        QVERIFY(find("ruleTrialFrom")->setProperty("text", read("start")));
        QVERIFY(find("ruleTrialUntil")->setProperty("text", read("end")));
        click("ruleTrialRun");
        QTRY_VERIFY(!editor->busy());
        QVERIFY2(editor->trial().value("complete").toBool(), qPrintable(editor->error()));
        const auto hits = editor->trial().value("hits").toList();
        QCOMPARE(hits.size(), 1);
        click("ruleHit-" + hits.first().toString());
        auto* archive = window->findChild<ArchivePlayer*>("archivePlayer");
        QVERIFY(archive && QTest::qWaitFor([&] { return archive->hasPicture() && find("ruleDrawing"); }, 15000));
        QCOMPARE(archive->position(), QDateTime::fromString(hits.first().toString(), Qt::ISODateWithMs));
        click("ruleGeometryMode-1");
        draw({.01, .01}, {.99, .99});
        QTRY_COMPARE(editor->rule().value("exclude").toList().size(), 1);
        click("ruleTabs-2");
        click("ruleTrialRun");
        QTRY_VERIFY(!editor->busy());
        QVERIFY(editor->trial().value("complete").toBool());
        QVERIFY(editor->trial().value("hits").toList().isEmpty());
        notifySite("checked-trial", "trial-isolated");
        QVERIFY(find("ruleTrialFrom")
                    ->setProperty("text", QDateTime::fromString(read("start"), Qt::ISODateWithMs)
                                              .addSecs(-60)
                                              .toString(Qt::ISODateWithMs)));
        click("ruleTrialRun");
        QTRY_VERIFY(!editor->busy());
        QVERIFY(editor->trial().contains("complete") && !editor->trial().value("complete").toBool());
        capture(window, "rule-partial", "Интервал проверен частично");
        click("ruleTabs-0");
        click("ruleGeometryMode-2");
        draw({.2, .25}, {.85, .7});
        QTRY_COMPARE(editor->rule().value("line").toList().size(), 4);
        const auto originalLine = editor->rule().value("line").toList();
        draw({originalLine[0].toDouble(), originalLine[1].toDouble()}, {.26, .32});
        const auto movedLine = editor->rule().value("line").toList();
        QVERIFY(std::abs(movedLine[0].toDouble() - .26) < .01);
        QVERIFY(std::abs(movedLine[2].toDouble() - originalLine[2].toDouble()) < .005);
        capture(window, "rule-archive", "Линия пересечения");
        click("ruleCoordinates");
        auto* x1 = find("ruleX1Input");
        QVERIFY(x1);
        x1->forceActiveFocus();
        QTest::keyClick(window, Qt::Key_A, Qt::ControlModifier);
        QTest::keyClick(window, Qt::Key_1);
        QTest::keyClick(window, Qt::Key_5);
        click("ruleApplyCoordinates");
        QCOMPARE(editor->rule().value("line").toList().first().toDouble(), 0.15);
        window->showNormal();
        window->resize(480, 535);
        auto* prefs = group.engine().singletonInstance<Preferences*>("Bacuri.Vms.Client.Settings", "Preferences");
        prefs->setTheme("dark");
        prefs->setTextScale(1.25);
        auto* apply = find("ruleApplyCoordinates");
        QVERIFY(apply);
        auto* lastCoordinate = find("ruleY2Input");
        QVERIFY(lastCoordinate);
        lastCoordinate->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(window, Qt::Key_Tab);
        const auto inWindow = [&] {
            const auto center = apply->mapToScene(apply->boundingRect().center());
            return apply->hasActiveFocus() && center.x() > 0 && center.x() < window->width() &&
                   center.y() > 0 && center.y() < window->height();
        };
        if (!QTest::qWaitFor(inWindow)) {
            const auto* scroll = find("adminScroll");
            const auto* viewport = scroll ? scroll->property("contentItem").value<QQuickItem*>() : nullptr;
            capture(window, "rule-focus-failure", "Координаты (%)");
            QFAIL(qPrintable(QStringLiteral("Focus %1, control (%2,%3), window %4x%5, viewport %6/%7/%8")
                        .arg(window->activeFocusItem() ? window->activeFocusItem()->objectName() : QString{})
                        .arg(apply->mapToScene(apply->boundingRect().center()).x())
                        .arg(apply->mapToScene(apply->boundingRect().center()).y())
                        .arg(window->width()).arg(window->height())
                        .arg(viewport ? viewport->property("contentY").toReal() : -1)
                        .arg(viewport ? viewport->height() : -1)
                        .arg(viewport ? viewport->property("contentHeight").toReal() : -1)));
        }
        capture(window, "rule-keyboard-narrow", "Координаты (%)");
        prefs->setTextScale(2);
        QTRY_VERIFY(inWindow());
        capture(window, "rule-large-text", "Координаты (%)");
        auto* scrollArea = find("adminScroll");
        QVERIFY(scrollArea);
        const auto visibleWidth = scrollArea->mapRectToScene(scrollArea->boundingRect());
        for (const auto name : {"ruleTabs-1", "ruleGeometryMode-1", "ruleSave", "ruleApplyCoordinates",
                                "ruleY2Input", "ruleSource"}) {
            auto* control = find(name);
            QVERIFY2(control, name);
            const auto bounds = control->mapRectToScene(control->boundingRect());
            const auto clip = visibleWidth.intersected(QRectF(QPointF{}, window->size()));
            if (bounds.left() < clip.left() - 1 || bounds.right() > clip.right() + 1) {
                QStringList ancestors;
                for (auto* parent = control; parent; parent = parent->parentItem())
                    ancestors << QString("%1 %2").arg(parent->metaObject()->className()).arg(parent->width());
                QFAIL(qPrintable(QString("%1 bounds [%2, %3], visible [%4, %5]: %6").arg(name)
                    .arg(bounds.left()).arg(bounds.right()).arg(clip.left()).arg(clip.right()).arg(ancestors.join(", "))));
            }
        }
        prefs->setTextScale(1);
        prefs->setTheme("light");
        window->showMaximized();
        click("ruleCoordinates");
        click("ruleTabs-1");
        QVERIFY(find("rulePeriodStart")->setProperty("text", "22:00"));
        QVERIFY(find("rulePeriodEnd")->setProperty("text", "06:00"));
        click("addRulePeriod");
        QCOMPARE(editor->rule().value("schedule").toList().size(), 1);
        QVERIFY(!find("addRulePeriod")->isEnabled());
        click("ruleSave");
        QTRY_COMPARE(editor->revision(), "1");
        notifySite("concurrent", "concurrent-ready");
        click("ruleEnabled");
        click("ruleSave");
        QTRY_VERIFY(editor->conflict());
        QVERIFY(editor->dirty() && editor->rule().value("enabled").toBool());
        QVERIFY(!find("ruleSave")->isEnabled());
        capture(window, "rule-conflict", "Загрузить опубликованную версию");
        click("ruleReload");
        click("discardChanges");
        QTRY_COMPARE(editor->revision(), "2");
        QCOMPARE(editor->rule().value("cooldown").toInt(), 11);
        QVERIFY(!editor->dirty() && !editor->conflict() && !editor->rule().value("enabled").toBool());
        click("ruleTabs-0");
        selectOption(window, find("ruleSource"), 1);
        QTRY_COMPARE(editor->rule().value("source"), "onvif");
        QVERIFY(editor->rule().value("include").toList().isEmpty());
        click("ruleEnabled");
        click("ruleSave");
        QTRY_COMPARE(editor->revision(), "3");
        notifySite("published", "alarm-verified");
        VideoRuleEditor independent;
        independent.open(site, point);
        QVERIFY(independent.busy());
        independent.open(site, {});
        QVERIFY(!independent.busy() && independent.rule().isEmpty());
        independent.open(site, point);
        QTRY_COMPARE(independent.revision(), "3");
        independent.edit({{"record", false}, {"notify", false}, {"preset", ""}});
        QVERIFY(independent.dirty() && !independent.hasAction() && !independent.canPublish());
        independent.save();
        QVERIFY(!independent.busy());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!find("ruleSource"));
        site->signOut();
        QTRY_VERIFY(!site->signedIn() && !site->signingOut());
        site->signIn(address);
        QVERIFY(QTest::qWaitFor([&] { return site->ready() && site->username() == "desk"; }, 30000));
        QVERIFY(independent.rule().isEmpty() && independent.revision().isEmpty() && !independent.dirty());
        independent.reload();
        QVERIFY(!independent.busy());
        QVERIFY(QMetaObject::invokeMethod(window, "openPoint", Q_ARG(QVariant, point), Q_ARG(QVariant, true)));
        QVERIFY(!find("cameraVideoRule"));
        QVERIFY(QMetaObject::invokeMethod(window, "openAlerts",
                                          Q_ARG(QVariant, site->point(point).value("site_id")),
                                          Q_ARG(QVariant, read("alert"))));
        QTRY_VERIFY(find("alertRuleVersion"));
        QVERIFY(find("alertRuleVersion")->property("text").toString().contains("Правило 3 · ONVIF"));
        QTRY_VERIFY(find("claimAlert") && find("claimAlert")->isEnabled());
        click("claimAlert");
        QTRY_VERIFY(find("falseRuleAlarm") && find("falseRuleAlarm")->isEnabled());
        auto* note = find("alertNote");
        QVERIFY(note && note->setProperty("text", "Operator note"));
        QVERIFY(!find("falseRuleAlarm")->isEnabled() && find("alert-record_result")->isEnabled());
        QVERIFY(note->setProperty("text", ""));
        click("falseRuleAlarm");
        QVERIFY(QTest::qWaitFor([&] {
            for (auto* controller : window->findChildren<AlertWork*>())
                if (controller->card().value("result") == "Ложная тревога")
                    return true;
            return false;
        }));
        QVERIFY(!find("falseRuleAlarm"));
        capture(window, "rule-operator", "Правило 3 · ONVIF");
        click("alertArchive");
        const auto eventTime = QDateTime::fromString(read("event-time"), Qt::ISODateWithMs);
        QVERIFY(eventTime.isValid());
        QVERIFY2(QTest::qWaitFor([&] { return archive->playbackState() == ArchivePlayer::Paused; }, 20000),
                 qPrintable(QStringLiteral("state %1: %2").arg(archive->playbackState()).arg(archive->failure())));
        QCOMPARE(archive->point(), point);
        QCOMPARE(archive->position(), eventTime);
        const auto* source = NativeFrame::source(archive);
        QVERIFY(source);
        const auto frame = NativeFrame::decode(source->sample()).image;
        QVERIFY(!frame.isNull());
        int ordinal = 0;
        for (int bit = 0; bit < 8; ++bit)
            if (frame.pixelColor((2 * bit + 1) * frame.width() / 16, frame.height() / 4).red() > 180)
                ordinal |= 1 << bit;
        QCOMPARE(ordinal, 80);
    }

    void fourCameraArchive()
    {
        checkFourCameraArchive();
    }

    void investigationCases()
    {
        const QDir shared(qEnvironmentVariable("BACURI_COMMISSION_RUNTIME"));
        const auto read = [&](const QString& name) {
            QFile source(shared.filePath(name));
            return source.open(QIODevice::ReadOnly) ? QString::fromUtf8(source.readAll()).trimmed() : QString{};
        };
        const auto put = [&](const QString& name, const QString& value) {
            QSaveFile file(shared.filePath(name));
            const auto bytes = value.toUtf8();
            return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
        };
        const QStringList points{read("point-first"), read("point-second")};
        const auto origin = QDateTime::fromString(read("origin"), Qt::ISODateWithMs);
        const auto stamp = [&](int ms) { return origin.addMSecs(ms).toString(Qt::ISODateWithMs); };
        const QString address = "https://localhost:8443";
        WindowGroup group({QUrl(address), shared.filePath("site.crt"), "tests/desktop/hand-over-url", 45}, false);
        auto* window = group.open();
        QVERIFY(window && QTest::qWaitForWindowExposed(window));
        auto* site = window->property("workspace").value<Workspace*>();
        auto* cases = window->findChild<InvestigationCases*>("investigationCases");
        auto* editor = window->findChild<QObject*>("caseEditor");
        auto* nav = window->property("navigation").value<Navigation*>();
        auto* prefs = group.engine().singletonInstance<Preferences*>("Bacuri.Vms.Client.Settings", "Preferences");
        auto* queue = site->exports();
        QVERIFY(prefs && cases && editor && nav && origin.isValid() && !points.contains(QString{}));
        const auto find = [&](const QString& name) { return item(window->contentItem(), name, true); };
        const auto click = [&](const QString& name) {
            auto* control = find(name);
            return control && control->isEnabled() && QMetaObject::invokeMethod(control, "click");
        };
        const auto field = [&](const QString& name, const QString& value) {
            auto* control = find(name);
            return control && control->setProperty("text", value);
        };
        const auto open = [&] {
            QVERIFY(QTest::qWaitFor(
                [&] { return find("investigationCasesButton") && !editor->property("visible").toBool(); }));
            QVERIFY(click("investigationCasesButton"));
            QVERIFY2(QTest::qWaitFor([&] { return !cases->busy() && !cases->recipients().isEmpty(); }),
                     qPrintable(cases->notice()));
        };
        const auto signIn = [&](const QString& who) {
            site->signIn(address);
            QVERIFY2(QTest::qWaitFor([&] { return site->ready() && site->username() == who; }, 30000),
                     qPrintable(site->failureText()));
        };
        prefs->setLanguage("ru");
        signIn("desk");
        QVERIFY(!QTest::currentTestFailed());
        window->setProperty("investigationPoints", points);
        window->setProperty("investigationTime", stamp(400));
        nav->push(Navigation::Investigation, {}, {{"id", "back"}, {"role", "control"}});
        QVERIFY(QTest::qWaitFor([&] { return find("investigationStart") && find("investigationEnd"); }));
        QVERIFY(field("investigationStart", stamp(200)) && field("investigationEnd", stamp(800)));
        QVERIFY(click("investigationSearch"));
        open();
        QVERIFY(!QTest::currentTestFailed());
        QCOMPARE(cases->materials().size(), 2);
        // Keep the full-length bookmark unbreakable and exercise supplementary Unicode in notes.
        const auto bookmark = QStringLiteral("Прибытие машины к воротам погрузочной зоны. ")
                                  .repeated(3).left(128).replace(u' ', QChar::Nbsp);
        const auto description = QStringLiteral("Проверить время въезда и сопоставить запись с соседней камерой. ").repeated(10);
        const auto notes = description + QString::fromUcs4(U"𐐀").repeated(8192 - description.size());
        const auto caseNumber = QStringLiteral("DESK-CASE");
        cases->bookmark(0, stamp(400), bookmark);
        const auto marks = cases->materials().first().toMap().value("bookmarks").toList();
        QCOMPARE(marks.size(), 1);
        QCOMPARE(marks.first().toMap().value("name"), bookmark);
        QVERIFY(cases->materialsDirty());
        QTRY_VERIFY(find("caseChoice") && find("caseChoice")->isEnabled());
        find("caseChoice")->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(find("keepEditing"));
        QVERIFY(click("keepEditing"));
        QTRY_VERIFY(!find("keepEditing"));
        QCOMPARE(cases->materials().size(), 2);
        const auto supplementaryNumber = QString::fromUcs4(U"𐐀").repeated(64);
        QVERIFY(field("caseNumber", supplementaryNumber));
        QVERIFY(find("caseNumber")->property("acceptableInput").toBool());
        QVERIFY(field("caseNumber", supplementaryNumber + "X"));
        QVERIFY(!find("caseNumber")->property("acceptableInput").toBool());
        QVERIFY(field("caseNumber", caseNumber) && field("caseNotes", notes));
        QVERIFY(field("caseProtection", "Initial protection"));
        QVERIFY(click("saveInvestigationCase"));
        const auto revision = [&] { return cases->current().value("revision").toString(); };
        QVERIFY2(QTest::qWaitFor([&] { return revision() == "1" && !cases->busy(); }),
                 qPrintable(cases->notice()));
        const auto caseId = cases->current().value("id").toString();
        QCOMPARE(cases->cases().size(), 1);
        const QVariantMap summary{{"id", caseId}, {"number", caseNumber}};
        QCOMPARE(cases->cases().first().toMap(), summary);
        QCOMPARE(cases->current().value("notes").toString(), notes);
        QVERIFY(put("case-id", caseId));
        auto* number = find("caseNumber");
        QVERIFY(number);
        number->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(window, Qt::Key_X);
        const auto editedNumber = number->property("text").toString();
        QVERIFY(editedNumber != caseNumber);
        QVERIFY(click("caseRecording-0"));
        QTRY_VERIFY(find("keepEditing"));
        {
            const auto size = window->size();
            const auto scale = prefs->textScale();
            const auto restore = qScopeGuard([&] { prefs->setTextScale(scale); window->resize(size); });
            window->resize(420, 350);
            prefs->setTextScale(2.);
            QTRY_COMPARE(window->size(), QSize(420, 350));
            for (const auto* name : {"keepEditing", "discardChanges"}) {
                auto* action = find(name);
                QVERIFY(action);
                QTRY_VERIFY(QRectF(QPointF{}, window->size()).contains(action->mapRectToScene(action->boundingRect())));
            }
            QVERIFY(window->grabWindow().save(QDir(qEnvironmentVariable("BACURI_SHELL_REPORT"))
                                                  .filePath("case-discard-compact.png")));
        }
        QVERIFY(click("keepEditing"));
        QTRY_VERIFY(!find("keepEditing"));
        QCOMPARE(number->property("text").toString(), editedNumber);
        const auto chooseNew = [&] {
            auto* choice = find("caseChoice");
            QVERIFY(choice);
            choice->forceActiveFocus(Qt::TabFocusReason);
            QTest::keyClick(window, Qt::Key_Space);
            auto* popup = choice->property("popup").value<QObject*>();
            QTRY_VERIFY(popup && popup->property("opened").toBool());
            QTest::keyClick(window, Qt::Key_Home);
            QTest::keyClick(window, Qt::Key_Return);
            QTRY_VERIFY(find("keepEditing"));
        };
        chooseNew();
        QVERIFY(click("keepEditing"));
        QCOMPARE(number->property("text").toString(), editedNumber);
        QCOMPARE(cases->current().value("id").toString(), caseId);
        chooseNew();
        QVERIFY(click("discardChanges"));
        QTRY_VERIFY(!find("keepEditing") && cases->current().isEmpty() && !cases->busy());
        auto* choice = find("caseChoice");
        QVERIFY(choice && choice->isEnabled());
        QCOMPARE(choice->property("count").toInt(), 2);
        QCOMPARE(number->property("text").toString(), QString{});
        choice->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(window, Qt::Key_Space);
        auto* popup = choice->property("popup").value<QObject*>();
        QTRY_VERIFY(popup && popup->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_End);
        QTRY_COMPARE(choice->property("highlightedIndex").toInt(), 1);
        QTest::keyClick(window, Qt::Key_Return);
        QVERIFY2(QTest::qWaitFor([&] { return cases->current().value("id") == caseId && !cases->busy(); }),
                 qPrintable(QString("%1; selection=%2, discard=%3").arg(cases->notice())
                     .arg(choice->property("currentIndex").toInt()).arg(find("keepEditing") != nullptr)));
        QCOMPARE(number->property("text").toString(), caseNumber);
        cases->inspect(0);
        QVERIFY(QTest::qWaitFor([&] {
            const auto status = cases->materialStatus();
            return status.value("hold") == "active" && status.value("archiveReady").toBool();
        }));
        QCOMPARE(cases->materialStatus().value("reason"), "Initial protection");
        QVERIFY(window->grabWindow().save(
            QDir(qEnvironmentVariable("BACURI_SHELL_REPORT")).filePath("case-editor.png")));

        QVERIFY(click("caseMaterial-0"));
        QTRY_VERIFY(find("caseBookmarkName"));
        QVERIFY(field("caseReleaseReason", "Проверка записи"));
        QVERIFY(field("caseExportDestination", shared.filePath("delivery.tar")));
        const auto initialSize = window->size();
        const auto originalScale = prefs->textScale();
        const auto originalLanguage = prefs->language();
        const QDir report(qEnvironmentVariable("BACURI_SHELL_REPORT"));
        window->showNormal();
        prefs->setLanguage("ru");
        for (const auto& [size, scale] : {std::pair{QSize{1000, 720}, 1.}, std::pair{QSize{640, 480}, 1.5},
                                         std::pair{QSize{420, 350}, 2.}}) {
            window->resize(size);
            prefs->setTextScale(scale);
            QTRY_COMPARE(window->size(), size);
            auto* scroll = find("caseScroll");
            QVERIFY(scroll);
            auto* viewport = scroll->property("contentItem").value<QQuickItem*>();
            QVERIFY(viewport);
            const auto focusInView = [&](const QString& name) {
                auto* control = find(name);
                if (!control || !control->isEnabled())
                    return false;
                control->forceActiveFocus(Qt::TabFocusReason);
                return QTest::qWaitFor([&] {
                    const auto bounds = viewport->mapRectToScene(viewport->boundingRect()).adjusted(-1,-1,1,1);
                    return control->hasActiveFocus() && bounds.contains(control->mapRectToScene(control->boundingRect()));
                }, 2000);
            };
            QVERIFY(focusInView("caseNumber"));
            auto* caption = find("caseNumberLabel");
            QVERIFY(caption);
            QTRY_VERIFY(viewport->mapRectToScene(viewport->boundingRect()).adjusted(-1, -1, 1, 1)
                            .contains(caption->mapRectToScene(caption->boundingRect())));
            QVERIFY(window->grabWindow().save(report.filePath(QString("case-%1-fields.png").arg(size.width()))));
            checkFormWidth(window, scroll);
            QVERIFY(!QTest::currentTestFailed());
            QVERIFY(focusInView("removeCaseBookmark-0-0"));
            const auto bookmark = find("caseBookmark-0-0");
            const auto remove = find("removeCaseBookmark-0-0");
            QVERIFY(bookmark && remove && bookmark->mapRectToScene(bookmark->boundingRect()).right() <=
                                          remove->mapRectToScene(remove->boundingRect()).left());
            QVERIFY(focusInView("caseBookmarkName"));
            QVERIFY(focusInView("caseReleaseReason"));
            QVERIFY(focusInView("queueCaseExport"));
            QVERIFY(window->grabWindow().save(report.filePath(QString("case-%1-export.png").arg(size.width()))));
        }
        prefs->setTextScale(originalScale);
        prefs->setLanguage(originalLanguage);
        window->resize(initialSize);
        const auto release = [&](const QString& name, bool original, const QString& expected) {
            auto* mode = find("caseReleaseMode");
            auto* audio = find("caseReleaseAudio");
            QVERIFY(mode && audio);
            QVERIFY(mode->setProperty("currentIndex", original ? 1 : 0));
            QVERIFY(audio->setProperty("checked", true));
            QVERIFY(field("caseReleaseReason", "Recorded delivery reason"));
            QVERIFY(field("caseExportDestination", shared.filePath(name)));
            QVERIFY(click("queueCaseExport"));
            QVERIFY2(QTest::qWaitFor(
                         [&] {
                             return !queue->busy() && !queue->rows().isEmpty() &&
                                    queue->rows().last().toMap().value("path") == shared.filePath(name);
                         },
                         22000),
                     qPrintable(editor->property("releaseError").toString() + " " +
                                QString::fromUtf8(
                                    QJsonDocument::fromVariant(queue->rows()).toJson(QJsonDocument::Compact))));
            const auto row = queue->rows().last().toMap();
            QVERIFY2(row.value("state") == expected, qPrintable(row.value("error").toString()));
            QCOMPARE(shared.exists(name), expected == "complete");
            auto* panel = window->findChild<QObject*>("commandPanel");
            QVERIFY(panel && QMetaObject::invokeMethod(panel, "close"));
        };
        release("case-original.tar", true, "complete");
        QVERIFY(!QTest::currentTestFailed());
        open();
        QVERIFY(!QTest::currentTestFailed());
        cases->select(caseId);
        QVERIFY(QTest::qWaitFor([&] { return revision() == "1" && !cases->busy(); }));
        const auto recipients = cases->recipients();
        const auto recipient = std::ranges::find_if(
            recipients, [&](const auto& value) { return value.toMap().value("id") == read("recipient-id"); });
        QVERIFY(recipient != recipients.end());
        QVERIFY(find("caseAssignee")->setProperty("currentIndex", int(recipient - recipients.begin())));
        QVERIFY(field("caseProtection", "Transfer protection"));
        QVERIFY(click("saveInvestigationCase"));
        QVERIFY2(QTest::qWaitFor(
                     [&] { return !cases->busy() && cases->cases().isEmpty() && cases->current().isEmpty(); }),
                 qPrintable(cases->notice()));
        site->signOut();
        QVERIFY(QTest::qWaitFor([&] { return site->state() == Workspace::Disconnected; }));
        QVERIFY(put("recipient", "yes"));
        signIn("recipient");
        QVERIFY(!QTest::currentTestFailed());
        if (nav->page() != Navigation::Investigation) {
            window->setProperty("investigationPoints", points);
            nav->push(Navigation::Investigation, {}, {{"id", "back"}, {"role", "control"}});
        }
        open();
        QVERIFY(!QTest::currentTestFailed());
        cases->select(caseId);
        QVERIFY2(QTest::qWaitFor([&] { return revision() == "2" && !cases->busy(); }),
                 qPrintable(cases->notice()));
        QCOMPARE(cases->current().value("notes").toString(), notes);
        QCOMPARE(cases->materials().first().toMap().value("bookmarks").toList().first().toMap().value("at"),
                 stamp(400));
        QVERIFY(!cases->releaseOptions().value("original").toBool());
        QVERIFY(cases->releaseOptions().value("derivative").toBool());
        QVERIFY(queue
                    ->submitCase(read("site-id"), cases->current(), "original", "Original permission audit", false,
                                 QUrl::fromLocalFile(shared.filePath("case-denied.tar")))
                    .isEmpty());
        QVERIFY(QTest::qWaitFor(
            [&] { return !queue->busy() && queue->rows().last().toMap().value("state") == "failed"; }));
        QVERIFY(!shared.exists("case-denied.tar"));
        release("case-derivative.tar", false, "complete");
        QVERIFY(!QTest::currentTestFailed());
        open();
        QVERIFY(!QTest::currentTestFailed());
        cases->select(caseId);
        QVERIFY(QTest::qWaitFor([&] { return revision() == "2" && !cases->busy(); }));
        cases->removeMaterial(0);
        QVERIFY(QTest::qWaitFor([&] { return !cases->busy() && cases->materials().size() == 1; }));
        QVERIFY(field("caseProtection", "Release overlapping material"));
        QVERIFY(click("saveInvestigationCase"));
        QVERIFY2(QTest::qWaitFor([&] { return revision() == "3" && !cases->busy(); }),
                 qPrintable(cases->notice()));
    }

    void offlineInvestigation()
    {
        const QDir files(qEnvironmentVariable("BACURI_CASE_EXPORT_FILES"));
        const QDir report(qEnvironmentVariable("BACURI_SHELL_REPORT"));
        const auto local = [&](const QString& name) { return QUrl::fromLocalFile(files.filePath(name)); };
        WindowGroup group({}, false);
        group.engine()
            .singletonInstance<Preferences*>("Bacuri.Vms.Client.Settings", "Preferences")
            ->setLanguage("ru");
        const auto key = local("trusted-key.json");
        auto* window = group.openExport(local("case-original.tar"), key);
        QVERIFY(window && QTest::qWaitForWindowExposed(window));
        auto* player = window->findChild<OfflineExport*>("offlineExportPlayer");
        QVERIFY(player);
        const auto ready = [&] {
            QVERIFY2(QTest::qWaitFor([&] { return player->frame() || !player->error().isEmpty(); }, 22000),
                     qPrintable(player->status()));
            QVERIFY2(player->frame(), qPrintable(player->error()));
        };
        ready();
        QVERIFY(!QTest::currentTestFailed());
        QCOMPARE(player->caseNumber(), "DESK-CASE");
        QCOMPARE(player->materials().size(), 2);
        QCOMPARE(player->codec(), "h265");
        QVERIFY(player->presentation().value("audio").toBool());
        player->selectMaterial(1);
        ready();
        QVERIFY(!QTest::currentTestFailed());
        QCOMPARE(player->codec(), "h264");
        const auto derivative = local("case-derivative.tar");
        window->setProperty("bundle", derivative);
        player->open(derivative, key);
        ready();
        QVERIFY(!QTest::currentTestFailed());
        QCOMPARE(player->presentation().value("maskCount").toInt(), 1);
        QVERIFY(player->presentation().value("audio").toBool());
        player->setSound(true);
        ready();
        QVERIFY(!QTest::currentTestFailed());
        player->toggle();
        QVERIFY(QTest::qWaitFor([&] { return player->position() >= player->begin() + 200; }));
        QVERIFY(player->error().isEmpty());
        QVERIFY(window->grabWindow().save(report.filePath("case-offline.png")));
        window->close();
    }

    void exportEpisode()
    {
        const QDir shared(qEnvironmentVariable("BACURI_COMMISSION_RUNTIME"));
        const auto read = [&](const QString& name) {
            QFile file(shared.filePath(name));
            return file.open(QFile::ReadOnly) ? QString::fromUtf8(file.readAll()).trimmed() : QString{};
        };
        const auto point = read("point"), alert = read("alert");
        const auto origin = QDateTime::fromString(read("origin"), Qt::ISODateWithMs);
        const auto stamp = [&](int ms) { return origin.addMSecs(ms).toString(Qt::ISODateWithMs); };
        const QString address = "https://localhost:8443";
        WindowGroup group({QUrl(address), shared.filePath("site.crt"), "tests/desktop/hand-over-url", 45}, false);
        auto* window = group.open();
        QVERIFY(window && QTest::qWaitForWindowExposed(window));
        group.engine()
            .singletonInstance<Preferences*>("Bacuri.Vms.Client.Settings", "Preferences")
            ->setLanguage("ru");
        auto* site = window->property("workspace").value<Workspace*>();
        site->signIn(address);
        QVERIFY(QTest::qWaitFor([&] { return site->ready() && site->point(point).value("can_export").toBool(); },
                                45000));
        auto* queue = site->exports();
        auto* commands = window->findChild<WindowCommands*>("commandRegistry");
        auto* panel = window->findChild<QObject*>("commandPanel");
        auto* root = window->contentItem();
        const auto click = [&](const QString& name) {
            auto* button = item(root, name, true);
            return button && button->isEnabled() && QMetaObject::invokeMethod(button, "click");
        };
        const auto last = [&] { return queue->rows().last().toMap(); };
        const auto finished = [&] { return QTest::qWaitFor([&] { return !queue->busy(); }, 15000); };
        const auto path = [&](const QString& name) { return QUrl::fromLocalFile(shared.filePath(name)); };
        const auto save = [&](const QString& name) {
            QVERIFY(QTest::qWaitFor([&] { return panel->property("mode").toString() == "export"; }));
            auto* begin = item(root, "commandStart", true);
            auto* end = item(root, "commandEnd", true);
            auto* dialog = window->findChild<QObject*>("exportFileDialog");
            QVERIFY(begin && end && dialog);
            QVERIFY(begin->setProperty("text", stamp(221)));
            QVERIFY(end->setProperty("text", stamp(3779)));
            auto* destination = item(root, "exportDestination", true);
            QVERIFY(destination && destination->setProperty("text", shared.filePath(name)));
            QVERIFY(click("chooseExportFile"));
            QVERIFY(QTest::qWaitFor([&] { return dialog->property("visible").toBool(); }));
            QCOMPARE(dialog->property("selectedFile").toUrl(), path(name));
            QVERIFY(QMetaObject::invokeMethod(dialog, name == "alert.tar" ? "accept" : "reject"));
            QVERIFY(QTest::qWaitFor([&] { return !dialog->property("visible").toBool(); }));
            QCOMPARE(destination->property("text").toString(), shared.filePath(name));
            QVERIFY(click("submitCommand"));
            QVERIFY(finished());
        };
        commands->invoke("alerts");
        auto* work = window->findChild<AlertWork*>("alertWork");
        QVERIFY(work && QTest::qWaitFor([&] { return item(root, "alert-" + alert, true); }));
        QVERIFY(click("alert-" + alert));
        QVERIFY(QTest::qWaitFor([&] { return work->card().value("alert_id") == alert && !work->busy(); }));
        QVERIFY(click("alertExport"));
        QVERIFY(QTest::qWaitFor([&] { return panel->property("mode") == "export"; }));
        QCOMPARE(panel->property("data").toMap().value("alert").toString(), alert);
        QVERIFY(!item(root, "commandStart", true)->property("text").toString().isEmpty());
        capture(window, "export-selection", "Файл назначения");
        checkCompactForm(window, "commandScroll", "export-selection-compact.png");
        save("alert.tar");
        QVERIFY(!QTest::currentTestFailed());
        QCOMPARE(last().value("state").toString(), "complete");
        QCOMPARE(last().value("actualStart").toString(), stamp(240).chopped(1) + "000Z");
        QCOMPARE(last().value("actualEnd").toString(), stamp(3779).chopped(1) + "000Z");
        capture(window, "export-completed", "Границы записи");
        QVERIFY(QMetaObject::invokeMethod(panel, "close"));
        QVERIFY(click("alert-" + alert));
        QVERIFY(QTest::qWaitFor([&] { return work->card().value("alert_id") == alert && !work->busy(); }));
        QVERIFY(click("alertArchive"));
        QVERIFY(QTest::qWaitFor([&] { return item(root, "archiveExport", true); }));
        QVERIFY(click("archiveExport"));
        QCOMPARE(panel->property("data").toMap().value("alert").toString(), QString{});
        save("archive.tar");
        QVERIFY(!QTest::currentTestFailed());
        QCOMPARE(last().value("state").toString(), "complete");

        const auto submit = [&](const QUrl& dest, int a, int b) {
            return queue->submit(point, stamp(a), stamp(b), dest, {});
        };
        const auto count = queue->rows().size();
        QVERIFY(!submit(path("long.tar"), 0, 3600001).isEmpty());
        QCOMPARE(queue->rows().size(), count);
        QVERIFY(!shared.exists("long.tar"));
        QVERIFY(submit(path("size.tar"), 8000, 9000).isEmpty());
        QVERIFY(finished());
        QCOMPARE(last().value("state").toString(), "failed");
        QCOMPARE(last().value("error").toString(), site->describeError("export_too_large"));
        QVERIFY(!shared.exists("size.tar"));
        QFile existing(shared.filePath("existing.tar"));
        QVERIFY(existing.open(QIODevice::WriteOnly));
        QCOMPARE(existing.write("existing"), 8);
        existing.close();
        QVERIFY(submit(path("existing.tar"), 0, 1000).isEmpty());
        QCOMPARE(last().value("state").toString(), "failed");
        QCOMPARE(read("existing.tar"), "existing");
        const QDir limited("/run/limited-export");
        QVERIFY(submit(QUrl::fromLocalFile(limited.filePath("full.tar")), 5000, 6000).isEmpty());
        QVERIFY(finished());
        QCOMPARE(last().value("state").toString(), "failed");
        QCOMPARE(last().value("error").toString(), QString("Недостаточно места для сохранения файла."));
        QVERIFY(limited.entryList(QDir::Files | QDir::Hidden).isEmpty());

        for (const auto& fault : {QString("cancel"), QString("collision"), QString("revoke")}) {
            bool injected = false;
            const auto name = fault + ".tar";
            auto trigger = connect(queue, &ExportJobs::changed, this, [&] {
                const auto job = last();
                if (injected || job.value("state") != "running" || job.value("received").toLongLong() <= 0 ||
                    job.value("received").toLongLong() >= job.value("total").toLongLong())
                    return;
                injected = true;
                if (fault == "cancel") {
                    queue->cancel(job.value("id").toString());
                } else if (fault == "collision") {
                    QFile rival(shared.filePath(name));
                    QVERIFY(rival.open(QFile::WriteOnly | QFile::NewOnly));
                    QCOMPARE(rival.write("existing"), 8);
                } else {
                    QFile marker(shared.filePath("revoke"));
                    QVERIFY(marker.open(QFile::WriteOnly));
                    marker.close();
                    // Apply backpressure while the site revokes the grant and the current media lease expires.
                    QElapsedTimer deadline;
                    deadline.start();
                    while (!shared.exists("revoked") && deadline.elapsed() < 5000)
                        QThread::msleep(20);
                    QVERIFY(shared.exists("revoked"));
                    QThread::msleep(1200);
                }
            });
            QVERIFY(submit(path(name), 5000, 6000).isEmpty());
            QVERIFY(finished());
            disconnect(trigger);
            QVERIFY(injected);
            const auto state = last().value("state").toString();
            if (fault == "collision") {
                QCOMPARE(state, "failed");
                QCOMPARE(read(name), "existing");
            } else {
                QVERIFY2(state == "cancelled" || (fault == "revoke" && state == "failed"),
                         qPrintable(fault + " " + state));
                QVERIFY(!shared.exists(name));
            }
            QVERIFY(shared.entryList({".bacuri-export-*"}, QDir::Files | QDir::Hidden).isEmpty());
        }
    }

    void manageMaps()
    {
        const QDir shared(qEnvironmentVariable("BACURI_COMMISSION_RUNTIME"));
        auto read = [&](const QString& name) {
            QFile file(shared.filePath(name));
            return file.open(QFile::ReadOnly) ? QString::fromUtf8(file.readAll()).trimmed() : QString{};
        };
        auto signal = [&](const QString& name) {
            QFile file(shared.filePath(name));
            return file.open(QFile::WriteOnly);
        };
        const auto point = read("point");
        const QString address = "https://localhost:8443";
        std::unique_ptr<WindowGroup> group;
        QQuickWindow* window{};
        QQuickItem* root{};
        MapScene* scene{};
        MapManagement* manager{};
        auto open = [&] {
            group = std::make_unique<WindowGroup>(
                SignInOptions{QUrl(address), shared.filePath("site.crt"), "tests/desktop/hand-over-url", 45},
                false);
            window = group->open();
            if (!window || !QTest::qWaitForWindowExposed(window))
                return false;
            root = window->contentItem();
            group->engine()
                .singletonInstance<Preferences*>("Bacuri.Vms.Client.Settings", "Preferences")
                ->setLanguage("ru");
            auto* site = window->property("workspace").value<Workspace*>();
            site->signIn(address);
            if (!QTest::qWaitFor([&] { return site->ready(); }, 45000))
                return false;
            window->findChild<WindowCommands*>("commandRegistry")->invoke("map");
            scene = window->findChild<MapScene*>("mapScene");
            return scene && QTest::qWaitFor([&] { return scene->status() == "ready"; });
        };
        auto click = [&](const QString& id) {
            auto* control = item(root, id, true);
            return control && control->isEnabled() && QMetaObject::invokeMethod(control, "click");
        };
        auto field = [&](const QString& id, const QString& text) {
            auto* control = item(root, id, true);
            return control && control->setProperty("text", text);
        };
        auto chooseFile = [&](const QString& opener, const QString& dialogName, const QString& path) {
            auto* dialog = window->findChild<QObject*>(dialogName);
            const auto file = QUrl::fromLocalFile(path);
            if (!dialog || !dialog->setProperty("selectedFile", file) || !click(opener))
                return false;
            if (!QTest::qWaitFor([&] { return dialog->property("visible").toBool(); }))
                return false;
            return dialog->setProperty("selectedFile", file) && QMetaObject::invokeMethod(dialog, "accept");
        };
        auto manage = [&] {
            if (!click("manageMaps") || !QTest::qWaitFor([&] { return item(root, "openMapCatalog", true); }))
                return false;
            manager = window->findChild<MapManagement*>("mapManagement");
            return manager != nullptr;
        };
        auto job = [&](const QString& state) {
            for (const auto& row : manager->jobs()) {
                const auto value = row.toMap();
                if (value.value("region_id") == "North" && value.value("mode") == "update" &&
                    value.value("state") == state)
                    return value;
            }
            return QVariantMap{};
        };
        auto revision = [&] {
            for (const auto& row : scene->surfaces())
                if (row.toMap().value("id") == "North")
                    return row.toMap().value("revision").toString();
            return QString{};
        };
        if (qEnvironmentVariable("BACURI_MAP_PHASE") == "upload") {
            QVERIFY(open() && manage());
            QVERIFY(chooseFile("chooseMapPackage", "packageFileDialog", shared.filePath("regions.zip")));
            QVERIFY2(QTest::qWaitFor([&] { return !manager->busy() && item(root, "package-North", true); }, 20000),
                     qPrintable(manager->notice()));
            QCOMPARE(manager->progress(), 100);
            QVERIFY(click("package-North"));
            QVERIFY2(QTest::qWaitFor([&] {
                         auto* submit = item(root, "queueRegions", true);
                         return submit && submit->isEnabled();
                     }),
                     qPrintable(item(root, "mapPackages", true)->property("selected").toStringList().join(",")));
            QVERIFY(click("queueRegions"));
            QVERIFY(QTest::qWaitFor([&] { return !revision().isEmpty(); }, 20000));
            manager->importFile(QUrl::fromLocalFile(shared.filePath("north.mbtiles")));
            QVERIFY(QTest::qWaitFor([&] { return !manager->busy() && manager->regions().size() == 1; }, 20000));
            QCOMPARE(manager->regions().first().toMap().value("id").toString(), "North");
            QVERIFY(click("packageMode-1"));
            QVERIFY(field("catalogAddress", read("catalog")) && click("openMapCatalog"));
            QVERIFY2(QTest::qWaitFor([&] { return !manager->busy() && item(root, "package-North", true); }, 20000),
                     qPrintable(manager->notice()));
            QVERIFY(click("package-North"));
            QVERIFY2(QTest::qWaitFor([&] {
                         auto* submit = item(root, "queueRegions", true);
                         return submit && submit->isEnabled();
                     }),
                     qPrintable(item(root, "mapPackages", true)->property("selected").toStringList().join(",")));
            QVERIFY(click("queueRegions"));
            QVERIFY(QTest::qWaitFor([&] { return !job("retrying").isEmpty(); }, 20000));
            manager->controlJob(job("retrying").value("id").toString());
            QVERIFY(QTest::qWaitFor([&] { return !job("paused").isEmpty(); }));
            capture(window, "map-package-queue", "Приостановлено");
            return;
        }
        QVERIFY(signal("closed-client"));
        QVERIFY(QTest::qWaitFor([&] { return !read("queue-retained").isEmpty(); }));
        const auto oldRevision = read("queue-retained");
        QVERIFY(open() && manage());
        QVERIFY(QTest::qWaitFor([&] { return !job("paused").isEmpty(); }));
        manager->controlJob(job("paused").value("id").toString());
        QVERIFY(QTest::qWaitFor([&] { return !job("failed").isEmpty(); }, 30000));
        QCOMPARE(revision(), oldRevision);
        QVERIFY(signal("repair"));
        QVERIFY(QTest::qWaitFor([&] { return !read("repaired").isEmpty(); }));
        manager->controlJob(job("failed").value("id").toString());
        QVERIFY(QTest::qWaitFor([&] { return !job("installed").isEmpty() && revision() != oldRevision; }, 30000));
        QVERIFY(click("mapTools-1"));
        QVERIFY(field("mapPlanName", "Первый этаж"));
        QVERIFY(chooseFile("chooseFloorFile", "floorFileDialog", "/workspace/web/client/stories/floor.png"));
        QVERIFY(click("addMapFloor"));
        QVERIFY2(QTest::qWaitFor(
                     [&] { return scene->current().value("plan").toBool() && scene->status() == "ready"; }, 10000),
                 qPrintable(manager->notice()));
        const auto plan = scene->current().value("id").toString();
        auto* cameraChoice = item(root, "editMapPoint", true);
        QVERIFY(cameraChoice);
        QCOMPARE(cameraChoice->property("count").toInt(), 2);
        if (cameraChoice->property("currentValue").toString() != point)
            selectOption(window, cameraChoice, 1 - cameraChoice->property("currentIndex").toInt());
        QCOMPARE(cameraChoice->property("currentValue").toString(), point);
        QVERIFY(field("mapPositionXInput", "0.30") && field("mapPositionYInput", "0.35") &&
                click("saveMapCamera"));
        QVERIFY(QTest::qWaitFor([&] { return scene->markers().size() == 1; }));
        QVERIFY(click("placementMode-1"));
        QVERIFY(field("mapBearingInput", "36") && field("mapFieldInput", "84") && click("saveMapCamera"));
        QVERIFY(QTest::qWaitFor(
            [&] { return scene->markers().first().toMap().value("view").toMap().value("bearing") == 36; }));
        manager->calibrate(
            {{"plan_id", plan}, {"point_id", point}, {"device_id", point}, {"bearing", 75}, {"hfov", 45}});
        QVERIFY(QTest::qWaitFor([&] { return manager->notice() == "camera_binding_conflict"; }));
        QCOMPARE(scene->markers().first().toMap().value("view").toMap().value("bearing").toInt(), 36);
        QVERIFY(click("saveMapCamera"));
        QVERIFY(QTest::qWaitFor([&] { return manager->notice() == "saved"; }));
        QCOMPARE(manager->landmarkBearing({0.3, 0.35}, {0.6, 0.35}, {640, 320}), 90.);
        const auto neighbor = read("neighbor");
        QVERIFY(!neighbor.isEmpty());
        selectOption(window, item(root, "neighborDirection", true), 1);
        auto* neighborTarget = item(root, "neighborTarget", true);
        selectOption(window, neighborTarget, 1);
        QVERIFY(click("saveMapNeighbor"));
        QVERIFY(QTest::qWaitFor([&] { return scene->manualNeighbor(point, "right") == neighbor; }));
        QCOMPARE(neighborTarget->property("savedTarget"), neighbor);
        capture(window, "map-manual-neighbor", "Соседняя камера");
        checkCompactForm(window, "adminScroll", "map-manual-neighbor-compact.png");
        selectOption(window, neighborTarget, 0);
        QVERIFY(click("saveMapNeighbor"));
        QVERIFY(
            QTest::qWaitFor([&] { return !manager->busy() && scene->manualNeighbor(point, "right").isEmpty(); }));
        QVERIFY(click("viewCalibrationLive"));
        auto* calibrationLive = window->findChild<LivePreview*>("calibrationLive");
        QVERIFY(calibrationLive && QTest::qWaitFor([&] { return calibrationLive->ready(); }, 25000));
        capture(window, "map-camera-sector", "Сохранить сектор");
        QVERIFY(click("mapTools-3") && click("referenceCoordinates"));
        capture(window, "map-landmarks", "Два ориентира");
        auto pick = [&](const QString& id) {
            auto* board = item(root, id, true);
            if (!board || !QTest::qWaitFor([&] { return board->property("available").toBool(); }))
                return false;
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                              board->mapToScene(board->boundingRect().center()).toPoint());
            return true;
        };
        QVERIFY(pick("referenceFloor") && pick("referenceOverlay"));
        QVERIFY(QTest::qWaitFor([&] {
            auto* button = item(root, "activeAnchor-1", true);
            return button && button->property("checked").toBool();
        }));
        QVERIFY(click("activeAnchor-0"));
        QVERIFY(field("anchorAxInput", "0.1") && field("anchorAyInput", "0.1") &&
                field("anchorAlngInput", "7.402") && field("anchorAlatInput", "43.725"));
        QVERIFY(click("activeAnchor-1"));
        QVERIFY(field("anchorBxInput", "0.9") && field("anchorByInput", "0.1") &&
                field("anchorBlngInput", "7.405") && field("anchorBlatInput", "43.725"));
        QVERIFY(click("previewPlan"));
        QVERIFY2(QTest::qWaitFor([&] { return manager->preview().contains("footprint"); }),
                 qPrintable(manager->notice()));
        auto choosePlan = [&] { selectOption(window, item(root, "source-" + point, true), 1); };
        choosePlan();
        QVERIFY(click("referenceCoordinates"));
        capture(window, "map-reference-preview", "Источник координат");
        checkCompactForm(window, "adminScroll", "map-reference-preview-compact.png");
        QVERIFY(signal("browser"));
        QVERIFY(QTest::qWaitFor([&] { return !read("browser-edit").isEmpty(); }, 45000));
        QVERIFY(QTest::qWaitFor([&] { return scene->markers().first().toMap().value("x").toDouble() != .30; }));
        QVERIFY(click("saveReference"));
        QVERIFY2(QTest::qWaitFor([&] { return manager->notice() == "georeference_changed"; }),
                 qPrintable(manager->notice()));
        QVERIFY(!item(root, "saveReference", true)->isEnabled());
        QVERIFY(click("previewPlan"));
        QVERIFY(QTest::qWaitFor([&] { return manager->preview().contains("token"); }));
        choosePlan();
        QVERIFY(click("saveReference"));
        QVERIFY(QTest::qWaitFor([&] { return scene->current().contains("definition"); }));
        QVERIFY(signal("linked"));
        QVERIFY(QTest::qWaitFor([&] { return !read("link-seen").isEmpty(); }));
        QVERIFY(click("referenceMethod-1") && field("planWidthInput", "180") && click("previewPlan"));
        QVERIFY(QTest::qWaitFor([&] { return manager->preview().contains("footprint"); }));
        choosePlan();
        QVERIFY(click("saveReference"));
        QVERIFY(
            QTest::qWaitFor([&] { return scene->current().value("definition").toMap().value("width_m") == 180; }));
        QVERIFY(click("referenceMethod-2") && click("previewPlan"));
        QVERIFY(QTest::qWaitFor([&] { return manager->preview().contains("token"); }));
        QVERIFY(click("saveReference"));
        QVERIFY(QTest::qWaitFor([&] { return !scene->current().contains("definition"); }));
        group.reset();
        QVERIFY(signal("viewer-mode"));
        QVERIFY(QTest::qWaitFor([&] { return read("viewer-plan") == plan; }));
        QVERIFY(open());
        QVERIFY(!item(root, "manageMaps", true));
        scene->select("plan/" + plan);
        QVERIFY(QTest::qWaitFor([&] {
            return scene->status() == "ready" && !scene->asset().isEmpty() && scene->markers().size() == 1;
        }));
        QVERIFY(signal("revoke"));
        QVERIFY(QTest::qWaitFor(
            [&] {
                return scene->status() == "plan_unavailable" && scene->asset().isEmpty() &&
                       scene->markers().isEmpty();
            },
            15000));
    }

    void mapEvents()
    {
        const QDir shared(qEnvironmentVariable("BACURI_COMMISSION_RUNTIME"));
        const auto read = [&](const QString& name) {
            QFile file(shared.filePath(name));
            return file.open(QFile::ReadOnly) ? QString::fromUtf8(file.readAll()).trimmed() : QString{};
        };
        const auto signal = [&](const QString& name) {
            QFile file(shared.filePath(name));
            return file.open(QFile::WriteOnly);
        };
        const auto point = read("point"), ptz = read("ptz"), event = read("event"), hall = read("hall"),
                   exit = read("exit"), unplaced = read("unplaced");
        const QString address = "https://localhost:8443";
        WindowGroup group({QUrl(address), shared.filePath("site.crt"), "tests/desktop/hand-over-url", 45}, false);
        auto* window = group.open();
        QVERIFY(window && QTest::qWaitForWindowExposed(window));
        auto* preferences =
            group.engine().singletonInstance<Preferences*>("Bacuri.Vms.Client.Settings", "Preferences");
        preferences->setLanguage("ru");
        auto* site = window->property("workspace").value<Workspace*>();
        site->signIn(address);
        QVERIFY(QTest::qWaitFor([&] { return site->ready(); }, 45000));
        auto* commands = window->findChild<WindowCommands*>("commandRegistry");
        commands->invoke("map");
        auto* scene = window->findChild<MapScene*>("mapScene");
        auto* root = window->contentItem();
        auto* nav = window->property("navigation").value<Navigation*>();
        const auto click = [&](const QString& id) {
            auto* button = item(root, id, true);
            return button && button->isEnabled() && QMetaObject::invokeMethod(button, "click");
        };
        QVERIFY(scene && QTest::qWaitFor([&] { return scene->status() == "no_region"; }));
        capture(window, "map-empty", "Регион");
        QVERIFY(signal("install"));
        QVERIFY2(
            QTest::qWaitFor([&] { return scene->status() == "ready" && scene->surfaces().size() == 2; }, 20000),
            qPrintable(scene->status()));
        QVERIFY(QTest::qWaitFor([&] { return item(root, "map-marker-" + point, true); }));
        auto* board = item(root, "mapSurface", true);
        QVERIFY(board);
        const auto containsColour = [&](const QColor& colour) {
            const auto shot = window->grabWindow();
            auto rect = board->mapRectToScene(board->boundingRect());
            const auto ratio = window->devicePixelRatio();
            const auto area =
                QRectF(rect.topLeft() * ratio, rect.size() * ratio).toRect().intersected(shot.rect());
            int found{};
            for (int y = area.top(); y < area.bottom(); y += 3)
                for (int x = area.left(); x < area.right(); x += 3) {
                    const auto pixel = shot.pixelColor(x, y);
                    if (qAbs(pixel.red() - colour.red()) < 3 && qAbs(pixel.green() - colour.green()) < 3 &&
                        qAbs(pixel.blue() - colour.blue()) < 3 && ++found > 12)
                        return true;
                }
            return false;
        };
        QVERIFY(QTest::qWaitFor([&] { return containsColour(QColor(156, 121, 81)); }, 15000));
        capture(window, "map-region", "Monaco");
        selectOption(window, item(root, "mapSurfaces", true), 1);
        QVERIFY(QTest::qWaitFor([&] {
            return scene->current().value("id") == read("plan") && containsColour(QColor(129, 175, 188));
        }));
        const auto selectCamera = [&](const QString& id) {
            const auto markers = scene->markers();
            const auto at = std::ranges::find_if(
                markers, [&](const auto& row) { return row.toMap().value("point_id") == id; });
            QVERIFY(at != markers.end());
            selectOption(window, item(root, "mapPoints", true), static_cast<int>(at - markers.begin()));
        };
        const auto center = [](QQuickItem* target) {
            return target->mapToScene(target->boundingRect().center()).toPoint();
        };
        QCOMPARE(scene->neighbors(point, true).value("right"), ptz);
        QCOMPARE(scene->neighbors(point, false).value("right"), ptz);
        QCOMPARE(scene->neighbors(ptz, true).value("down"), hall);
        QCOMPARE(scene->neighbors(hall, true).value("left"), exit);
        QVERIFY(scene->neighbors(unplaced, false).isEmpty());
        QVERIFY(scene->neighbors(unplaced, true).isEmpty());
        auto* pin = item(root, "map-marker-" + point, true);
        auto* hover = window->findChild<LivePreview*>("mapHoverPreview");
        QVERIFY(pin && hover);
        const auto mapPosition = center(pin);
        QTest::mouseMove(window, mapPosition);
        QVERIFY2(QTest::qWaitFor([&] { return hover->point() == point && hover->ready(); }, 25000),
                 qPrintable(hover->point()));
        capture(window, "map-hover-preview", "Вход", mapPosition);
        QVERIFY(signal("hover-ready"));
        QVERIFY(QTest::qWaitFor([&] { return QFile::exists(shared.filePath("hover-session")); }));
        QTest::mouseMove(window, {1, 1});
        QVERIFY(QTest::qWaitFor([&] { return hover->point().isEmpty(); }));
        QVERIFY(signal("hover-left"));
        QVERIFY(QTest::qWaitFor([&] { return QFile::exists(shared.filePath("hover-released")); }));
        QVERIFY(click("map-marker-" + point));
        QTRY_COMPARE(nav->pointId(), point);
        auto* topology = window->findChild<MapScene*>("pointTopology");
        QVERIFY(topology);
        QVERIFY2(QTest::qWaitFor([&] { return topology->neighbors(point, false).value("right") == ptz; }),
                 qPrintable(topology->status()));
        auto* edges = item(root, "pointFrameNeighbors");
        QVERIFY(edges);
        QVERIFY2(
            QTest::qWaitFor([&] { return item(edges, "frameNeighbor-right", true); }),
            qPrintable(QString("edges visible %1 size %2x%3 candidates %4")
                           .arg(edges->isVisible())
                           .arg(edges->width())
                           .arg(edges->height())
                           .arg(QString::fromUtf8(QJsonDocument::fromVariant(
                                                      edges->property("candidates").value<QJSValue>().toVariant())
                                                      .toJson(QJsonDocument::Compact)))));
        auto* rightArrow = item(edges, "frameNeighbor-right", true);
        const auto playingLive = [&](const QString& id) {
            const auto* stream = window->property("displayedStream").value<LivePreview*>();
            return stream && stream->point() == id && stream->ready() && !stream->stale();
        };
        QVERIFY(QTest::qWaitFor([&] { return playingLive(point); }, 25000));
        auto* strip = item(root, "pointNeighborStrip", true);
        auto* cameraInput = item(root, "cameraInput", true);
        QVERIFY(strip && cameraInput);
        const auto stripTarget = [&](const QString& direction) {
            const auto* button = item(strip, "nextCamera-" + direction, true);
            return button ? button->property("point").toString() : QString{};
        };
        QTRY_COMPARE(stripTarget("right"), ptz);
        cameraInput->forceActiveFocus();
        capture(window, "next-camera-live", "Соседние камеры");
        QVERIFY(signal("override"));
        QVERIFY(QTest::qWaitFor([&] { return read("override-ready") == "ok" && stripTarget("right") == exit; }, 12000));
        QVERIFY(stripTarget("down").isEmpty());
        QVERIFY(stripTarget("up").isEmpty());
        QVERIFY(topology->manualNeighbor(point, "up").isEmpty());
        QCOMPARE(nav->pointId(), point);
        QVERIFY(cameraInput->hasActiveFocus());
        QVERIFY(signal("clear-override"));
        QVERIFY(QTest::qWaitFor([&] { return read("override-cleared") == "ok" && stripTarget("right") == ptz; }, 12000));
        QVERIFY(signal("revoke-strip-camera"));
        QVERIFY(QTest::qWaitFor([&] {
            return read("strip-camera-revoked") == "ok" && site->point(ptz).isEmpty() &&
                   stripTarget("right") != ptz;
        }, 20000));
        QCOMPARE(nav->pointId(), point);
        QVERIFY(cameraInput->hasActiveFocus());
        QVERIFY(signal("restore-strip-camera"));
        QVERIFY(QTest::qWaitFor([&] { return stripTarget("right") == ptz; }, 20000));
        QCOMPARE(nav->pointId(), point);
        QVERIFY(cameraInput->hasActiveFocus());

        const auto rightEdge = center(rightArrow);
        QTest::mouseMove(window, rightEdge);
        QVERIFY(QTest::qWaitFor([&] { return rightArrow->opacity() == 1; }));
        capture(window, "frame-neighbor-live", "Камера двора", rightEdge);
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, rightEdge);
        QTRY_COMPARE(nav->pointId(), ptz);
        QVERIFY(QTest::qWaitFor([&] { return playingLive(ptz); }, 25000));
        QJsonArray transitions;
        for (const auto& target : {point, ptz, point}) {
            const QString direction = target == point ? "left" : "right";
            QTRY_COMPARE(stripTarget(direction), target);
            auto* button = item(strip, "nextCamera-" + direction, true);
            button->forceActiveFocus(Qt::TabFocusReason);
            QElapsedTimer elapsed;
            elapsed.start();
            if (target == ptz)
                QTest::keyClick(window, Qt::Key_Space);
            else
                QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, center(button));
            QTRY_COMPARE(nav->pointId(), target);
            QVERIFY(QTest::qWaitFor([&] { return playingLive(target); }, 25000));
            transitions.append(elapsed.elapsed());
            QVERIFY(cameraInput->hasActiveFocus());
        }
        QVERIFY(QMetaObject::invokeMethod(window, "openPoint", Q_ARG(QVariant, unplaced), Q_ARG(QVariant, true)));
        QTRY_COMPARE(nav->pointId(), unplaced);
        QTRY_VERIFY(!strip->isVisible());
        commands->invoke("back");
        QTRY_COMPARE(nav->page(), Navigation::Map);
        selectCamera(ptz);
        QVERIFY(item(root, "mapOrientation", true)->property("text").toString().contains("Устаревшее измерение"));
        capture(window, "map-stale", "Устаревшее измерение");
        QVERIFY(click("mapClosePanel"));
        QVERIFY(!item(root, "mapPointPanel", true));
        QVERIFY(item(root, "mapPoints", true)->hasActiveFocus());
        selectCamera(point);
        QVERIFY(click("mapZoomIn"));
        const double level = board->property("level").toDouble();
        auto* floor = item(root, "floorViewport", true);
        QVERIFY(floor && floor->setProperty("contentX", 0));
        board->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(window, Qt::Key_Right);
        QVERIFY(floor->property("contentX").toDouble() > 0);
        QTest::keyClick(window, Qt::Key_Minus);
        QVERIFY(board->property("level").toDouble() < level);
        QTest::keyClick(window, Qt::Key_Plus);
        QCOMPARE(board->property("level").toDouble(), level);
        QVERIFY(floor->setProperty("contentX", 60));
        const auto scrollX = floor->property("contentX").toDouble();
        QVERIFY(scrollX > 0);
        QVERIFY(QTest::qWaitFor([&] { return item(root, "map-event-" + event, true); }));
        QVERIFY(click("map-event-" + event));
        auto* preview = window->findChild<ArchivePlayer*>("mapArchivePlayer");
        QVERIFY(preview &&
                QTest::qWaitFor([&] { return preview->playbackState() == ArchivePlayer::Paused; }, 20000));
        const auto* source = NativeFrame::source(preview);
        QVERIFY(source);
        const auto frame = NativeFrame::decode(source->sample()).image;
        QVERIFY(!frame.isNull());
        int ordinal{};
        for (int bit = 0; bit < 5; ++bit)
            if (frame.pixelColor((2 * bit + 1) * frame.width() / 10, frame.height() / 4).red() > 180)
                ordinal |= 1 << bit;
        QCOMPARE(ordinal, 16);
        QVERIFY(signal("incoming"));
        auto* panel = item(root, "mapPointPanel", true);
        QVERIFY(
            panel &&
            QTest::qWaitFor([&] { return !read("new").isEmpty() && item(root, "map-event-" + read("new"), true); },
                            10000));
        QCOMPARE(panel->property("eventId").toString(), event);
        QCOMPARE(preview->playbackState(), ArchivePlayer::Paused);
        capture(window, "map-plan-event", "Первый этаж");
        QVERIFY(click("mapMonitor"));
        QVERIFY(
            QTest::qWaitFor([&] { return nav->page() == Navigation::Point && item(root, "alertArchive", true); }));
        auto* monitorArchive = window->findChild<ArchivePlayer*>("archivePlayer");
        QVERIFY(monitorArchive &&
                QTest::qWaitFor([&] { return monitorArchive->playbackState() == ArchivePlayer::Paused; }, 20000));
        capture(window, "map-monitor", "Тревога");
        QTest::keyClick(window, Qt::Key_Escape);
        QVERIFY(QTest::qWaitFor([&] { return !item(root, "closeAdminDrawer", true); }));
        QVERIFY(cameraInput->isVisible());
        cameraInput->forceActiveFocus();
        const auto utc = monitorArchive->position();
        QVERIFY(utc.isValid());
        for (const auto& [key, target, direction] :
             std::array{std::tuple{Qt::Key_Right, ptz, "right"}, std::tuple{Qt::Key_Down, hall, "down"},
                        std::tuple{Qt::Key_Left, exit, "left"}}) {
            QVERIFY2(QTest::qWaitFor([&] { return item(edges, "frameNeighbor-" + QString(direction), true); }),
                     direction);
            QVERIFY(cameraInput->hasActiveFocus());
            if (target == hall) {
                auto* button = item(strip, "nextCamera-" + QString(direction), true);
                QVERIFY(button && button->property("point") == target);
                QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, center(button));
            } else
                QTest::keyClick(window, key, Qt::ControlModifier);
            QTRY_COMPARE(nav->pointId(), target);
            QVERIFY2(QTest::qWaitFor(
                         [&] {
                             return monitorArchive->point() == target &&
                                    monitorArchive->playbackState() == ArchivePlayer::Paused &&
                                    monitorArchive->hasPicture();
                         },
                         20000),
                     qPrintable(monitorArchive->failure()));
            QCOMPARE(monitorArchive->position(), utc);
        }
        capture(window, "frame-neighbor-archive", "Выход");
        commands->invoke("back");
        QVERIFY(QTest::qWaitFor([&] {
            auto* target = item(root, "mapMonitor", true);
            return target && target->hasActiveFocus();
        }));
        QCOMPARE(scene->current().value("id").toString(), read("plan"));
        QCOMPARE(board->property("level").toDouble(), level);
        QCOMPARE(floor->property("contentX").toDouble(), scrollX);
        QCOMPARE(panel->property("point").toString(), point);
        QCOMPARE(panel->property("eventId").toString(), event);
        QVERIFY(QTest::qWaitFor([&] { return preview->playbackState() == ArchivePlayer::Paused; }, 20000));
        capture(window, "map-return", "Первый этаж");
        QVERIFY(commands->temporaryLayout({"point/" + point, "point/" + exit}, 1));
        QTRY_COMPARE(nav->page(), Navigation::Layout);
        auto* wallFirst = qobject_cast<WallPreview*>(item(root, "layoutVideo-0", true));
        auto* wallSecond = qobject_cast<WallPreview*>(item(root, "layoutVideo-1", true));
        auto* wallCaption = item(root, "wallCell-0", true);
        QVERIFY(wallFirst && wallSecond && wallCaption);
        QVERIFY(QTest::qWaitFor([&] {
            return item(wallFirst->parentItem(), "frameNeighbor-right", true) &&
                   wallFirst->property("camera") == point && wallSecond->property("camera") == exit;
        }));
        wallCaption->forceActiveFocus();
        QTest::keyClick(window, Qt::Key_Right, Qt::ControlModifier);
        QTRY_COMPARE(wallFirst->property("camera"), ptz);
        QCOMPARE(wallSecond->property("camera"), exit);
        QVERIFY(!item(root, "wallNeighborStrip", true));
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, center(wallCaption));
        QTRY_VERIFY(item(root, "wallNeighborStrip", true));
        auto* wallStrip = item(root, "wallNeighborStrip", true);
        auto* previous = item(wallStrip, "nextCamera-left", true);
        QVERIFY(previous && previous->property("point") == point);
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, center(previous));
        QTRY_COMPARE(wallFirst->property("camera"), point);
        QCOMPARE(wallSecond->property("camera"), exit);
        QVERIFY(wallCaption->hasActiveFocus());
        QVERIFY(QTest::qWaitFor([&] {
            return wallFirst->property("ready").toBool() && !wallFirst->property("stale").toBool() &&
                   wallSecond->property("ready").toBool() && !wallSecond->property("stale").toBool();
        }, 25000));
        capture(window, "next-camera-wall", "Соседние камеры");
        const auto selectWallNeighbor = [&](const QString& direction, const QString& destination) {
            auto* button = item(wallStrip, "nextCamera-" + direction, true);
            QVERIFY(button && button->property("point") == destination);
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, center(button));
        };
        struct WallTransition {
            qint64 firstMs{-1}, mainMs{-1};
            QString firstProfile;
            bool hadEmptyFrame{};
        };
        const auto measureExit = [&](WallTransition& transition) {
            QElapsedTimer elapsed;
            QObject observer;
            connect(wallFirst, &WallPreview::changed, &observer, [&] {
                if (wallFirst->property("camera") != exit)
                    return;
                const auto report = wallFirst->videoReport();
                if (!wallFirst->ready() || wallFirst->stale() || report.value("point_id") != exit) {
                    transition.hadEmptyFrame = true;
                    return;
                }
                const auto profile = report.value("video").toMap().value("profile").toString();
                if (transition.firstMs < 0) {
                    transition.firstMs = elapsed.elapsed();
                    transition.firstProfile = profile;
                }
                if (transition.mainMs < 0 && profile == "main")
                    transition.mainMs = elapsed.elapsed();
            });
            elapsed.start();
            selectWallNeighbor("down", exit);
            QVERIFY(QTest::qWaitFor([&] { return transition.mainMs >= 0; }, 25000));
            QVERIFY(wallCaption->hasActiveFocus());
        };
        auto* secondCaption = item(root, "wallCell-1", true);
        QVERIFY(secondCaption);
        secondCaption->forceActiveFocus();
        QTest::keyClick(window, Qt::Key_Right, Qt::ControlModifier);
        QTRY_COMPARE(wallSecond->videoReport().value("point_id"), hall);
        QVERIFY(signal("wall-cold-switch"));
        QVERIFY(QTest::qWaitFor([&] { return read("wall-session-cold") == "ok"; }, 10000));
        WallTransition cold;
        measureExit(cold);
        QCOMPARE(cold.firstProfile, "main");
        selectWallNeighbor("up", point);
        QTRY_COMPARE(wallFirst->videoReport().value("point_id"), point);
        secondCaption->forceActiveFocus();
        QTest::keyClick(window, Qt::Key_Left, Qt::ControlModifier);
        QTRY_COMPARE(wallSecond->videoReport().value("point_id"), exit);
        QVERIFY(signal("wall-before-switch"));
        QVERIFY(QTest::qWaitFor([&] { return read("wall-session-saved") == "ok"; }, 10000));
        WallTransition warm;
        measureExit(warm);
        QCOMPARE(warm.firstProfile, "secondary");
        QVERIFY(!warm.hadEmptyFrame);
        QCOMPARE(wallSecond->videoReport().value("point_id"), exit);
        QCOMPARE(wallSecond->videoReport().value("requested_profile"), "secondary");
        QVERIFY(signal("wall-after-switch"));
        QVERIFY(QTest::qWaitFor([&] { return read("wall-session-shared") == "ok"; }, 10000));
        capture(window, "next-camera-wall-shared", "Выход");
        selectWallNeighbor("up", point);
        QTRY_COMPARE(wallFirst->property("camera"), point);
        selectWallNeighbor("right", ptz);
        QTRY_COMPARE(wallFirst->property("camera"), ptz);
        QVERIFY(QTest::qWaitFor(
            [&] {
                return wallFirst->ready() && !wallFirst->stale() &&
                       wallFirst->videoReport().value("point_id") == ptz;
            },
            25000));
        QVERIFY(signal("wall-left-shared"));
        QVERIFY(QTest::qWaitFor([&] { return read("wall-session-released") == "ok"; }, 10000));
        QFile metrics(QDir(qEnvironmentVariable("BACURI_SHELL_REPORT")).filePath("next-camera.json"));
        QVERIFY(metrics.open(QIODevice::WriteOnly));
        const auto bytes = QJsonDocument(QJsonObject{{"selectionToLiveReadyMs", transitions},
                                                     {"wallSharedFrameMs", warm.firstMs},
                                                     {"wallMainFrameMs", warm.mainMs},
                                                     {"wallColdFrameMs", cold.firstMs}})
                               .toJson();
        QCOMPARE(metrics.write(bytes), bytes.size());
        metrics.close();
        QCOMPARE(commands->layout().value("data").toMap().value("points").toList(), (QVariantList{point, exit}));
        QVERIFY(QMetaObject::invokeMethod(window, "openInvestigation"));
        QTRY_COMPARE(nav->page(), Navigation::Investigation);
        auto* start = item(root, "investigationStart", true);
        auto* end = item(root, "investigationEnd", true);
        QVERIFY(start && end);
        start->setProperty("text", utc.addMSecs(-640).toUTC().toString(Qt::ISODateWithMs));
        end->setProperty("text", utc.addMSecs(1000).toUTC().toString(Qt::ISODateWithMs));
        QVERIFY(click("investigationSearch"));
        auto* firstCell = item(root, "investigationCell-" + ptz, true);
        auto* secondCell = item(root, "investigationCell-" + exit, true);
        auto* clock = window->findChild<InvestigationClock*>();
        QVERIFY(firstCell && secondCell && clock);
        auto* comparison = firstCell->findChild<ArchivePlayer*>();
        auto* unchanged = secondCell->findChild<ArchivePlayer*>();
        QVERIFY(comparison && unchanged);
        clock->seek(utc.toMSecsSinceEpoch());
        QVERIFY(QTest::qWaitFor(
            [&] {
                return comparison->hasPicture() && unchanged->hasPicture() && comparison->position() == utc &&
                       unchanged->position() == utc;
            },
            15000));
        auto* down = item(firstCell, "frameNeighbor-down", true);
        QVERIFY(down && QMetaObject::invokeMethod(down, "click"));
        QTRY_COMPARE(item(root, "investigationCell-" + hall, true), firstCell);
        QCOMPARE(item(root, "investigationCell-" + exit, true), secondCell);
        QVERIFY(QTest::qWaitFor(
            [&] {
                return comparison->point() == hall && comparison->position() == utc && comparison->hasPicture();
            },
            15000));
        QCOMPARE(unchanged->position(), utc);
        QCOMPARE(clock->position(), utc.toMSecsSinceEpoch());
        capture(window, "frame-neighbor-synchronized", "Коридор");
        commands->invoke("back");
        QTRY_COMPARE(nav->page(), Navigation::Layout);
        auto* restored = item(root, "layoutVideo-0", true);
        QVERIFY(restored);
        QTRY_COMPARE(restored->property("camera"), ptz);
        commands->invoke("back");
        QTRY_COMPARE(nav->page(), Navigation::Map);
        QVERIFY(click("mapLive"));
        auto* live = window->findChild<LivePreview*>("mapLivePlayer");
        QVERIFY2(live && QTest::qWaitFor([&] { return live->ready(); }, 25000),
                 qPrintable(site->point(point).value("connection").toString()));
        capture(window, "map-live", "Вход");
        QVERIFY(signal("hold"));
        QVERIFY(QTest::qWaitFor(
            [&] { return !read("pending").isEmpty() && item(root, "map-event-" + read("pending"), true); },
            30000));
        QVERIFY(click("map-event-" + read("pending")));
        QVERIFY(QTest::qWaitFor([&] { return panel->property("archiveState") == "pending_catalog"; }));
        capture(window, "map-pending", "каталога");
        QVERIFY(signal("release"));
        QVERIFY(QTest::qWaitFor([&] { return preview->playbackState() == ArchivePlayer::Paused; }, 25000));
        QVERIFY(signal("remove"));
        QVERIFY(QTest::qWaitFor(
            [&] {
                return scene->status() == "plan_unavailable" && scene->markers().isEmpty() &&
                       scene->asset().isEmpty();
            },
            10000));
        QVERIFY(!item(root, "mapPointPanel", true));
        capture(window, "map-unavailable", "План этажа недоступен");
    }

    void alertTaskMode()
    {
        const QDir shared(qEnvironmentVariable("BACURI_COMMISSION_RUNTIME"));
        auto read = [&](const QString& name) {
            QFile file(shared.filePath(name));
            return file.open(QFile::ReadOnly) ? QString::fromUtf8(file.readAll()).trimmed() : QString{};
        };
        auto mark = [&](const QString& name) {
            QFile file(shared.filePath(name));
            return file.open(QFile::WriteOnly);
        };
        WindowGroup group(
            {QUrl("https://localhost:8443"), shared.filePath("site.crt"), "tests/desktop/hand-over-url", 45},
            false);
        auto* window = group.open();
        QVERIFY(window && QTest::qWaitForWindowExposed(window));
        auto* prefs = group.engine().singletonInstance<Preferences*>("Bacuri.Vms.Client.Settings", "Preferences");
        prefs->setLanguage("ru");
        auto* site = window->property("workspace").value<Workspace*>();
        site->signIn("https://localhost:8443");
        QVERIFY(QTest::qWaitFor([&] { return site->ready() && !site->monitorLayouts().isEmpty(); }, 30000));
        const auto scope = site->alertSites().first(), layout = "layout/" + scope + "/" + read("layout");
        auto wall = [&](QQuickWindow* w) {
            return QMetaObject::invokeMethod(w, "presentWall", Q_ARG(QVariant, layout));
        };
        auto* other = group.open();
        QVERIFY(other && QTest::qWaitForWindowExposed(other) && wall(other) && wall(window));
        auto* second = qobject_cast<WallPreview*>(item(other->contentItem(), "layoutVideo-0", true));
        QVERIFY(second && QTest::qWaitFor([&] { return second->property("ready").toBool(); }, 30000));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        auto* task = window->findChild<QObject*>("alertTask");
        auto* handling = window->findChild<AlertWork*>("taskWork");
        auto* nav = window->property("navigation").value<Navigation*>();
        QVERIFY(task && handling && nav);
        auto find = [&](const QString& name) {
            auto* content = task->property("visible").toBool() ? task->property("contentItem").value<QQuickItem*>()
                                                               : window->contentItem();
            return content ? item(content, name, true) : nullptr;
        };
        auto click = [&](const QString& name) {
            auto* button = find(name);
            return button && button->isEnabled() && QMetaObject::invokeMethod(button, "click");
        };
        auto enter = [&](const QString& id) {
            auto* focus = find("wallCell-0");
            if (!focus)
                return false;
            focus->forceActiveFocus(Qt::TabFocusReason);
            window->findChild<WindowCommands*>("commandRegistry")->choose("alert/" + scope + "/" + id);
            return QTest::qWaitFor([&] {
                       auto* b = find("claimAlert");
                       return b && b->isEnabled();
                   }) &&
                   click("claimAlert");
        };
        auto note = [&](const QString& text) {
            auto* field = find("alertNote");
            if (!field)
                return false;
            field->forceActiveFocus(Qt::TabFocusReason);
            return field->setProperty("text", text);
        };
        auto returned = [&] {
            return !task->property("visible").toBool() && nav->page() == Navigation::Layout &&
                   nav->currentId() == layout && find("wallCell-0") &&
                   window->activeFocusItem() == find("wallCell-0");
        };
        auto archiveAtEvent = [&](ArchivePlayer* player) {
            return player &&
                   QTest::qWaitFor(
                       [&] {
                           return player->hasPicture() &&
                                  player->position() == QDateTime::fromString(read("at"), Qt::ISODateWithMs);
                       },
                       20000);
        };
        site->watchAlerts(scope);
        QVERIFY(QTest::qWaitFor([&] { return site->alertFeedState(scope) == "online"; }));
        for (const auto& name : {QString("baseline"), QString("task")}) {
            const bool enabled = name == "task";
            if (enabled) {
                QVERIFY(QMetaObject::invokeMethod(window, "settings"));
                QVERIFY(click("alertTaskSetting"));
                QVERIFY(QMetaObject::invokeMethod(window, "back"));
            }
            QCOMPARE(prefs->taskMode(), enabled);
            QElapsedTimer elapsed;
            elapsed.start();
            QVERIFY(enter(read(name)));
            if (!enabled) {
                QVERIFY(QTest::qWaitFor([&] { return find("alertNote") && click("alertArchive"); }));
                QVERIFY(archiveAtEvent(window->findChild<ArchivePlayer*>("archivePlayer")));
                QVERIFY(QMetaObject::invokeMethod(window, "back"));
                auto* drawer = window->findChild<QObject*>("alertDrawer");
                QVERIFY(drawer && QTest::qWaitFor([&] { return drawer->property("opened").toBool(); }));
            } else {
                QVERIFY(QTest::qWaitFor([&] { return task->property("opened").toBool(); }));
                QVERIFY(archiveAtEvent(window->findChild<ArchivePlayer*>("taskPlayer")));
                auto* preview = find("taskNeighbor-" + read("neighbor"));
                QVERIFY(preview && QTest::qWaitFor([&] { return preview->property("ready").toBool(); }, 15000));
                QCOMPARE(handling->card().value("procedure").toString(),
                         QStringLiteral("Проверить вход по записи"));
            }
            QVERIFY(QTest::qWaitFor([&] { return note("Verified recording"); }));
            auto* input = window->activeFocusItem();
            QVERIFY(mark("incoming-" + name));
            QVERIFY(QTest::qWaitFor(
                [&] {
                    const auto id = read("critical-" + name);
                    return !id.isEmpty() && !site->alertFeed(scope).isEmpty() &&
                           site->alertFeed(scope).first().toMap().value("id") == id;
                },
                15000));
            QCOMPARE(window->activeFocusItem(), input);
            QCOMPARE(input->property("text").toString(), QString("Verified recording"));
            if (enabled) {
                QCOMPARE(task->property("current").toString(), read(name));
                QVERIFY(QTest::qWaitFor([&] {
                    return find("taskQueue")->property("text").toString() == QStringLiteral("В очереди · 3");
                }));
                QVERIFY(click("stayOnTask"));
                QVERIFY(!find("switchTask"));
            }
            QVERIFY(QTest::qWaitFor([&] { return click("alert-record_result"); }));
            QVERIFY(
                QTest::qWaitFor([&] { return find("alert-close") && note("Complete") && click("alert-close"); }));
            if (!enabled) {
                auto* ordinary = window->findChild<AlertWork*>("alertWork");
                QVERIFY(QTest::qWaitFor([&] { return ordinary->card().value("state") == "closed"; }));
                QTest::keyClick(window, Qt::Key_Escape);
                QVERIFY(QTest::qWaitFor([&] { return ordinary->alert().isEmpty(); }));
                QVERIFY(QMetaObject::invokeMethod(window, "back"));
            }
            QVERIFY(QTest::qWaitFor(returned));
            qInfo() << "alert-handling" << name << elapsed.elapsed() << "ms";
        }
        QVERIFY(enter(read("handoff")));
        QVERIFY(QTest::qWaitFor([&] { return task->property("opened").toBool() && note("Draft"); }));
        const auto otherFrames = second->videoReport().value("frames").toLongLong();
        QVERIFY(mark("incoming-switch"));
        QVERIFY(QTest::qWaitFor([&] { return find("switchTask") && !handling->busy(); }, 15000));
        QCOMPARE(find("alertNote")->property("text").toString(), QString("Draft"));
        QVERIFY(QTest::qWaitFor([&] { return second->videoReport().value("frames").toLongLong() > otherFrames; }));
        capture(window, "task-critical", "Критическая тревога");
        checkCompactForm(window, "alertTaskScroll", "task-critical-compact.png");
        QVERIFY(click("switchTask"));
        QVERIFY(QTest::qWaitFor([&] {
            return handling->alert() == read("critical-switch") &&
                   handling->card().value("priority") == "critical";
        }));
        QVERIFY(find("alertNote")->property("text").toString().isEmpty());
        auto* choice = find("alertRecipient");
        QVERIFY(choice);
        auto rows = handling->card().value("recipients").toList();
        int peer = 0;
        while (peer < rows.size() && rows[peer].toMap().value("name") != "peer")
            ++peer;
        QVERIFY(peer < rows.size());
        selectOption(window, choice, peer + 1);
        QVERIFY(note("Hand over") && click("alert-transfer"));
        QVERIFY(QTest::qWaitFor(returned));
        QVERIFY(enter(read("postpone")));
        QVERIFY(QTest::qWaitFor(
            [&] { return task->property("opened").toBool() && note("Review later") && click("alert-defer"); }));
        QVERIFY(QTest::qWaitFor(returned));
        QVERIFY(second == item(other->contentItem(), "layoutVideo-0", true) &&
                second->property("ready").toBool() && !second->property("stale").toBool());
        QVERIFY(!other->findChild<QObject*>("alertTask")->property("visible").toBool());
        QVERIFY(enter(read("leave")));
        QVERIFY(QTest::qWaitFor([&] { return task->property("opened").toBool() && click("leaveTask"); }));
        QVERIFY(QTest::qWaitFor(returned));
        QVERIFY(!prefs->taskMode());
        QVERIFY(mark("completed"));
    }

    void missedEvents()
    {
        const QDir shared(qEnvironmentVariable("BACURI_COMMISSION_RUNTIME"));
        auto read = [&](const QString& name) {
            QFile f(shared.filePath(name));
            return f.open(QFile::ReadOnly) ? QString::fromUtf8(f.readAll()).trimmed() : QString{};
        };
        auto write = [&](const QString& name, const QByteArray& value) {
            QSaveFile f(shared.filePath(name));
            return f.open(QFile::WriteOnly) && f.write(value) == value.size() && f.commit();
        };
        WindowGroup group(
            {QUrl("https://localhost:8443"), shared.filePath("site.crt"), "tests/desktop/hand-over-url", 45},
            false);
        auto* window = group.open();
        QVERIFY(window && QTest::qWaitForWindowExposed(window));
        group.engine()
            .singletonInstance<Preferences*>("Bacuri.Vms.Client.Settings", "Preferences")
            ->setLanguage("ru");
        auto* site = window->property("workspace").value<Workspace*>();
        site->signIn("https://localhost:8443");
        QVERIFY(QTest::qWaitFor([&] { return site->ready() && !site->monitorLayouts().isEmpty(); }, 30000));
        const auto scope = site->alertSites().first(), point = read("point"), id = read("layout");
        auto* summary = window->findChild<MissedSummary*>("missedSummary");
        auto* panel = window->findChild<QObject*>("missedPanel");
        QVERIFY(summary && panel);
        const auto profile = site->profile(point);
        const auto layout = QString::fromLatin1(
            QCryptographicHash::hash((scope + "/" + id).toUtf8(), QCryptographicHash::Sha256).toHex());
        const auto hourStart = QDateTime::currentMSecsSinceEpoch() - 3600000;
        QCOMPARE(site->viewing()->begin(profile, layout, hourStart), hourStart);
        QVERIFY(QMetaObject::invokeMethod(window, "presentWall", Q_ARG(QVariant, "layout/" + scope + "/" + id)));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        auto find = [&](const QString& id) { return item(window->contentItem(), id, true); };
        auto click = [&](const QString& id) {
            auto* button = find(id);
            return button && QMetaObject::invokeMethod(button, "click");
        };
        QVERIFY(QTest::qWaitFor([&] { return summary->available(); }));
        const auto started = QDateTime::currentMSecsSinceEpoch();
        QVERIFY(click("wallMissedEvents"));
        QVERIFY2(QTest::qWaitFor([&] { return !summary->busy() && summary->rows().size() == 16; }, 25000),
                 qPrintable(summary->property("error").toString() + QString::number(summary->rows().size())));
        const auto loadMs = QDateTime::currentMSecsSinceEpoch() - started;
        QVERIFY(QTest::qWaitFor([&] { return panel->property("opened").toBool(); }));
        auto* farTile = find("layoutVideo-15");
        QVERIFY(farTile && QTest::qWaitFor([&] { return farTile->property("ready").toBool(); }, 30000));
        QVERIFY(QTest::qWaitFor(
            [&] { return site->viewing()->seen(profile, point, QDateTime::currentMSecsSinceEpoch() - 500); },
            10000));
        QTest::qWait(900);
        QVERIFY(!site->viewing()->seen(profile, read("other"), QDateTime::currentMSecsSinceEpoch() - 500));
        capture(window, "missed-hour", "Событие камеры");
        const auto alertRow = summary->rows().first().toMap();
        QCOMPARE(alertRow.value("id").toString(), read("reference"));
        QVERIFY(!alertRow.value("alert").toString().isEmpty());
        QVERIFY(click("missedEvent-" + read("reference")));
        auto* archive = window->findChild<ArchivePlayer*>("archivePlayer");
        const auto at = QDateTime::fromString(read("at"), Qt::ISODateWithMs);
        QVERIFY2(
            QTest::qWaitFor(
                [&] { return archive->playbackState() == ArchivePlayer::Paused && archive->position() == at; },
                30000),
            qPrintable(archive->position().toString(Qt::ISODateWithMs)));
        QVERIFY(QMetaObject::invokeMethod(window, "back"));
        QVERIFY(QTest::qWaitFor([&] { return panel->property("opened").toBool(); }, 10000));
        QVERIFY(click("acknowledgeMissed"));
        QVERIFY(QTest::qWaitFor([&] { return !panel->property("visible").toBool(); }));
        auto* tile = find("layoutVideo-0");
        QVERIFY(tile &&
                QTest::qWaitFor(
                    [&] { return tile->property("ready").toBool() && !tile->property("stale").toBool(); }, 35000));
        const auto now = [] { return QDateTime::currentMSecsSinceEpoch(); };
        QVERIFY2(QTest::qWaitFor([&] { return site->viewing()->seen(profile, point, now() - 500); }, 10000),
                 "Live wall tile was not counted as seen");
        const auto seen = now() - 500;
        // Cover just the camera tile with another native window.
        QQuickWindow cover;
        const auto bounds = tile->mapRectToScene(tile->boundingRect()).toAlignedRect();
        cover.setFlags(Qt::Tool | Qt::FramelessWindowHint);
        cover.setTransientParent(window);
        cover.setGeometry(QRect(window->mapToGlobal(bounds.topLeft()), bounds.size()));
        cover.show();
        cover.requestActivate();
        QVERIFY(QTest::qWaitForWindowExposed(&cover));
        QTest::qWait(800);
        const auto covered = now();
        QTest::qWait(450);
        QVERIFY(!site->viewing()->seen(profile, point, covered));
        cover.hide();
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        window->showMinimized();
        QTest::qWait(700);
        const auto minimized = now();
        QTest::qWait(450);
        window->showNormal();
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QVERIFY(click("wallBreak"));
        QVERIFY(site->viewing()->paused());
        const auto paused = now();
        QTest::qWait(450);
        QVERIFY(click("wallBreak"));
        QVERIFY(QMetaObject::invokeMethod(window, "openAlerts", Q_ARG(QVariant, scope),
                                          Q_ARG(QVariant, alertRow.value("alert"))));
        QVERIFY(QTest::qWaitFor([&] { return find("alertArchive"); }));
        QTest::qWait(450);
        const auto handling = now();
        QTest::qWait(450);
        QVERIFY(write("stamps", QJsonDocument(QJsonArray{seen, covered, minimized, paused, handling}).toJson()));
        QVERIFY(QTest::qWaitFor([&] { return !read("event-ids").isEmpty(); }));
        const auto ids = QJsonDocument::fromJson(read("event-ids").toUtf8()).array();
        QTest::keyClick(window, Qt::Key_Escape);
        QVERIFY(QTest::qWaitFor([&] { return !find("alertArchive"); }));
        QVERIFY(QMetaObject::invokeMethod(window, "back"));
        QVERIFY2(QTest::qWaitFor(
                     [&] {
                         return panel->property("opened").toBool() && !summary->busy() &&
                                summary->rows().size() == 4;
                     },
                     15000),
                 qPrintable(summary->property("error").toString() + QString::number(summary->rows().size())));
        for (int i = 0; i < 4; ++i)
            QCOMPARE(summary->rows()[i].toMap().value("id").toString(), ids[i + 1].toString());
        capture(window, "missed-return", "Отметить как просмотренное");
        ViewingHistory reopened(site);
        reopened.begin(profile, layout, now());
        QVERIFY(reopened.seen(profile, point, seen));
        QVERIFY(!reopened.seen(profile, point, handling));
        QVERIFY(write("revoke", "ok"));
        QVERIFY(QTest::qWaitFor([&] { return site->point(point).isEmpty() && summary->rows().isEmpty(); }, 20000));
        const QJsonObject metrics{{"points", 16},
                                  {"hour_summary_ms", loadMs},
                                  {"reference_events", 16},
                                  {"archive_utc", at.toString(Qt::ISODateWithMs)},
                                  {"seen_excluded", true},
                                  {"covered_included", true},
                                  {"paused_included", true},
                                  {"minimized_included", true},
                                  {"alarm_handling_included", true},
                                  {"revocation_filtered", true}};
        QFile report(QDir(qEnvironmentVariable("BACURI_SHELL_REPORT")).filePath("missed.json"));
        QVERIFY(report.open(QFile::WriteOnly));
        report.write(QJsonDocument(metrics).toJson());
        QVERIFY(write("completed", "ok"));
    }

    void shiftRecovery()
    {
        const QDir shared(qEnvironmentVariable("BACURI_COMMISSION_RUNTIME"));
        const auto read = [&](const QString& name) {
            QFile f(shared.filePath(name));
            return f.open(QFile::ReadOnly) ? QString::fromUtf8(f.readAll()).trimmed() : QString{};
        };
        const auto put = [&](const QString& name, const QString& value = "ok") {
            QSaveFile f(shared.filePath(name));
            const auto bytes = value.toUtf8();
            return f.open(QFile::WriteOnly) && f.write(bytes) == bytes.size() && f.commit();
        };
        const auto address = QStringLiteral("https://localhost:8443");
        const auto at = QDateTime::fromString(read("at"), Qt::ISODateWithMs);
        const auto point = read("point"), hidden = read("hidden"), alert = read("alert");
        QVERIFY(at.isValid() && !point.isEmpty() && !hidden.isEmpty() && !alert.isEmpty());
        WindowGroup group({QUrl(address), shared.filePath("site.crt"), "tests/desktop/hand-over-url", 45}, false);
        auto* window = group.open();
        QVERIFY(window && QTest::qWaitForWindowExposed(window));
        auto* preferences =
            group.engine().singletonInstance<Preferences*>("Bacuri.Vms.Client.Settings", "Preferences");
        preferences->setLanguage("ru");
        auto* site = window->property("workspace").value<Workspace*>();
        site->signIn(address);
        QVERIFY(QTest::qWaitFor([&] { return site->ready(); }, 30000));
        const auto scope = site->alertSites().first();
        auto* player = window->findChild<ArchivePlayer*>("archivePlayer");
        const auto exact = [&] {
            return player->playbackState() == ArchivePlayer::Paused && player->position() == at;
        };
        const auto otherWindow = [&](bool wall = false) -> QQuickWindow* {
            for (auto* candidate : QGuiApplication::topLevelWindows())
                if (candidate != window && candidate->property("workspace").value<Workspace*>() == site &&
                    candidate->property("namedWall").toBool() == wall)
                    return qobject_cast<QQuickWindow*>(candidate);
            return nullptr;
        };
        const auto cardOpen = [&] {
            auto* other = otherWindow();
            auto* work = other ? other->findChild<AlertWork*>("alertWork") : nullptr;
            return work && work->card().value("alert_id") == alert &&
                   item(other->contentItem(), "alertArchive", true);
        };
        auto* cases = window->findChild<InvestigationCases*>("investigationCases");
        auto* caseEditor = window->findChild<QObject*>("caseEditor");
        const auto caseReady = [&] {
            return !cases->busy() && !read("case").isEmpty() && cases->current().value("id") == read("case");
        };
        if (qEnvironmentVariable("BACURI_SHIFT_PHASE") == "prepare") {
            QVERIFY(put("prepare-actions"));
            QVERIFY(QTest::qWaitFor([&] { return !read("actions-ready").isEmpty(); }, 20000));
            QVERIFY(
                QMetaObject::invokeMethod(window, "openPoint", Q_ARG(QVariant, point), Q_ARG(QVariant, false)));
            player->openAtTime(site, point, at);
            QVERIFY2(QTest::qWaitFor(exact, 25000), qPrintable(player->position().toString(Qt::ISODateWithMs)));
            auto* scale = item(window->contentItem(), "archiveSeek", true);
            QVERIFY(scale && QMetaObject::invokeMethod(scale, "zoom", Q_ARG(QVariant, 0), Q_ARG(QVariant, 8000),
                                                       Q_ARG(QVariant, at.toMSecsSinceEpoch() - 2500)));
            scale->forceActiveFocus();
            QVERIFY(QMetaObject::invokeMethod(window, "newWindow"));
            auto* other = otherWindow();
            QVERIFY(other && QTest::qWaitForWindowExposed(other));
            QVERIFY(
                QMetaObject::invokeMethod(other, "openAlerts", Q_ARG(QVariant, scope), Q_ARG(QVariant, alert)));
            QVERIFY(QTest::qWaitFor(cardOpen));
            QVERIFY(QTest::qWaitFor([&] {
                return other->findChild<QObject*>("alertWork") &&
                       item(other->contentItem(), "alertArchive", true)->isEnabled();
            }));
            other->requestActivate();
            QVERIFY(QTest::qWaitForWindowActive(other));
            QTest::qWait(250);
            item(other->contentItem(), "alertArchive", true)->forceActiveFocus(Qt::OtherFocusReason);
            QCOMPARE(other->activeFocusItem(), item(other->contentItem(), "alertArchive", true));
            QVERIFY(QMetaObject::invokeMethod(window, "newWallWindow",
                                              Q_ARG(QString, "layout/" + scope + "/" + read("layout")),
                                              Q_ARG(QString, wallScreenId(window->screen()))));
            auto* wall = otherWindow(true);
            QVERIFY(wall && QTest::qWaitForWindowExposed(wall));
            auto* layout = wall->findChild<WallLayout*>();
            QVERIFY(layout && layout->count() == 2);
            layout->setExpanded(1);
            QVERIFY(QMetaObject::invokeMethod(caseEditor, "show", Q_ARG(QVariant, scope),
                                              Q_ARG(QVariant, read("case")), Q_ARG(QVariant, QVariantList{}),
                                              Q_ARG(QVariant, QVariantMap{}), Q_ARG(QVariant, QString{})));
            QVERIFY(QTest::qWaitFor(caseReady));
            const auto key = "profiles/" + site->profile({}) + "/windows";
            QVERIFY(QTest::qWaitFor([&] {
                const auto windows = QSettings().value(key).toList();
                if (windows.size() != 3)
                    return false;
                auto saved = [&](int i) {
                    return QJsonDocument::fromJson(windows[i].toMap().value("state").toString().toUtf8()).object();
                };
                return saved(0)["scale"].toObject()["span"] == 8000 &&
                       saved(1)["card"].toObject()["id"] == alert &&
                       saved(1)["navigation"].toArray().last().toObject()["focus"].toObject()["id"] ==
                           "alertArchive" &&
                       saved(0)["caseFile"].toObject()["id"] == read("case") && saved(2)["expanded"] == 1;
            }));
            QVERIFY(put("checkpoint-ready"));
            QTest::qWait(65000);
            QFAIL("Client process was not terminated by the restart scenario");
        }
        QVERIFY2(QTest::qWaitFor(
                     [&] {
                         auto* wall = otherWindow(true);
                         return exact() && cardOpen() && caseReady() && wall && wall->findChild<WallLayout*>() &&
                                wall->findChild<WallLayout*>()->expanded() == 1;
                     },
                     25000),
                 qPrintable(player->position().toString(Qt::ISODateWithMs)));
        QVERIFY(put("elapsed",
                    QString::number(QDateTime::currentMSecsSinceEpoch() - read("restart-ms").toLongLong())));
        auto* scale = item(window->contentItem(), "archiveSeek", true);
        QVERIFY(scale);
        QTRY_COMPARE(scale->property("spanMs").toLongLong(), 8000);
        QCOMPARE(scale->property("startMs").toLongLong(), at.toMSecsSinceEpoch() - 2500);
        const QDir report(qEnvironmentVariable("BACURI_SHELL_REPORT"));
        otherWindow()->requestActivate();
        QTRY_COMPARE(otherWindow()->activeFocusItem(), item(otherWindow()->contentItem(), "alertArchive", true));
        QVERIFY(window->grabWindow().save(report.filePath("restored-case.png")));
        QVERIFY(QMetaObject::invokeMethod(caseEditor, "close"));
        QVERIFY(QTest::qWaitFor([&] { return !caseEditor->property("visible").toBool(); }));
        QVERIFY(window->grabWindow().save(report.filePath("restored-archive.png")));
        QVERIFY(otherWindow()->grabWindow().save(report.filePath("restored-alert.png")));
        window->setPersistentSceneGraph(false);
        window->setPersistentGraphics(false);
        QSignalSpy invalidated(window, &QQuickWindow::sceneGraphInvalidated);
        window->hide();
        window->releaseResources();
        QVERIFY(QTest::qWaitFor([&] { return !invalidated.isEmpty(); }));
        window->show();
        QVERIFY(QTest::qWaitForWindowExposed(window));
        QVERIFY(QTest::qWaitFor(exact, 25000));
        auto* panel = window->findChild<QObject*>("shiftPanel");
        auto* shift = window->findChild<ShiftHandover*>("shiftHandover");
        QVERIFY(panel && shift && QTest::qWaitFor([&] { return !read("actions-ready").isEmpty(); }));
        QVERIFY(QMetaObject::invokeMethod(panel, "show", Q_ARG(QVariant, scope), Q_ARG(QVariant, QString{}),
                                          Q_ARG(QVariant, QString{})));
        auto find = [&](const QString& id) { return item(window->contentItem(), id, true); };
        QVERIFY2(QTest::qWaitFor([&] {
                     return find("shiftNote") && !shift->busy() &&
                            !shift->record().value("items").toList().isEmpty();
                 }),
                 qPrintable(shift->property("error").toString()));
        QVERIFY(find("shiftNote")->setProperty("text", "Проверить северные ворота"));
        QVERIFY(find("sendShift") && QMetaObject::invokeMethod(find("sendShift"), "click"));
        QVERIFY2(QTest::qWaitFor([&] { return shift->record().value("mine").toBool(); }),
                 qPrintable(shift->property("error").toString()));
        const auto receipt = shift->record().value("id").toString();
        QVERIFY(put("recipient"));
        site->signOut();
        QVERIFY(QTest::qWaitFor([&] { return !site->signedIn(); }));
        site->signIn(address);
        QVERIFY(QTest::qWaitFor([&] { return site->ready() && site->username() == "shift"; }, 30000));
        QVERIFY2(QTest::qWaitFor(
                     [&] { return find("acceptShift") && find("acceptShift")->isEnabled() && !shift->busy(); }),
                 qPrintable(shift->property("error").toString()));
        QCOMPARE(shift->record().value("note").toString(), "Проверить северные ворота");
        QVERIFY(site->point(hidden).isEmpty());
        QVERIFY(!cardOpen());
        for (const auto& row : shift->record().value("items").toList())
            QCOMPARE(row.toMap().value("point_id").toString(), point);
        QVERIFY(QTest::qWaitFor([&] { return panel->property("opened").toBool() && exact(); }, 15000));
        QVERIFY(otherWindow(true) && otherWindow(true)->findChild<WallLayout*>()->expanded() == -1);
        capture(window, "shift-incoming", "Проверить северные ворота");
        checkCompactForm(window, "adminScroll", "shift-incoming-compact.png");
        QVERIFY(QMetaObject::invokeMethod(find("acceptShift"), "click"));
        QVERIFY(QTest::qWaitFor([&] { return !shift->record().value("accepted_at").toString().isEmpty(); }));
        QVERIFY(put("receipt", receipt));
    }

    void alertHandling()
    {
        const QDir shared(qEnvironmentVariable("BACURI_COMMISSION_RUNTIME"));
        auto read = [&](const QString& name) {
            QFile file(shared.filePath(name));
            return file.open(QFile::ReadOnly) ? QString::fromUtf8(file.readAll()).trimmed() : QString{};
        };
        auto signal = [&](const QString& name) {
            QFile file(shared.filePath(name));
            return file.open(QFile::WriteOnly);
        };
        const auto main = read("main-alert"), race = read("race-alert"), gap = read("gap-alert"),
                   hidden = read("hidden-alert");
        const QString address = "https://localhost:8443";
        WindowGroup windows({QUrl(address), shared.filePath("site.crt"), "tests/desktop/hand-over-url", 45},
                            false);
        auto* window = windows.open();
        QVERIFY(window && QTest::qWaitForWindowExposed(window));
        auto* preferences =
            windows.engine().singletonInstance<Preferences*>("Bacuri.Vms.Client.Settings", "Preferences");
        preferences->setLanguage("ru");
        auto* site = window->property("workspace").value<Workspace*>();
        site->signIn(address);
        QVERIFY(QTest::qWaitFor([&] { return site->ready(); }, 45000));
        const auto scope = site->alertSites().first();
        auto* root = window->contentItem();
        auto click = [&](const QString& id) {
            auto* button = item(root, id, true);
            return button && button->isEnabled() && QMetaObject::invokeMethod(button, "click");
        };
        auto field = [&](const QString& id, const QString& value) {
            auto* input = item(root, id, true);
            return input && input->setProperty("text", value);
        };
        auto* commands = window->findChild<WindowCommands*>("commandRegistry");
        commands->invoke("alerts");
        auto* work = window->findChild<AlertWork*>("alertWork");
        QVERIFY(work && QTest::qWaitFor([&] { return site->alertFeedState(scope) == "online"; }, 15000));
        QCOMPARE(site->alertFeed(scope).size(), 4);
        QVERIFY(!item(root, "alert-" + hidden, true));
        auto* restricted = site->alertRequest(scope, "alerts/" + hidden + "/work", "GET", {}, {});
        QVERIFY(restricted && QTest::qWaitFor([&] { return restricted->isFinished(); }));
        QCOMPARE(restricted->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), 404);
        auto* transport = restricted->manager();
        restricted->deleteLater();
        auto open = [&](const QString& id) {
            return click("alert-" + id) &&
                   QTest::qWaitFor([&] { return !work->busy() && work->card().value("alert_id") == id; });
        };
        auto closeCard = [&] {
            QTest::keyClick(window, Qt::Key_Escape);
            return QTest::qWaitFor([&] { return work->alert().isEmpty(); });
        };
        auto isSelected = [&](const QString& name) {
            auto* tile = item(root, name, true);
            if (!tile || !tile->property("selected").toBool())
                return false;
            auto* accessible = QAccessible::queryAccessibleInterface(tile);
            return accessible && accessible->state().selected;
        };
        QVERIFY(open(main));
        QSignalSpy snapshots(site, &SiteAccess::alertSnapshotChanged);
        auto* socket = site->findChild<QWebSocket*>();
        QVERIFY(socket);
        socket->abort();
        QVERIFY(signal("offline"));
        QVERIFY(QTest::qWaitFor(
            [&] { return site->alertFeed(scope).size() == 5 && site->alertFeedState(scope) == "online"; }, 15000));
        QCOMPARE(snapshots.size(), 0);
        QCOMPARE(work->alert(), main);
        QVERIFY(closeCard());
        QVERIFY(isSelected("alert-" + main));
        QVERIFY(!isSelected("alert-" + race));
        capture(window, "alerts-feed", "Северные ворота");
        const auto originalTheme = preferences->theme();
        preferences->setTheme("dark");
        capture(window, "alerts-feed-dark", "Северные ворота");
        preferences->setTheme(originalTheme);

        QVERIFY(open(race));
        QVERIFY(isSelected("alert-" + race));
        QVERIFY(!isSelected("alert-" + main));
        QVERIFY(signal("race"));
        work->apply("claim", "Desk review", 0);
        QVERIFY(QTest::qWaitFor(
            [&] {
                return !read("other-receipt").isEmpty() && !work->busy() &&
                       work->card().value("version").toInt() == 1;
            },
            15000));
        const auto owner = work->card().value("owner").toString();
        QVERIFY((owner == "desk" && read("other-receipt") == "409") ||
                (owner == "shift" && read("other-receipt") == "200"));
        QVERIFY(closeCard() && open(main));
        QVERIFY(click("claimAlert"));
        // Lose the response locally after the platform has committed the command.
        QNetworkReply* claim{};
        for (auto* reply : transport->findChildren<QNetworkReply*>())
            if (reply->isRunning() && reply->url().path().endsWith("/" + main + "/work") &&
                reply->request().hasRawHeader("Idempotency-Key"))
                claim = reply;
        QVERIFY(claim);
        connect(claim, &QNetworkReply::metaDataChanged, claim, [claim] {
            if (claim->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200)
                claim->abort();
        });
        QVERIFY(QTest::qWaitFor([&] { return !work->busy() && work->retryPending() && !work->cause().isEmpty(); },
                                10000));
        work->retry();
        QVERIFY(QTest::qWaitFor(
            [&] { return !work->busy() && !work->retryPending() && work->card().value("owner") == "desk"; }));
        QCOMPARE(work->card().value("history").toList().size(), 1);
        QVERIFY(click("alertDelegations") && field("delegationService", "classifier"));
        QVERIFY(click("issueDelegation"));
        QVERIFY(QTest::qWaitFor([&] {
            return !work->busy() && !work->token().isEmpty() &&
                   work->card().value("delegations").toList().size() == 1;
        }));
        const auto token = work->token();
        const auto grant = work->card().value("delegations").toList().first().toMap().value("id").toString();
        QVERIFY(click("revoke-" + grant));
        QVERIFY(QTest::qWaitFor([&] {
            return !work->busy() && work->token().isEmpty() &&
                   work->card().value("delegations").toList().isEmpty();
        }));
        QNetworkAccessManager client;
        auto req = site_request(QUrl(address + "/api/v1/sites/" + scope + "/alerts/" + main + "/work"),
                                shared.filePath("site.crt"), token);
        req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
        req.setRawHeader("Idempotency-Key", QUuid::createUuid().toByteArray(QUuid::WithoutBraces));
        auto* revoked = client.post(req, R"({"action":"claim","version":1,"reason":"Delegated"})");
        QVERIFY(QTest::qWaitFor([&] { return revoked->isFinished(); }));
        QCOMPARE(revoked->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), 403);

        QVERIFY(field("alertNote", "Событие проверено") && click("alert-record_result"));
        QVERIFY(QTest::qWaitFor([&] { return !work->busy() && work->card().value("version").toInt() == 2; }));
        QVERIFY(field("alertNote", "Проверка завершена") && click("alert-close"));
        QVERIFY(QTest::qWaitFor([&] { return !work->busy() && work->card().value("state") == "closed"; }));
        capture(window, "alert-card", "Событие проверено");
        auto* navigation = window->property("navigation").value<Navigation*>();
        QVERIFY(click("alertArchive"));
        auto* player = window->findChild<ArchivePlayer*>("archivePlayer");
        QVERIFY(QTest::qWaitFor(
            [&] {
                return navigation->page() == Navigation::Point && player->playbackState() == ArchivePlayer::Paused;
            },
            20000));
        const auto* source = NativeFrame::source(player);
        QVERIFY(source);
        const auto frame = NativeFrame::decode(source->sample()).image;
        QVERIFY(!frame.isNull());
        int ordinal = 0;
        for (int bit = 0; bit < 5; ++bit)
            if (frame.pixelColor((2 * bit + 1) * frame.width() / 10, frame.height() / 4).red() > 180)
                ordinal |= 1 << bit;
        QCOMPARE(ordinal, 16);
        QVERIFY(frame.pixelColor(frame.width() / 2, frame.height() * 3 / 4).green() > 180);
        capture(window, "alert-recording", "Северные ворота");
        commands->invoke("back");
        QVERIFY(QTest::qWaitFor(
            [&] {
                auto* a = item(root, "alertArchive", true);
                return work->alert() == main && a && a->hasActiveFocus() && !work->busy();
            },
            10000));
        QVERIFY(click("alertJournalLink"));
        QVERIFY(QTest::qWaitFor(
            [&] { return !work->searching() && !work->journal().isEmpty() && work->alert().isEmpty(); }));
        for (const auto& row : work->journal())
            QCOMPARE(row.toMap().value("alert_id"), main);
        auto* journal = item(root, "alertJournalRows", true);
        QVERIFY(journal);
        QVERIFY(click("clearAlertFilter") && field("alertJournalQuery", "Dispatch") &&
                click("searchAlertJournal"));
        QVERIFY(
            QTest::qWaitFor([&] { return !work->searching() && work->journal().size() == 50 && work->more(); }));
        QVERIFY(click("earlierActions"));
        QVERIFY(
            QTest::qWaitFor([&] { return !work->searching() && work->journal().size() == 54 && !work->more(); }));
        QStringList reasons;
        for (const auto& entry : work->journal())
            reasons.append(entry.toMap().value("reason").toString());
        QCOMPARE(reasons, read("web-results").split('\n'));
        QVERIFY(journal->setProperty("contentY", 200));
        const auto offset = journal->property("contentY").toDouble();
        const auto row = work->journal().at(4).toMap();
        const auto details = "auditDetails-" + row.value("id").toString();
        auto* auditTile = item(root, details, true);
        QVERIFY(auditTile);
        const auto center = auditTile->mapToScene(auditTile->boundingRect().center()).toPoint();
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, center);
        QVERIFY(isSelected(details));
        QVERIFY(click("auditAlert-" + row.value("id").toString()));
        QVERIFY(QTest::qWaitFor([&] { return !work->busy() && work->alert() == row.value("alert_id"); }));
        QVERIFY(closeCard());
        QVERIFY(isSelected(details));
        QCOMPARE(journal->property("contentY").toDouble(), offset);
        QCOMPARE(item(root, "alertJournalQuery", true)->property("text").toString(), "Dispatch");
        capture(window, "alert-journal", "Dispatch");
        QVERIFY(click(details));
        QVERIFY(isSelected(details) && !auditTile->property("expanded").toBool());
        auditTile->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(window, Qt::Key_Down);
        const auto next = "auditDetails-" + work->journal().at(5).toMap().value("id").toString();
        QVERIFY(isSelected(next) && !isSelected(details));
        QTest::keyClick(window, Qt::Key_Return);
        QVERIFY(item(root, next, true)->property("expanded").toBool());
        QVERIFY(click("alertTabs-0") && open(gap));
        QSignalSpy archiveStatus(work, &AlertWork::archiveStatus);
        QVERIFY(QTest::qWaitFor([&] {
            const auto* link = item(root, "alertArchive", true);
            return link && link->isEnabled() && !work->busy();
        }));
        QVERIFY(click("alertArchive"));
        QVERIFY2(QTest::qWaitFor([&] { return !archiveStatus.isEmpty(); }, 5000), qPrintable(work->cause()));
        QCOMPARE(archiveStatus.first().first().toString(), "gap");
        QVERIFY(closeCard());
        work->select(hidden);
        QVERIFY(QTest::qWaitFor([&] { return work->cause() == "not_found" && work->card().isEmpty(); }));
        work->dismiss();
        QVERIFY(open(main));
        QVERIFY(QTest::qWaitFor([&] { return site->alertFeedState(scope) == "online"; }));
        socket = site->findChild<QWebSocket*>();
        QVERIFY(socket);
        const auto snapshotCount = snapshots.size();
        socket->abort();
        QVERIFY(signal("expire"));
        QVERIFY(QTest::qWaitFor(
            [&] {
                return !read("expected-feed").isEmpty() && snapshots.size() > snapshotCount &&
                       site->alertFeedState(scope) == "online" && !work->busy();
            },
            15000));
        QStringList actual;
        for (const auto& entry : site->alertFeed(scope))
            actual.append(entry.toMap().value("id").toString());
        QCOMPARE(actual, read("expected-feed").split('\n'));
        QCOMPARE(work->alert(), main);
        QVERIFY(signal("withdraw"));
        QVERIFY(QTest::qWaitFor(
            [&] {
                return work->card().isEmpty() && work->journal().isEmpty() && site->alertFeed(scope).isEmpty();
            },
            15000));
    }

    void cameraFleet()
    {
        const QDir shared(qEnvironmentVariable("BACURI_COMMISSION_RUNTIME"));
        QFile secret(shared.filePath("password"));
        QVERIFY(secret.open(QFile::ReadOnly));
        const QString address = "https://localhost:8443";
        WindowGroup windows({QUrl(address), shared.filePath("site.crt"), "tests/desktop/hand-over-url", 45},
                            false);
        auto* window = windows.open();
        QVERIFY(window && QTest::qWaitForWindowExposed(window));
        windows.engine()
            .singletonInstance<Preferences*>("Bacuri.Vms.Client.Settings", "Preferences")
            ->setLanguage("ru");
        auto* site = window->property("workspace").value<Workspace*>();
        site->signIn(address);
        QVERIFY(QTest::qWaitFor([&] { return site->ready(); }, 45000));
        auto* root = window->contentItem();
        const auto click = [&](const QString& name) {
            auto* control = item(root, name, true);
            return control && control->isEnabled() && QMetaObject::invokeMethod(control, "click");
        };
        const auto field = [&](const char* name, const QString& text) {
            auto* control = item(root, name, true);
            return control && control->setProperty("text", text);
        };
        const auto stage = [&](const QString& request, const QString& ack) {
            QFile file(shared.filePath(request));
            if (!file.open(QFile::WriteOnly))
                return false;
            file.close();
            return QTest::qWaitFor([&] { return shared.exists(ack); }, 35000);
        };
        window->findChild<WindowCommands*>("commandRegistry")->invoke("camera-setup");
        QVERIFY(click("fleetSections-1"));
        auto* batch = window->findChild<SiteAdministration*>("batchAdministration");
        QVERIFY(batch && QTest::qWaitFor([&] { return batch->editable(); }));
        QVERIFY(click("batchTemplates"));
        QVERIFY(QTest::qWaitFor([&] { return item(root, "addTemplate", true); }));
        QVERIFY(click("addTemplate"));
        QVERIFY(field("templateName", "Entrances"));
        selectOption(window, item(root, "templateQuality", true), 1);
        QVERIFY(field("templateBrightness", "65"));
        QVERIFY(click("saveTemplate"));
        QVERIFY(QTest::qWaitFor([&] { return batch->data().value("camera-templates").toList().size() == 1; }));
        const auto cameraTemplate = batch->data().value("camera-templates").toList().first().toMap();
        batch->save("template", cameraTemplate.value("id").toString(),
                    {{"name", "Stale edit"}, {"record_quality", "high"}, {"expected_revision", "0"}});
        QVERIFY(QTest::qWaitFor([&] { return batch->cause() == "revision_conflict"; }));
        batch->reload();
        QVERIFY(QTest::qWaitFor([&] { return batch->editable(); }));
        QCOMPARE(batch->data().value("camera-templates").toList().first().toMap(), cameraTemplate);
        QVERIFY(click("selectBatchChannels"));
        QVERIFY(QTest::qWaitFor([&] { return click("batchDiscover"); }));
        auto* discovery = window->findChild<CameraSetup*>("batchDiscovery");
        QVERIFY(discovery && QTest::qWaitFor([&] { return !discovery->devices().isEmpty(); }, 15000));
        QVERIFY(field("batchUsername", "fixture") && field("batchPassword", QString::fromUtf8(secret.readAll())));
        QVERIFY(click("inspectChannels"));
        QVERIFY(QTest::qWaitFor([&] { return batch->channels().size() == 3; }, 15000));
        selectOption(window, item(root, "channelGroup", true), 1);
        capture(window, "channels", "Получить каналы");
        QVERIFY(click("previewChannels"));
        auto receipt = [&](const QString& channel) {
            for (const auto& value : batch->data().value("receipts").toList()) {
                const auto row = value.toMap();
                if (row.value("camera").toMap().value("channel_token") == channel)
                    return row;
            }
            return QVariantMap{};
        };
        QVERIFY(QTest::qWaitFor([&] { return batch->data().value("receipts").toList().size() == 3; }, 20000));
        QCOMPARE(receipt("channel2").value("expected_revision"), "1");
        QVERIFY(stage("interrupt", "interrupted"));
        QVERIFY(click("applyBatch"));
        QVERIFY(QTest::qWaitFor([&] { return receipt("channel2").value("state") == "failed"; }, 20000));
        QCOMPARE(receipt("channel1").value("state"), "saved");
        QCOMPARE(receipt("channel3").value("error"), "revision_conflict");
        QVERIFY(!receipt("channel3").value("canApply").toBool());
        capture(window, "partial-batch", "Повторить незавершённые");
        QVERIFY(stage("reconnect", "reconnected"));
        QVERIFY(click("applyBatch"));
        QVERIFY(QTest::qWaitFor([&] { return receipt("channel2").value("revision") == "2"; }, 20000));
        QVERIFY(QTest::qWaitFor(
            [&] {
                return batch->editable() &&
                       receipt("channel2").value("current").toMap().value("applied_revision") == "2";
            },
            30000));
        QVERIFY(click("inspect-channel1"));
        QVERIFY(QTest::qWaitFor([&] { return item(root, "rollbackChannel", true); }));
        capture(window, "channel-revisions", "Версия на рекордере");
        QVERIFY(click("rollbackChannel"));
        QVERIFY(QTest::qWaitFor([&] { return receipt("channel1").value("state") == "rolled_back"; }, 20000));
        QTest::keyClick(window, Qt::Key_Escape);
        QVERIFY(QTest::qWaitFor([&] { return click("fleetSections-2"); }));
        auto* policies = window->findChild<SiteAdministration*>("recordingAdministration");
        QVERIFY(policies && QTest::qWaitFor([&] { return policies->editable(); }));
        QVERIFY(click("recordingScope-1"));
        QVERIFY(click("editRecordingPolicy"));
        QVERIFY(QTest::qWaitFor([&] { return item(root, "policyEvent", true); }));
        QVERIFY(click("policyContinuous") && click("policyEvent") && click("policyAudio"));
        QVERIFY(click("policySchedule") && click("scheduleDay0") && click("addScheduleInterval"));
        QVERIFY(click("editInterval-540") && field("scheduleEnd", "19:00") && click("addScheduleInterval"));
        capture(window, "group-policy", "Недельное расписание");
        QVERIFY(click("saveRecordingPolicy"));
        auto allPolicies = [&] {
            return policies->data().value("recording-policies").toMap().value("policies").toList();
        };
        QVERIFY(QTest::qWaitFor([&] { return allPolicies().size() == 1; }));
        auto duplicate = allPolicies().first().toMap();
        for (const auto* key : {"id", "since"})
            duplicate.remove(key);
        duplicate["revision"] = "0";
        policies->save("policy", policies->newId(), duplicate);
        QVERIFY(QTest::qWaitFor([&] { return policies->cause() == "revision_conflict"; }));
        policies->reload();
        QVERIFY(QTest::qWaitFor([&] { return policies->editable(); }));
        QCOMPARE(allPolicies().size(), 1);
        QVERIFY(click("editRecordingPolicy"));
        QVERIFY(QTest::qWaitFor([&] { return item(root, "saveRecordingPolicy", true); }));
        QVERIFY(stage("edit-policy", "policy-edited"));
        QVERIFY(click("saveRecordingPolicy"));
        QVERIFY(QTest::qWaitFor([&] { return policies->cause() == "revision_conflict"; }));
        policies->reload();
        QVERIFY(QTest::qWaitFor([&] { return allPolicies().first().toMap().value("priority").toInt() == 45; }));
        QVERIFY(click("editRecordingPolicy"));
        QVERIFY(QTest::qWaitFor([&] { return click("deleteRecordingPolicy"); }));
        QVERIFY(click("deleteRecordingPolicy"));
        QVERIFY(QTest::qWaitFor([&] { return allPolicies().isEmpty() && policies->editable(); }));
    }

    void cameraCommissioning()
    {
        const QDir shared(qEnvironmentVariable("BACURI_COMMISSION_RUNTIME"));
        const QDir report(qEnvironmentVariable("BACURI_SHELL_REPORT"));
        QFile secret(shared.filePath("password"));
        QVERIFY(secret.open(QFile::ReadOnly));
        const auto password = QString::fromUtf8(secret.readAll());
        const QString address = "https://localhost:8443";
        WindowGroup windows({QUrl(address), shared.filePath("site.crt"), "tests/desktop/hand-over-url", 45},
                            false);
        auto* window = windows.open();
        QVERIFY(window && QTest::qWaitForWindowExposed(window));
        windows.engine()
            .singletonInstance<Preferences*>("Bacuri.Vms.Client.Settings", "Preferences")
            ->setLanguage("ru");
        auto* site = window->property("workspace").value<Workspace*>();
        auto* root = window->contentItem();
        const auto login = [&] {
            site->signIn(address);
            return QTest::qWaitFor([&] { return site->ready(); }, 45000);
        };
        QVERIFY2(login(), qPrintable(site->failureText()));
        const auto open = [&] {
            window->findChild<WindowCommands*>("commandRegistry")->invoke("camera-setup");
            return window->findChild<CameraSetup*>("cameraSetup");
        };
        auto* setup = open();
        QVERIFY(setup && QTest::qWaitFor([&] { return !setup->busy(); }));
        QVERIFY(setup->cause().isEmpty());
        const auto click = [&](const char* name) {
            auto* target = item(root, name, true);
            return target && target->isEnabled() && QMetaObject::invokeMethod(target, "click");
        };
        const auto field = [&](const char* name, const QString& value) {
            auto* target = item(root, name, true);
            return target && target->setProperty("text", value);
        };
        const auto applied = [&] {
            return QTest::qWaitFor(
                [&] {
                    return !setup->busy() && setup->camera().value("state") == "applied" &&
                           setup->camera().value("desired_revision") == setup->camera().value("applied_revision");
                },
                35000);
        };
        const auto expectCause = [&](const QString& code) {
            return QTest::qWaitFor([&] { return setup->cause() == code && !setup->busy(); }, 10000);
        };
        const auto signalSite = [&](const QString& request, const QString& ack) {
            QFile file(shared.filePath(request));
            if (!file.open(QFile::WriteOnly))
                return false;
            file.close();
            return QTest::qWaitFor([&] { return shared.exists(ack); }, 10000);
        };
        QVERIFY(field("cameraName", "Camera A"));
        QVERIFY(field("mainUrl", "https://localhost/video"));
        QVERIFY(field("secondaryUrl", "rtsps://localhost:8554/sub"));
        QVERIFY(click("saveCamera"));
        QVERIFY(expectCause("invalid_request"));
        QVERIFY(field("mainUrl", "rtsps://localhost:8554/main"));
        QVERIFY(click("saveCamera"));
        QVERIFY2(applied(), qPrintable(setup->cause()));
        const QString point = setup->camera().value("point_id").toString();
        const QString first = setup->camera().value("id").toString();
        QVERIFY(validMediaId(point) && validMediaId(first));
        QVERIFY(QTest::qWaitFor([&] { return !site->point(point).isEmpty(); }, 8000));
        auto* page = item(root, "cameraSetupPage");
        auto* player = window->findChild<ArchivePlayer*>("commissioningPlayer");
        QVERIFY(page && player);
        const auto frame = [&](bool previous) {
            if (!click(previous ? "previousCameraRecording" : "newCameraRecording"))
                return false;
            qInfo() << (previous ? "Previous" : "Current") << "recording requested";
            auto* confirmButton = item(root, "confirmRecording");
            if (!confirmButton || (confirmButton->isVisible() && confirmButton->isEnabled()))
                return false;
            if (!QTest::qWaitFor(
                    [&] {
                        return player->playbackState() == ArchivePlayer::Paused ||
                               player->playbackState() == ArchivePlayer::Unavailable;
                    },
                    45000) ||
                player->playbackState() != ArchivePlayer::Paused) {
                qWarning() << "Commissioning playback" << player->playbackState() << player->failure();
                return false;
            }
            if (player->point() != point || !player->position().isValid())
                return false;
            if (previous)
                return !page->property("seenFrame").toBool() && !confirmButton->isVisible();
            const bool confirmed =
                click("confirmRecording") && QTest::qWaitFor([&] { return page->property("confirmed").toBool(); });
            if (!confirmed)
                qWarning() << "Confirmation state" << page->property("seenFrame") << setup->cause()
                           << setup->conflict();
            return confirmed;
        };
        QVERIFY2(frame(false), qPrintable(player->failure() + " " + setup->cause()));
        QVERIFY(window->grabWindow().save(report.filePath("first-recording.png")));
        QVERIFY(signalSite("edit", "edited"));
        QVERIFY(field("cameraName", "Stale edit"));
        QVERIFY(click("saveCamera"));
        QVERIFY(expectCause("precondition_failed"));
        QVERIFY(setup->conflict());
        QVERIFY(click("reloadCamera"));
        QVERIFY(applied());
        QCOMPARE(setup->camera().value("name").toString(), "Concurrent edit");
        QVERIFY(field("cameraName", "Edited by desktop"));
        QVERIFY(click("saveCamera"));
        QVERIFY(applied());
        QCOMPARE(setup->camera().value("name").toString(), "Edited by desktop");
        QVERIFY(click("streamDiagnostics"));
        QVERIFY(QTest::qWaitFor(
            [&] { return setup->issues().contains("main") && setup->issues().contains("secondary"); }));

        QVERIFY(click("cameraChange-1"));
        QVERIFY(click("cameraSource-1"));
        QVERIFY(click("discoverCameras"));
        QVERIFY(QTest::qWaitFor([&] { return !setup->devices().isEmpty() && !setup->busy(); }, 10000));
        const auto chooseEmulator = [&] {
            auto* combo = item(root, "onvifDevice", true);
            for (qsizetype i = 0; combo && i < setup->devices().size(); ++i) {
                const auto host = QUrl(setup->devices()[i].toMap().value("device_service").toString()).host();
                if (host == "localhost" || host == "127.0.0.1")
                    return combo->setProperty("currentIndex", i);
            }
            return false;
        };
        const auto physicalHost = qEnvironmentVariable("BACURI_DEVELOPMENT_CAMERA_NETWORK").section('/', 0, 0);
        if (!physicalHost.isEmpty()) {
            auto* combo = item(root, "onvifDevice", true);
            const auto devices = setup->devices();
            const auto physical = std::find_if(devices.begin(), devices.end(), [&](const QVariant& candidate) {
                return QUrl(candidate.toMap().value("device_service").toString()).host() == physicalHost;
            });
            if (physical != devices.end()) {
                QVERIFY(combo && combo->setProperty("currentIndex", std::distance(devices.begin(), physical)));
                QVERIFY(field("cameraUser", "certificate-check"));
                QVERIFY(click("inspectCamera"));
                QVERIFY(expectCause("camera_tls_error"));
                qInfo() << "Development camera discovered; the site rejected its untrusted certificate";
            } else
                qInfo() << "Development camera did not answer directed discovery";
        }
        QVERIFY(chooseEmulator());
        QVERIFY(field("cameraUser", "fixture"));
        QVERIFY(field("cameraPassword", password));
        QVERIFY(click("inspectCamera"));
        QVERIFY(expectCause("camera_tls_error"));
        QVERIFY(signalSite("correct-host", "host-ready"));
        QVERIFY(click("discoverCameras"));
        QVERIFY(QTest::qWaitFor([&] { return !setup->devices().isEmpty() && !setup->busy(); }, 10000));
        QVERIFY(chooseEmulator());
        QVERIFY(field("cameraPassword", "incorrect"));
        QVERIFY(click("inspectCamera"));
        QVERIFY(expectCause("camera_authentication_failed"));
        QVERIFY(field("cameraPassword", password));
        QVERIFY(click("inspectCamera"));
        QVERIFY2(
            QTest::qWaitFor([&] { return setup->inspection().value("profiles").toList().size() == 2; }, 10000),
            qPrintable(setup->cause()));
        QVERIFY(field("cameraName", "Camera B"));
        const auto originalSize = window->size();
        const auto inOneRow = [&] {
            qreal right = -1, centerY = -1;
            for (const char* name : {"cameraChange-0", "cameraChange-1", "cameraSource-0", "cameraSource-1",
                                     "discoverCameras", "inspectCamera"}) {
                auto* button = item(root, name, true);
                if (!button)
                    return false;
                const auto box = button->mapRectToScene(button->boundingRect());
                for (auto* label : button->findChildren<QQuickItem*>()) {
                    if (label->isVisible() && label->property("truncated").toBool())
                        return false;
                }
                if (box.isEmpty() || box.right() > root->width() || box.left() < right ||
                    (centerY >= 0 && std::abs(box.center().y() - centerY) > 1))
                    return false;
                right = box.right();
                centerY = box.center().y();
            }
            return true;
        };
        QVERIFY(QTest::qWaitFor(inOneRow));
        window->resize(window->minimumWidth(), originalSize.height());
        QVERIFY(QTest::qWaitFor([&] {
            return item(root, "inspectCamera")->property("text") == QStringLiteral("Профили") && inOneRow();
        }));
        QVERIFY(window->grabWindow().save(report.filePath("onvif-compact.png")));
        window->resize(originalSize);
        QVERIFY(QTest::qWaitFor([&] {
            return item(root, "inspectCamera")->property("text") == QStringLiteral("Получить профили") &&
                   inOneRow();
        }));
        QVERIFY(window->grabWindow().save(report.filePath("onvif-profiles.png")));
        QVERIFY(click("saveCamera"));
        QVERIFY2(applied(), qPrintable(setup->cause()));
        QCOMPARE(setup->camera().value("point_id").toString(), point);
        QCOMPARE(setup->camera().value("binding_revision").toString(), "2");
        const QString device = setup->camera().value("id").toString();
        QVERIFY(device != first);
        QVERIFY2(frame(false), qPrintable(player->failure() + " " + setup->cause()));

        site->signOut();
        QVERIFY(QTest::qWaitFor([&] { return !site->signedIn(); }));
        QVERIFY2(login(), qPrintable(site->failureText()));
        setup = open();
        QVERIFY(setup && QTest::qWaitFor([&] { return setup->cameras().size() == 1 && !setup->busy(); }));
        auto* choice = item(root, "setupCameraChoice", true);
        QVERIFY(choice && choice->setProperty("currentIndex", 1));
        QVERIFY(QMetaObject::invokeMethod(choice, "activated", Q_ARG(int, 1)));
        QVERIFY(applied());
        QCOMPARE(setup->camera().value("id").toString(), device);
        QCOMPARE(setup->camera().value("point_id").toString(), point);
        page = item(root, "cameraSetupPage");
        player = window->findChild<ArchivePlayer*>("commissioningPlayer");
        QVERIFY(page && player);
        QVERIFY2(frame(true), qPrintable(player->failure() + " " + setup->cause()));
        const auto previous = player->position().toUTC().toString(Qt::ISODateWithMs);
        QVERIFY(window->grabWindow().save(report.filePath("previous-recording.png")));
        QVERIFY2(frame(false), qPrintable(player->failure() + " " + setup->cause()));
        QVERIFY(window->grabWindow().save(report.filePath("replacement-recording.png")));
        const QJsonObject evidence{{"point", point},
                                   {"device", device},
                                   {"revision", setup->camera().value("applied_revision").toString()},
                                   {"previous", previous},
                                   {"current", player->position().toUTC().toString(Qt::ISODateWithMs)}};
        QSaveFile out(shared.filePath("evidence.json"));
        QVERIFY(out.open(QFile::WriteOnly));
        out.write(QJsonDocument(evidence).toJson());
        QVERIFY(out.commit());
    }

    void siteHelp()
    {
        QSettings().remove("site");
        const auto origin = qEnvironmentVariable("BACURI_TEST_SITE");
        const auto launcher = qEnvironmentVariable("BACURI_TEST_HELP_BROWSER");
        const auto portal = qEnvironmentVariable("BACURI_TEST_HELP_ORIGIN", origin);
        WindowGroup group({{}, qEnvironmentVariable("BACURI_TEST_CA"), launcher, 8}, false);
        auto* window = group.open();
        QVERIFY(window && QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        const auto root = window->contentItem();
        auto* prefs = group.engine().singletonInstance<Preferences*>("Bacuri.Vms.Client.Settings", "Preferences");
        prefs->setLanguage("ru");
        prefs->setTheme("dark");
        auto* site = window->property("workspace").value<Workspace*>();
        auto* nav = window->property("navigation").value<Navigation*>();
        auto* registry = window->findChild<WindowCommands*>("commandRegistry");
        auto* button = item(root, "signInHelp", true);
        QVERIFY(site && nav && registry && button);
        if (launcher.isEmpty())
            QDesktopServices::setUrlHandler("https", this, "confirm");
        const auto cleanup = qScopeGuard([] { QDesktopServices::unsetUrlHandler("https"); });
        helpVisits_.clear();
        QVERIFY(QMetaObject::invokeMethod(button, "click"));
        auto* field = item(root, "origin", true);
        QVERIFY(field && field->hasActiveFocus());
        field->setProperty("text", origin);
        const QDir files(qEnvironmentVariable("BACURI_COMMAND_FILES"));
        const auto checkVisit = [&](int count, const QString& fragment) {
            const QString expected = portal + "/help#" + fragment;
            if (launcher.isEmpty()) {
                QVERIFY(QTest::qWaitFor([&] { return helpVisits_.size() == count; }));
                QCOMPARE(helpVisits_.last().toString(), expected);
            } else {
                QFile receipt(files.filePath(QString("help-visit-%1").arg(count)));
                QVERIFY(QTest::qWaitFor([&] { return receipt.exists(); }, 45000));
                QVERIFY(receipt.open(QFile::ReadOnly));
                QCOMPARE(QString::fromUtf8(receipt.readAll()).trimmed(), expected);
                window->requestActivate();
                QVERIFY(QTest::qWaitForWindowActive(window));
            }
        };
        QFile outage(files.filePath("help-offline"));
        QVERIFY(outage.open(QFile::WriteOnly));
        outage.close();
        QTest::keyClick(window, Qt::Key_Return);
        auto* notice = window->findChild<QObject*>("helpNotice");
        QVERIFY(notice && QTest::qWaitFor([&] { return notice->property("opened").toBool(); }));
        QCOMPARE(notice->property("retry").toBool(), true);
        QCOMPARE(helpVisits_.size(), 0);
        capture(window, "help-unavailable-ru", notice->property("message").toString());
        QVERIFY(outage.remove());
        QTest::keyClick(window, Qt::Key_Space);
        checkVisit(1, "lang=ru&theme=dark&article=sign-in");
        if (QTest::currentTestFailed())
            return;
        QVERIFY(!site->signedIn());
        site->signIn(origin);
        QVERIFY(QTest::qWaitFor([&] { return site->ready(); }));
        const QString point = "00000000-0000-4000-8000-000000000003";
        QVERIFY(registry->temporaryLayout({"point/" + point, "point/second"}, 1));
        QCOMPARE(nav->page(), Navigation::Layout);
        const auto layout = registry->layout();
        QVERIFY(QMetaObject::invokeMethod(window, "openPoint", Q_ARG(QVariant, point), Q_ARG(QVariant, false)));
        auto* camera = item(root, "cameraInput", true);
        QVERIFY(camera);
        camera->forceActiveFocus(Qt::TabFocusReason);
        const auto navigation = nav->save();
        QTest::keyClick(window, Qt::Key_F1);
        checkVisit(2, "lang=ru&theme=dark&article=start-monitoring");
        if (QTest::currentTestFailed())
            return;
        QFile busy(files.filePath("ptz-busy"));
        QVERIFY(busy.open(QFile::WriteOnly));
        busy.close();
        QTest::keyClick(window, Qt::Key_Left);
        QVERIFY(QTest::qWaitFor([&] { return notice->property("opened").toBool(); }));
        QCOMPARE(notice->property("cause").toString(), "camera_ptz_busy");
        QCOMPARE(notice->property("retry").toBool(), false);
        capture(window, "ptz-error-help-ru", notice->property("message").toString());
        QVERIFY(busy.remove());
        QTest::keyClick(window, Qt::Key_Space);
        checkVisit(3, "lang=ru&theme=dark&code=camera_ptz_busy");
        if (QTest::currentTestFailed())
            return;
        QCOMPARE(nav->save(), navigation);
        QCOMPARE(window->activeFocusItem(), camera);
        QVERIFY(QMetaObject::invokeMethod(window, "back"));
        QCOMPARE(nav->page(), Navigation::Layout);
        QCOMPARE(registry->layout(), layout);
        group.finish();
        QVERIFY(QTest::qWaitFor([&] { return !site->signedIn(); }));
    }
    void serverWindows()
    {
        const auto firstOrigin = qEnvironmentVariable("BACURI_TEST_SITE");
        const auto otherOrigin = qEnvironmentVariable("BACURI_TEST_OTHER_SITE");
        const bool lan = qEnvironmentVariableIsSet("BACURI_TEST_DISCOVERY");
        QSettings settings;
        settings.remove("site");
        if (!lan) {
            settings.setValue("site/servers", QVariantMap{{firstOrigin, "North"}, {otherOrigin, "South"}});
            QDesktopServices::setUrlHandler("https", this, "confirm");
        }
        WindowGroup group({{},
                           qEnvironmentVariable("BACURI_TEST_CA"),
                           lan ? QString("/workspace/tests/desktop/hand-over-url") : QString{},
                           60},
                          false);
        auto* directory =
            group.engine().singletonInstance<ServerDirectory*>("Bacuri.Vms.Client.App", "ServerDirectory");
        auto* first = group.open();
        QVERIFY(first && QTest::qWaitForWindowExposed(first));
        QVERIFY(QTest::qWaitFor([&] { return directory->servers().size() == 2; }, 15000));
        auto* selector = item(first->contentItem(), "serverChoice");
        QVERIFY(selector && selector->isVisible());
        auto choose = [](QQuickItem* box, const QString& url) {
            for (int i = 0; i < box->property("count").toInt(); ++i) {
                QVariant value;
                if (QMetaObject::invokeMethod(box, "valueAt", Q_RETURN_ARG(QVariant, value), Q_ARG(int, i)) &&
                    value == url)
                    return QMetaObject::invokeMethod(box, "activated", Q_ARG(int, i));
            }
            return false;
        };
        QVERIFY(choose(selector, firstOrigin));
        if (lan)
            capture(first, "discovered-sites", "North");
        auto* signIn = item(first->contentItem(), "siteSignIn");
        QVERIFY(QMetaObject::invokeMethod(signIn, "click"));
        auto* north = first->property("workspace").value<Workspace*>();
        QVERIFY2(QTest::qWaitFor([&] { return north->ready(); }, 65000), qPrintable(north->failureText()));
        QCOMPARE(item(first->contentItem(), "connectedServer")->property("text").toString(),
                 QUrl(firstOrigin).authority());
        QMetaObject::invokeMethod(first, "settings");
        auto* other = item(first->contentItem(), "settingsServerChoice");
        QVERIFY(other && choose(other, otherOrigin));
        if (lan) {
            other->forceActiveFocus(Qt::TabFocusReason);
            capture(first, "server-settings", "South");
        }
        QVERIFY(QMetaObject::invokeMethod(item(first->contentItem(), "serverNewWindow"), "click"));
        QQuickWindow* second{};
        QVERIFY(QTest::qWaitFor([&] {
            for (auto* window : QGuiApplication::topLevelWindows())
                if (window != first && window->property("workspace").value<Workspace*>())
                    second = qobject_cast<QQuickWindow*>(window);
            return second != nullptr;
        }));
        auto* south = second->property("workspace").value<Workspace*>();
        QVERIFY(north != south);
        QVERIFY2(QTest::qWaitFor([&] { return south->ready(); }, 65000), qPrintable(south->failureText()));
        QVERIFY(north->ready());
        QCOMPARE(item(second->contentItem(), "connectedServer")->property("text").toString(),
                 QUrl(otherOrigin).authority());
        QCOMPARE(settings.value("site/origin").toString(), otherOrigin);
        if (lan)
            capture(second, "second-site", QUrl(otherOrigin).authority());
        QMetaObject::invokeMethod(second, "settings");
        auto* backToNorth = item(second->contentItem(), "settingsServerChoice");
        QVERIFY(backToNorth && choose(backToNorth, firstOrigin));
        QVERIFY(second->setProperty("cameraPanePreference", 0));
        QCOMPARE(first->property("cameraPanePreference").toInt(), -1);
        QPointer<Workspace> retired = south;
        QVERIFY(QMetaObject::invokeMethod(item(second->contentItem(), "switchServer"), "click"));
        QVERIFY(QTest::qWaitFor([&] { return retired.isNull(); }));
        QVERIFY(north->ready() && first->isVisible());
        QVERIFY(std::ranges::any_of(QGuiApplication::topLevelWindows(), [&](QWindow* candidate) {
            return candidate != first && candidate->property("workspace").value<Workspace*>() == north &&
                   candidate->property("cameraPanePreference").toInt() == 0;
        }));
        group.finish();
        QVERIFY(QTest::qWaitFor([&] { return !north->signedIn(); }));
        if (!lan)
            QDesktopServices::unsetUrlHandler("https");
    }
    void productWindow()
    {
        WindowGroup group({}, false);
        auto* window = group.open();
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        auto* prefs = group.engine().singletonInstance<Preferences*>("Bacuri.Vms.Client.Settings", "Preferences");
        QCOMPARE(prefs->language(), "en");
        QVERIFY(!QSettings().contains("appearance/language"));
        prefs->setLanguage("en");
        QCOMPARE(QSettings().value("appearance/language").toString(), "en");
        QCOMPARE(prefs->theme(), "system");
        QVERIFY(QTest::qWaitFor([&] { return prefs->accent() == QColor::fromRgbF(.1f, .3f, .7f); }));
        auto* tokens = group.engine().singletonInstance<QObject*>("Bacuri.Vms.Client.Ui", "Tokens");
        QVERIFY(tokens);
        QDBusInterface appearance("org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
                                  "org.bacuri.TestSettings");
        QVERIFY(appearance.isValid());
        for (bool high : {true, false}) {
            appearance.call("Set", "contrast", uint(high));
            QVERIFY(QTest::qWaitFor([&] { return prefs->highContrast() == high; }));
            for (const auto& theme : {QString("light"), QString("dark")}) {
                prefs->setTheme(theme);
                QJsonObject colors;
                const auto* meta = tokens->metaObject();
                for (int i = 0; i < meta->propertyCount(); ++i) {
                    auto property = meta->property(i);
                    if (property.metaType() == QMetaType::fromType<QColor>())
                        colors.insert(property.name(), property.read(tokens).value<QColor>().name());
                }
                QFile palette(
                    QDir(qEnvironmentVariable("BACURI_SHELL_REPORT"))
                        .filePath("palette-" + (high ? QString("contrast-") : QString()) + theme + ".json"));
                QVERIFY(palette.open(QFile::WriteOnly));
                QVERIFY(palette.write(QJsonDocument(colors).toJson()) > 0);
            }
        }
        prefs->setTheme("system");
        auto* manual = item(window->contentItem(), "manualAddress");
        QVERIFY(manual && manual->isVisible());
        capture(window, "sign-in-empty", "Enter address manually");
        manual->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(window, Qt::Key_Space);
        auto* origin = item(window->contentItem(), "origin");
        QVERIFY(origin && origin->hasActiveFocus());
        origin->setProperty("text", "http://invalid");
        QTest::keyClick(window, Qt::Key_Return);
        capture(window, "sign-in-error-en", "Enter the HTTPS address of the site.");
        prefs->setLanguage("ru");
        QCOMPARE(origin->property("text").toString(), "http://invalid");
        QCOMPARE(window->activeFocusItem(), origin);
        capture(window, "sign-in-error-ru", "Введите HTTPS-адрес площадки.");
        auto* languageGroup = item(window->contentItem(), "languageSetting");
        QVERIFY(!languageGroup);
        QVERIFY(!item(window->contentItem(), "languageSwitch"));
        auto* settings = item(window->contentItem(), "windowMenu");
        QVERIFY(settings);
        settings->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(window, Qt::Key_Space);
        auto* preferencesItem = item(window->contentItem(), "menu-settings", true);
        QVERIFY(preferencesItem);
        QTest::mouseClick(window, Qt::LeftButton, {},
                          preferencesItem->mapToScene(preferencesItem->boundingRect().center()).toPoint());
        QVERIFY(QTest::qWaitFor([&] { return window->title().startsWith("Настройки"); }));
        auto* russian = item(window->contentItem(), "languageSetting-1");
        auto* english = item(window->contentItem(), "languageSetting-0");
        QVERIFY(russian && english);
        const QHash<QString, QString> names{{"back", "Назад"},
                                            {"windowMenu", "Меню окна"},
                                            {"themeSetting-0", "Системная"},
                                            {"themeSetting-1", "Светлая"},
                                            {"themeSetting-2", "Тёмная"}};
        QSet<QUrl> icons;
        for (auto it = names.cbegin(); it != names.cend(); ++it) {
            auto* button = item(window->contentItem(), it.key());
            QVERIFY(button && button->isVisible());
            QCOMPARE(button->property("display").toInt(), int(Qt::ToolButtonIconOnly));
            const auto icon = QQmlProperty::read(button, "icon.source").toUrl();
            QVERIFY(icon.isValid() && !icon.isEmpty());
            icons.insert(icon);
            auto* accessible = QAccessible::queryAccessibleInterface(button);
            QVERIFY(accessible);
            QCOMPARE(accessible->text(QAccessible::Name), it.value());
        }
        QCOMPARE(icons.size(), names.size());
        for (auto* button : {english, russian}) {
            QVERIFY(button->isVisible());
            QCOMPARE(button->property("display").toInt(), int(Qt::ToolButtonTextOnly));
            QCOMPARE(button->property("text").toString(), button == english ? "EN" : "RU");
            auto* accessible = QAccessible::queryAccessibleInterface(button);
            QVERIFY(accessible);
            QCOMPARE(accessible->text(QAccessible::Name), button == english ? "English" : "Русский");
        }

        const auto rowBounds = [&](const QString& name, bool stacked = false) {
            auto* control = item(window->contentItem(), name);
            auto* label = item(window->contentItem(), name + "Label");
            if (!control || !label || !label->isVisible() ||
                label->property("text").toString() != control->property("label").toString() + ":")
                return QRectF{};
            const auto left = label->mapRectToScene(label->boundingRect());
            const auto right = control->mapRectToScene(control->boundingRect());
            if (left.isEmpty() || left.left() < 0 || right.right() > window->width())
                return QRectF{};
            if (stacked ? (left.bottom() > right.top() || std::abs(left.left() - right.left()) > 1)
                        : (left.right() > right.left() || std::abs(left.center().y() - right.center().y()) > 1))
                return QRectF{};
            return right;
        };
        const auto separateRows = [&] {
            const auto language = rowBounds("languageSetting");
            const auto theme = rowBounds("themeSetting");
            const auto scale = rowBounds("scaleSetting");
            return !language.isEmpty() && !theme.isEmpty() && !scale.isEmpty() &&
                   language.bottom() < theme.top() && theme.bottom() < scale.top();
        };
        QVERIFY(QTest::qWaitFor(separateRows));
        capture(window, "settings-ru-100", "Язык интерфейса");
        russian->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(window, Qt::Key_Left);
        QCOMPARE(prefs->language(), "en");
        QCOMPARE(window->activeFocusItem(), english);
        QVERIFY(QTest::qWaitFor(separateRows));
        QCOMPARE(item(window->contentItem(), "languageSettingLabel")->property("text").toString(),
                 "Interface language:");
        capture(window, "settings-en-100", "Interface language");
        QTest::keyClick(window, Qt::Key_Right);
        QCOMPARE(prefs->language(), "ru");
        QCOMPARE(window->activeFocusItem(), russian);

        QTest::keyClick(window, Qt::Key_Tab);
        QCOMPARE(window->activeFocusItem(), item(window->contentItem(), "themeSetting-0"));
        auto* dark = item(window->contentItem(), "themeSetting-2");
        QVERIFY(dark);
        QTest::mouseClick(window, Qt::LeftButton, {}, dark->mapToScene(dark->boundingRect().center()).toPoint());
        QCOMPARE(prefs->theme(), "dark");
        dark->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(window, Qt::Key_Tab);
        QCOMPARE(window->activeFocusItem(), item(window->contentItem(), "scaleSetting-0"));
        QTest::keyClick(window, Qt::Key_End);
        QCOMPARE(prefs->textScale(), 2.);
        const auto originalSize = window->size();
        window->resize(420, 820);
        auto* theme = item(window->contentItem(), "themeSetting");
        QVERIFY(theme);
        QVERIFY(QTest::qWaitFor([&] {
            return !theme->property("vertical").toBool() && !rowBounds("languageSetting", true).isEmpty() &&
                   !rowBounds("themeSetting", true).isEmpty() && !rowBounds("scaleSetting", true).isEmpty();
        }));
        capture(window, "settings-narrow-ru", "Размер текста");
        auto* disclosure = item(window->contentItem(), "shortcutDisclosure");
        QVERIFY(disclosure && !disclosure->property("checked").toBool());
        disclosure->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(window, Qt::Key_Space);
        auto* editor = item(window->contentItem(), "shortcut-sign-out");
        QVERIFY(editor && editor->isVisible());
        editor->forceActiveFocus(Qt::TabFocusReason);
        QVERIFY(QTest::qWaitFor([&] {
            const auto bounds = editor->mapRectToScene(editor->boundingRect());
            return bounds.width() > 0 && bounds.left() >= 0 && bounds.right() <= window->width() &&
                   bounds.top() >= 0 && bounds.bottom() <= window->height();
        }));
        disclosure->forceActiveFocus(Qt::BacktabFocusReason);
        QTest::keyClick(window, Qt::Key_Space);
        item(window->contentItem(), "scaleSetting-3")->forceActiveFocus(Qt::TabFocusReason);
        window->resize(originalSize);
        QVERIFY(QTest::qWaitFor([&] { return !theme->property("vertical").toBool(); }));
        QTest::keyClick(window, Qt::Key_Left);
        QCOMPARE(prefs->textScale(), 1.5);
        for (int i = 0; i < 4; ++i) {
            auto* segment = item(window->contentItem(), "scaleSetting-" + QString::number(i));
            QVERIFY(segment);
            auto* accessible = QAccessible::queryAccessibleInterface(segment);
            QVERIFY(accessible);
            QCOMPARE(segment->property("display").toInt(), int(Qt::ToolButtonTextOnly));
            QCOMPARE(accessible->role(), QAccessible::RadioButton);
            QCOMPARE(bool(accessible->state().checked), i == 2);
        }
        auto* label = dark->property("contentItem").value<QQuickItem*>();
        QVERIFY(label);
        QVERIFY(QTest::qWaitFor([&] { return label->width() >= label->implicitWidth(); }));
        capture(window, "settings-ru", "Размер текста");
        auto* back = item(window->contentItem(), "back");
        QTest::mouseClick(window, Qt::LeftButton, {}, back->mapToScene(back->boundingRect().center()).toPoint());
        QVERIFY(QTest::qWaitFor([&] { return window->title().startsWith("Вход на площадку"); }));
        QCOMPARE(window->activeFocusItem(), settings);
        QTest::keyClick(window, Qt::Key_N, Qt::ControlModifier);
        QVERIFY(QTest::qWaitFor([&] { return QGuiApplication::topLevelWindows().count() == 2; }));
        auto others = QGuiApplication::topLevelWindows();
        others.removeAll(window);
        QPointer<QWindow> second = others.first();
        QVERIFY(QTest::qWaitForWindowExposed(second));
        second->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(second));
        QTest::keyClick(second, Qt::Key_W, Qt::ControlModifier);
        QVERIFY(QTest::qWaitFor([&] { return second.isNull(); }));
        QVERIFY(window->isVisible());
    }

    void catalogAndPlayback()
    {
        WindowGroup group({}, true);
        auto* prefs = group.engine().singletonInstance<Preferences*>("Bacuri.Vms.Client.Settings", "Preferences");
        QCOMPARE(prefs->language(), "ru");
        QCOMPARE(prefs->theme(), "dark");
        QCOMPARE(prefs->textScale(), 1.5);
        prefs->setTextScale(1);
        auto* videoWindow = group.open();
        auto* formWindow = group.open();
        QVERIFY(videoWindow && formWindow);
        QVERIFY(QTest::qWaitForWindowExposed(videoWindow));
        QVERIFY(QTest::qWaitForWindowExposed(formWindow));
        formWindow->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(formWindow));
        auto* form = item(formWindow->contentItem(), "filter");
        QVERIFY(form);
        auto* results = item(formWindow->contentItem(), "pointList");
        auto* disclosure = item(formWindow->contentItem(), "filterOptions");
        auto* connection = item(formWindow->contentItem(), "filter-connection");
        auto* recording = item(formWindow->contentItem(), "filter-recording");
        auto* reset = item(formWindow->contentItem(), "filterReset");
        QVERIFY(results && disclosure && connection && recording && reset);
        QCOMPARE(results->property("count").toInt(), 3);
        QVERIFY(!connection->isVisible() && !reset->isVisible());
        disclosure->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(formWindow, Qt::Key_Space);
        selectOption(formWindow, connection, 1);
        QCOMPARE(results->property("count").toInt(), 2);
        selectOption(formWindow, recording, 2);
        QCOMPARE(results->property("count").toInt(), 1);
        capture(formWindow, "point-filters-ru", "Freight yard");
        const auto formSize = formWindow->size();
        formWindow->resize(420, 820);
        prefs->setTextScale(2);
        QVERIFY2(QTest::qWaitFor([&] {
                     const auto upper = connection->mapRectToScene(connection->boundingRect());
                     const auto lower = recording->mapRectToScene(recording->boundingRect());
                     return upper.bottom() < lower.top() && lower.left() >= 0 &&
                            lower.right() <= formWindow->width();
                 }),
                 qPrintable(QString("connection %1,%2 %3x%4 recording %5,%6 %7x%8 window %9")
                                .arg(connection->mapToScene({}).x())
                                .arg(connection->mapToScene({}).y())
                                .arg(connection->width())
                                .arg(connection->height())
                                .arg(recording->mapToScene({}).x())
                                .arg(recording->mapToScene({}).y())
                                .arg(recording->width())
                                .arg(recording->height())
                                .arg(formWindow->width())));
        capture(formWindow, "point-filters-narrow-ru", "Состояние записи");
        prefs->setTextScale(1);
        formWindow->resize(formSize);
        prefs->setLanguage("en");
        QCOMPARE(connection->property("currentValue").toString(), "online");
        QCOMPARE(recording->property("displayText").toString(), "Recording delayed");
        prefs->setLanguage("ru");
        results->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(formWindow, Qt::Key_Return);
        capture(formWindow, "filtered-point-ru", "Freight yard");
        QTest::keyClick(formWindow, Qt::Key_Escape);
        QCOMPARE(results->property("currentIndex").toInt(), 0);
        disclosure->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(formWindow, Qt::Key_Space);
        QVERIFY(!recording->isVisible());
        QCOMPARE(results->property("count").toInt(), 1);
        QTest::keyClick(formWindow, Qt::Key_F, Qt::ControlModifier);
        QCOMPARE(formWindow->activeFocusItem(), form);
        QTest::keyClick(formWindow, Qt::Key_X);
        QCOMPARE(results->property("count").toInt(), 0);
        capture(formWindow, "no-filter-results-ru", "Нет точек наблюдения, подходящих под фильтры.");
        reset->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(formWindow, Qt::Key_Space);
        QCOMPARE(formWindow->activeFocusItem(), form);
        QCOMPARE(form->property("text").toString(), "");
        QCOMPARE(results->property("count").toInt(), 3);
        form->forceActiveFocus(Qt::TabFocusReason);
        for (auto key : {Qt::Key_W, Qt::Key_E, Qt::Key_S, Qt::Key_T})
            QTest::keyClick(formWindow, key);
        QCOMPARE(form->property("text").toString(), "west");
        auto* list = item(videoWindow->contentItem(), "pointList");
        QVERIFY(list);
        videoWindow->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(videoWindow));
        list->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(videoWindow, Qt::Key_Return);
        QVERIFY(QTest::qWaitFor([&] { return videoWindow->title().startsWith("North terminal"); }));

        {
            auto stream = std::make_unique<VideoStream>(
                0, StreamOptions{qEnvironmentVariable("BACURI_SHELL_VIDEO"), "h264", DecoderChoice::software});
            stream->create();
            QVERIFY2(stream->error().isEmpty(), qPrintable(stream->error()));
            QQmlComponent media(&group.engine());
            media.setData("import QtQuick\nimport org.freedesktop.gstreamer.Qt6GLVideoItem\nGstGLQt6VideoItem { "
                          "anchors.fill: parent }",
                          {});
            std::unique_ptr<QQuickItem> surface(qobject_cast<QQuickItem*>(media.create()));
            QVERIFY2(surface, qPrintable(media.errorString()));
            surface->setParentItem(item(videoWindow->contentItem(), "mediaSurface"));
            stream->attach(surface.get(), videoWindow);
            StreamGroup playback(videoWindow, 40'000'000);
            auto& cell = playback.add(std::move(stream));
            playback.start();
            QVERIFY(QTest::qWaitFor([&] { return cell.last_pts().value_or(0) > 0; }, 10000));
            playback.seek_to_frame(100);
            QVERIFY(QTest::qWaitFor([&] { return cell.last_pts().value_or(0) >= 4'000'000'000; }, 5000));

            QDBusInterface portal("org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
                                  "org.bacuri.TestSettings");
            QVERIFY(portal.isValid());
            prefs->setTheme("system");
            auto* settings = item(formWindow->contentItem(), "windowMenu");
            QVERIFY(settings);
            formWindow->requestActivate();
            QVERIFY(QTest::qWaitForWindowActive(formWindow));
            for (const auto& language : {QString("en"), QString("ru")}) {
                const auto before = cell.last_pts().value();
                const bool russian = language == "ru";
                settings->forceActiveFocus(Qt::TabFocusReason);
                QTest::keyClick(formWindow, Qt::Key_Comma, Qt::ControlModifier);
                auto* toggle =
                    item(formWindow->contentItem(), russian ? "languageSetting-0" : "languageSetting-1");
                QVERIFY(toggle && toggle->isVisible());
                toggle->forceActiveFocus(Qt::TabFocusReason);
                QTest::keyClick(formWindow, russian ? Qt::Key_Right : Qt::Key_Left);
                QCOMPARE(prefs->language(), language);
                QCOMPARE(formWindow->activeFocusItem(),
                         item(formWindow->contentItem(), russian ? "languageSetting-1" : "languageSetting-0"));
                portal.call("Set", "color-scheme", uint(russian ? 1 : 2));
                portal.call("Set", "reduced-motion", uint(russian));
                QVERIFY(QTest::qWaitFor([&] { return prefs->dark() == russian; }));
                QVERIFY(QTest::qWaitFor([&] { return prefs->motion() == !russian; }));
                QCOMPARE(videoWindow->color(), QColor(russian ? "#1e1e1e" : "#f7f4ed"));
                QCOMPARE(formWindow->color(), videoWindow->color());
                QTest::keyClick(formWindow, Qt::Key_Escape);
                QVERIFY(form->isVisible());
                QCOMPARE(formWindow->activeFocusItem(), settings);
                QCOMPARE(form->property("text").toString(), "west");
                QVERIFY(cell.last_pts().value_or(0) >= before);
                QVERIFY(QTest::qWaitFor([&] { return cell.last_pts().value_or(0) > before; }, 1000));
                capture(videoWindow, "playback-" + language, russian ? "Тревога" : "Alarm");
                capture(formWindow, "form-" + language,
                        russian ? "Поиск по названию или ID" : "Search by name or ID");
            }

            QThreadPool::globalInstance()->waitForDone();
        }
        videoWindow->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(videoWindow));
        QTest::keyClick(videoWindow, Qt::Key_Escape);
        QVERIFY(QTest::qWaitFor([&] { return videoWindow->title().startsWith("Каталог"); }));
        QCOMPARE(list->property("currentIndex").toInt(), 0);
        QVERIFY(list->hasActiveFocus());
        auto* catalog = videoWindow->property("workspace").value<Workspace*>();
        QVERIFY(catalog);
        for (const auto& language : {QString("en"), QString("ru")}) {
            prefs->setLanguage(language);
            const QStringList expected =
                language == "ru"
                    ? QStringList{"Точки наблюдения",           "Загрузка точек",   "Нет доступных",
                                  "Служба площадки недоступна", "Точки наблюдения", "Недостаточно прав"}
                    : QStringList{"Observation points",    "Loading observation points",
                                  "No observation points", "A site service is unavailable",
                                  "Observation points",    "You do not have permission"};
            for (const auto& theme : {QString("light"), QString("dark")}) {
                prefs->setTheme(theme);
                for (int i = 0; i < expected.size(); ++i) {
                    if (i == 4) {
                        auto* retry = item(videoWindow->contentItem(), "stateAction");
                        QVERIFY(retry && retry->isVisible());
                        retry->forceActiveFocus(Qt::TabFocusReason);
                        QTest::keyClick(videoWindow, Qt::Key_Space);
                    } else {
                        selectOption(videoWindow, item(videoWindow->contentItem(), "catalogScenario"), i);
                    }
                    QCOMPARE(catalog->property("scenario").toInt(), i);
                    capture(videoWindow, language + "-" + theme + "-state-" + QString::number(i), expected[i]);
                }
            }
        }
        selectOption(videoWindow, item(videoWindow->contentItem(), "catalogScenario"), 4);
        prefs->setTextScale(2);
        videoWindow->resize(520, 700);
        capture(videoWindow, "large-text", "Восстановлено");
    }

    void displayMetrics()
    {
        WindowGroup group({}, false);
        auto* window = group.open();
        QVERIFY(window && QTest::qWaitForWindowExposed(window));
        auto* prefs = group.engine().singletonInstance<Preferences*>("Bacuri.Vms.Client.Settings", "Preferences");
        prefs->setTextScale(1);
        auto* field = item(window->contentItem(), "origin");
        QVERIFY(field);
        auto* tokens = group.engine().singletonInstance<QObject*>("Bacuri.Vms.Client.Ui", "Tokens");
        const auto font = field->property("font").value<QFont>();
        const auto dpr = window->devicePixelRatio();
        const QJsonObject metrics{{"devicePixelRatio", dpr},
                                  {"logicalDpi", window->screen()->logicalDotsPerInchY()},
                                  {"systemTextScale", prefs->systemTextScale()},
                                  {"bodyToken", tokens->property("textBody").toDouble()},
                                  {"logicalFontPixels", font.pixelSize()},
                                  {"physicalFontPixels", dpr * font.pixelSize()}};
        QFile output(QDir(qEnvironmentVariable("BACURI_SHELL_REPORT")).filePath("display-metrics.json"));
        QVERIFY(output.open(QIODevice::WriteOnly));
        QVERIFY(output.write(QJsonDocument(metrics).toJson()) > 0);
    }
    void mixedDpi()
    {
        const auto screens = QGuiApplication::screens();
        QCOMPARE(screens.size(), 2);
        WindowGroup group({}, false);
        auto* window = group.open();
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        auto* manual = item(window->contentItem(), "manualAddress");
        QVERIFY(manual && manual->isVisible());
        manual->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(window, Qt::Key_Space);
        auto* origin = item(window->contentItem(), "origin");
        QVERIFY(origin);
        origin->setProperty("text", "https://workstation.example");
        const auto before = window->devicePixelRatio();
        capture(window, "first-screen", "Site address");
        auto* target = screens[0] == window->screen() ? screens[1] : screens[0];
        auto* commands = window->findChild<WindowCommands*>("commandRegistry");
        QVERIFY(commands);
        commands->choose("screen/" + QString::number(screens.indexOf(target) + 1));
        window->setPosition(target->geometry().topLeft() + QPoint(40, 40));
        QVERIFY(QTest::qWaitFor([&] { return window->screen() == target; }));
        QVERIFY(QTest::qWaitFor([&] { return window->devicePixelRatio() != before; }));
        QCOMPARE(origin->property("text").toString(), "https://workstation.example");
        capture(window, "second-screen", "Site address");
        commands->invoke("undo");
        QVERIFY(
            QTest::qWaitFor([&] { return window->screen() != target && window->devicePixelRatio() == before; }));
        WindowGroup examples({}, true);
        auto* monitor = examples.open();
        QVERIFY(monitor && QTest::qWaitForWindowExposed(monitor));
        auto* layoutCommands = monitor->findChild<WindowCommands*>("commandRegistry");
        auto* nav = monitor->property("navigation").value<Navigation*>();
        const auto initialScreen = monitor->screen();
        QVERIFY(layoutCommands && nav);
        QVERIFY(layoutCommands->temporaryLayout({"point/north", "point/west", "point/yard"}, 2));
        QCOMPARE(monitor->screen(), screens[1]);
        QCOMPARE(nav->page(), Navigation::Layout);
        QCOMPARE(layoutCommands->layout()["data"].toMap()["points"].toList().size(), 3);
        layoutCommands->moveWall(wallScreenId(initialScreen));
        QCOMPARE(monitor->screen(), initialScreen);
        QCOMPARE(nav->page(), Navigation::Layout);
        layoutCommands->invoke("undo");
        QCOMPARE(monitor->screen(), screens[1]);
        layoutCommands->invoke("undo");
        QCOMPARE(monitor->screen(), initialScreen);
        QCOMPARE(nav->page(), Navigation::Overview);
    }
};
} // namespace

int main(int argc, char** argv)
{
    QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
    gst_init(&argc, &argv);
    QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL);
    QGuiApplication app(argc, argv);
    app.styleHints()->setCursorFlashTime(0);
    app.setOrganizationName("bacuri.vms");
    app.setApplicationName("bacuri-vms-client");
    QAccessible::setActive(true);
    ShellTest test;
    return QTest::qExec(&test, argc, argv);
}
#include "shell_test.moc"
