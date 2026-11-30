#include "app/navigation.hpp"
#include "app/window_group.hpp"
#include "archive/archive_player.hpp"
#include "archive/investigation.hpp"
#include "settings/preferences.hpp"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQuickItem>
#include <QTest>
#include <algorithm>

using namespace bacuri::vms::client;

namespace
{
QQuickItem* visual(QQuickItem* parent, const QString& name)
{
    if (parent->objectName() == name)
        return parent;
    for (auto* child : parent->childItems())
        if (auto* found = visual(child, name))
            return found;
    return nullptr;
}

struct Camera {
    QString id;
    QColor color;
    QPointer<ArchivePlayer> player;

    int ordinal(const QImage& screen, qreal scale) const
    {
        if (!player || !player->hasPicture())
            return -1;
        const QRectF area = player->mapRectToScene(player->boundingRect());
        const QSizeF video = QSizeF(320, 240).scaled(area.size(), Qt::KeepAspectRatio);
        const auto pixel = [&](double x, double y) {
            const auto p = (area.center() + QPointF((x - .5) * video.width(), (y - .5) * video.height())) * scale;
            return screen.pixelColor(p.toPoint());
        };
        const auto identity = pixel(.5, .75);
        if (std::max({std::abs(identity.red() - color.red()), std::abs(identity.blue() - color.blue()),
                      std::abs(identity.green() - color.green())}) > 55)
            return -1;
        int frame = 0;
        for (int bit = 0; bit < 10; ++bit) {
            const int value = pixel((bit + .5) / 10, .25).red();
            if (value > 190)
                frame |= 1 << bit;
            else if (value > 65)
                return -1;
        }
        return frame;
    }
};
} // namespace

void checkFourCameraArchive()
{
    const QDir shared(qEnvironmentVariable("BACURI_COMMISSION_RUNTIME"));
    const QDir report(qEnvironmentVariable("BACURI_SHELL_REPORT"));
    QFile references(shared.filePath("references"));
    QVERIFY(references.open(QIODevice::ReadOnly));
    const auto reference = QJsonDocument::fromJson(references.readAll()).object();
    const auto origin = QDateTime::fromString(reference["origin"].toString(), Qt::ISODateWithMs);
    const auto stamp = [&](int ms) { return origin.addMSecs(ms).toString(Qt::ISODateWithMs); };
    const qint64 base = origin.toMSecsSinceEpoch();
    QStringList points;
    QList<Camera> cameras;
    for (const auto& entry : reference["points"].toArray()) {
        const auto point = entry.toObject();
        points << point["id"].toString();
        cameras.append({points.last(), QColor(point["color"].toString()), {}});
    }
    QVERIFY(origin.isValid());
    QCOMPARE(points.size(), 4);
    const QString address = "https://localhost:8443";
    WindowGroup group({QUrl(address), shared.filePath("site.crt"), "tests/desktop/hand-over-url", 45}, false);
    auto* window = group.open();
    QVERIFY(window && QTest::qWaitForWindowExposed(window));
    group.engine().singletonInstance<Preferences*>("Bacuri.Vms.Client.Settings", "Preferences")->setLanguage("ru");
    window->showMaximized();
    auto* workspace = window->property("workspace").value<Workspace*>();
    auto* nav = window->property("navigation").value<Navigation*>();
    QVERIFY(workspace && nav);
    workspace->signIn(address);
    QVERIFY2(QTest::qWaitFor([&] { return workspace->ready() && !workspace->point(points.last()).isEmpty(); }, 30000),
             qPrintable(workspace->failureText()));
    window->setProperty("investigationPoints", points);
    window->setProperty("investigationTime", stamp(440));
    const QString from = stamp(80), end = stamp(19920);
    window->setProperty("investigationInterval", QVariantMap{{"start", from}, {"end", end}});
    nav->push(Navigation::Investigation, {}, {{"id", "back"}, {"role", "control"}});
    const auto find = [&](const QString& name) { return visual(window->contentItem(), name); };
    QTRY_VERIFY(find("investigationSearch"));
    auto* clock = window->findChild<InvestigationClock*>();
    QVERIFY(clock);
    auto* page = clock->parent();
    auto* menu = page->findChild<QObject*>("investigationCameraMenu");
    QVERIFY(menu);
    QTRY_COMPARE(menu->property("count").toInt(), points.size());
    for (int i = 0; i < points.size(); ++i) {
        QQuickItem* option{};
        QVERIFY(QMetaObject::invokeMethod(menu, "itemAt", Q_RETURN_ARG(QQuickItem*, option), Q_ARG(int, i)));
        QVERIFY(option && option->property("checked").toBool());
        QVERIFY(!option->property("text").toString().isEmpty());
    }
    const auto cell = [&](const Camera& camera) { return find("investigationCell-" + camera.id); };
    const auto label = [&](const Camera& camera, const QString& name) {
        auto* target = visual(cell(camera), name);
        return target && target->isVisible() ? target->property("text").toString() : QString{};
    };
    const auto trCell = [](const char* message) { return QCoreApplication::translate("InvestigationCell", message); };
    const auto frames = [&](int count) {
        const auto screen = window->grabWindow();
        QList<int> result;
        for (int i = 0; i < count; ++i)
            result << cameras[i].ordinal(screen, window->devicePixelRatio());
        return result;
    };
    QList<int> observed;
    const auto at = [&](int ms, int count = 4) {
        return QTest::qWaitFor([&] {
            for (int i = 0; i < count; ++i) {
                auto& camera = cameras[i];
                if (!camera.player && cell(camera))
                    camera.player = cell(camera)->findChild<ArchivePlayer*>();
                if (!camera.player || camera.player->playbackState() != ArchivePlayer::Paused ||
                    camera.player->position().toMSecsSinceEpoch() != base + ms)
                    return false;
            }
            observed = frames(count);
            return observed == QList<int>(count, ms / 40);
        }, 7000);
    };
    const auto detail = [&] {
        QStringList detail;
        for (const auto& camera : cameras)
            detail << (camera.player ? QString("%1 @%2 %3").arg(camera.player->playbackState())
                         .arg(camera.player->position().toMSecsSinceEpoch() - base).arg(camera.player->failure()) : "missing");
        return QString("%1; visible %2").arg(detail.join(", "), QString::fromUtf8(QJsonDocument(
                       QJsonArray::fromVariantList(QVariant::fromValue(observed).toList())).toJson(QJsonDocument::Compact)));
    };
    QVERIFY2(at(440), qPrintable(detail()));
    QJsonArray seeks;
    for (int trial = 0; trial < 12; ++trial) {
        const int departure = trial % 2 ? 8640 : 440;
        const int target = trial % 2 ? 440 : 8640;
        QVERIFY(page->setProperty("initialTime", stamp(departure)));
        QVERIFY(QMetaObject::invokeMethod(find("investigationSearch"), "click"));
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        for (auto& camera : cameras)
            camera.player.clear();
        QVERIFY2(at(departure), qPrintable(detail()));
        QJsonObject pair{{"from_ms", departure}, {"to_ms", target}};
        for (const auto mode : {"cold_ms", "warm_ms"}) {
            QElapsedTimer timer;
            timer.start();
            clock->seek(base + target);
            QVERIFY2(at(target), qPrintable(detail()));
            pair[mode] = timer.nsecsElapsed() / 1.e6;
            clock->seek(base + departure);
            QVERIFY2(at(departure), qPrintable(detail()));
        }
        seeks.append(pair);
    }
    for (const int target : {3960, 4040, 3960, 7960, 8040}) {
        clock->seek(base + target);
        QVERIFY2(at(target), qPrintable(detail()));
    }
    QVERIFY(label(cameras[2], "archiveClockQuality").contains(trCell("Reception time")));
    QVERIFY(label(cameras[2], "archiveClockQuality").contains(trCell("Time uncertainty unknown")));
    QVERIFY(window->grabWindow().save(report.filePath("four-camera-archive.png")));
    clock->seek(base + 440);
    QVERIFY2(at(440), qPrintable(detail()));
    clock->setPlaying(true);
    QJsonArray samples;
    const auto sample = [&](int count, QJsonArray& series) {
        const auto before = clock->position() - base;
        const auto visible = frames(count);
        const auto [low, high] = std::minmax_element(visible.begin(), visible.end());
        QJsonArray ordinals;
        for (int frame : visible)
            ordinals.append(frame);
        const auto referenceFrame = before / 40;
        const auto utcError = std::max(std::abs(*low - referenceFrame), std::abs(*high - referenceFrame));
        series.append(QJsonObject{{"utc_frame_error_ms", utcError * 40}, {"capture_start_ms", before}, {"capture_end_ms", clock->position() - base}, {"frames", ordinals},
                                  {"spread_ms", (*high - *low) * 40}});
    };
    QTRY_VERIFY(clock->position() >= base + 900);
    for (int i = 0; i < 30; ++i) {
        sample(4, samples);
        QTest::qWait(41);
    }
    clock->seek(base + 12560);
    QVERIFY2(at(12560, 3), qPrintable(detail()));
    QVERIFY(cell(cameras[3]));
    QTRY_COMPARE(cameras[3].player->playbackState(), ArchivePlayer::Closed);
    QVERIFY(!cameras[3].player->hasPicture());
    QCOMPARE(label(cameras[3], "archiveCellStatus"), trCell("No recording"));
    QVERIFY(window->grabWindow().save(report.filePath("four-camera-gap.png")));
    QVERIFY(QFile(shared.filePath("arm-delay")).open(QIODevice::WriteOnly));
    QTRY_VERIFY(QFile::exists(shared.filePath("delay-armed")));
    clock->setPlaying(true);
    QTRY_VERIFY(clock->position() >= base + 13200);
    QJsonArray gap;
    for (int i = 0; i < 6; ++i) {
        QCOMPARE(cameras[3].player->playbackState(), ArchivePlayer::Closed);
        sample(3, gap);
        QTest::qWait(60);
    }
    QTRY_VERIFY(clock->position() >= base + 16240);
    QJsonArray delayed;
    for (int i = 0; i < 6; ++i) {
        QCOMPARE(cameras[3].player->playbackState(), ArchivePlayer::Loading);
        sample(3, delayed);
        QTest::qWait(60);
    }
    QCOMPARE(label(cameras[3], "archiveCellStatus"), trCell("Video delayed"));
    QVERIFY(window->grabWindow().save(report.filePath("four-camera-delay.png")));
    const auto releaseAt = clock->position() - base;
    QElapsedTimer recovery;
    recovery.start();
    QVERIFY(QFile(shared.filePath("release-delay")).open(QIODevice::WriteOnly));
    QTRY_VERIFY2(cameras[3].player->playbackState() == ArchivePlayer::Playing,
                 qPrintable(QString("Released at %1 ms, clock at %2 ms, waited %3 ms. %4")
                     .arg(releaseAt).arg(clock->position() - base).arg(recovery.elapsed()).arg(detail())));
    QVERIFY(QTest::qWaitFor([&] {
        const auto visible = frames(4);
        const auto [low, high] = std::minmax_element(visible.begin(), visible.end());
        return *low >= 400 && *high - *low <= 1;
    }));
    const auto recoveryMs = recovery.elapsed();
    clock->seek(base + 19880);
    QVERIFY2(at(19880), qPrintable(detail()));

    QFile raw(report.filePath("four-camera-metrics.json"));
    QVERIFY(raw.open(QIODevice::WriteOnly));
    raw.write(QJsonDocument(QJsonObject{{"paired_seeks", seeks}, {"playback", samples},
                                        {"single_camera_gap", gap}, {"single_camera_delay", delayed},
                                        {"delayed_session_release_ms", releaseAt}, {"recovery_ms", recoveryMs}}).toJson());
    raw.close();
    for (const auto& series : {samples, gap, delayed}) {
        for (const auto& entry : series) {
            const auto row = entry.toObject();
            QVERIFY2(!row["frames"].toArray().contains(-1) && row["spread_ms"].toInt() <= 40 &&
                         row["utc_frame_error_ms"].toInt() <= 40,
                     qPrintable(QString::fromUtf8(QJsonDocument(row).toJson(QJsonDocument::Compact))));
        }
    }
    for (const auto& series : {gap, delayed}) {
        QList<int> previous(3, -1);
        for (const auto& entry : series) {
            const auto ordinals = entry.toObject()["frames"].toArray();
            for (int i = 0; i < 3; ++i) {
                const int current = ordinals.at(i).toInt();
                QVERIFY2(current > previous[i], qPrintable(QString::fromUtf8(QJsonDocument(ordinals).toJson())));
                previous[i] = current;
            }
        }
    }

    // A session restricted to the selection may omit its partial first and last blocks.
    auto* restricted = cameras.first().player.data();
    for (const int outside : {880, 8400}) {
        restricted->openSynchronized(workspace, points.first(), {{"start", stamp(800)}, {"end", stamp(9400)}},
                                     base + outside, 1, false, false);
        QTRY_COMPARE(restricted->playbackState(), ArchivePlayer::Finished);
        QVERIFY(!restricted->hasPicture() && !restricted->failure().isEmpty());
        restricted->synchronize(base + 4560, 1, false, true, false);
        QVERIFY2(at(4560, 1), qPrintable(detail()));
    }
    restricted->synchronize(base + 8400, 1, false, true, false);
    QCOMPARE(restricted->playbackState(), ArchivePlayer::Finished);
    QVERIFY(!restricted->hasPicture());

    auto* queue = workspace->exports();
    queue->setPaused(true);
    auto* folder = window->findChild<QObject*>("groupExportFolder");
    QVERIFY(folder && find("investigationExportGroup"));
    QVERIFY(QMetaObject::invokeMethod(find("investigationExportGroup"), "click"));
    QTRY_VERIFY(folder->property("visible").toBool());
    QVERIFY(folder->setProperty("selectedFolder", QUrl::fromLocalFile(shared.path())));
    QVERIFY(QMetaObject::invokeMethod(folder, "accept"));
    QTRY_COMPARE(queue->rows().size(), 4);
    QSet<QString> submitted;
    for (const auto& value : queue->rows()) {
        const auto row = value.toMap();
        QCOMPARE(row.value("start").toString(), from);
        QCOMPARE(row.value("end").toString(), end);
        submitted.insert(row.value("point").toString());
    }
    QSet<QString> expected;
    for (const auto& point : points)
        expected.insert(workspace->point(point).value("name").toString());
    QCOMPARE(submitted, expected);
    auto* pauseQueue = find("exportQueuePause");
    QVERIFY(pauseQueue && pauseQueue->isVisible());
    QTest::keyClick(window, Qt::Key_Escape);
    QTRY_VERIFY(!pauseQueue->isVisible());
    clock->seek(base + 4560);
    QVERIFY2(at(4560), qPrintable(detail()));

    window->showNormal();
    window->resize(480, 600);
    const auto onScreen = [&](const QString& name) {
        auto* control = find(name);
        return control && control->isVisible() &&
               QRectF(QPointF{}, window->size()).contains(control->mapRectToScene(control->boundingRect()));
    };
    QTRY_VERIFY(onScreen("investigationToggleFilters"));
    auto* toggle = find("investigationToggleFilters");
    const auto toggleAt = [&] {
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                          toggle->mapToScene(toggle->boundingRect().center()).toPoint());
    };
    if (page->property("filtersExpanded").toBool())
        toggleAt();
    QTRY_VERIFY(!find("investigationStart")->isVisible());
    QTRY_VERIFY(onScreen("investigationExportGroup") && onScreen("investigationCasesButton") &&
                onScreen("investigationTimeline"));
    QVERIFY(window->grabWindow().save(report.filePath("four-camera-compact.png")));
    toggleAt();
    QTRY_VERIFY(find("investigationStart")->isVisible() && onScreen("investigationExportGroup"));
    window->close();
    group.finish();
}
