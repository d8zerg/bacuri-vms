#include "app/wall_layout.hpp"
#include "diagnostics/frame_stats.hpp"
#include <QCryptographicHash>
#include <QSettings>
#include <QGuiApplication>
#include <QScreen>
#include <QQuickWindow>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <mutex>

namespace bacuri::vms::client
{
struct WallLayout::Metrics {
    std::mutex mutex;
    std::chrono::steady_clock::time_point began;
    std::array<double, 512> renders{};
    size_t frame{};
};

WallLayout::WallLayout(QObject* parent) : QObject(parent), metrics_(std::make_shared<Metrics>()) {}

void WallLayout::measure(QQuickWindow* window)
{
    disconnect(renderStart_);
    disconnect(renderEnd_);
    if (!window)
        return;
    renderStart_ = connect(
        window, &QQuickWindow::beforeRendering, this,
        [metrics = metrics_] {
            std::scoped_lock lock(metrics->mutex);
            metrics->began = std::chrono::steady_clock::now();
        },
        Qt::DirectConnection);
    renderEnd_ = connect(
        window, &QQuickWindow::afterRendering, this,
        [metrics = metrics_] {
            const auto end = std::chrono::steady_clock::now();
            std::scoped_lock lock(metrics->mutex);
            if (metrics->began.time_since_epoch().count() > 0)
                metrics->renders[metrics->frame++ % metrics->renders.size()] =
                    std::chrono::duration<double, std::milli>(end - metrics->began).count();
        },
        Qt::DirectConnection);
}

QVariantMap WallLayout::renderReport() const
{
    std::scoped_lock lock(metrics_->mutex);
    const auto count = std::min(metrics_->renders.size(), metrics_->frame);
    const auto times = distribution(
        std::vector<double>(metrics_->renders.begin(), metrics_->renders.begin() + std::ptrdiff_t(count)));
    return {
        {"frames", qulonglong(times.count)}, {"p95_ms", times.p95}, {"p99_ms", times.p99}, {"max_ms", times.max}};
}

QString wallScreenId(const QScreen* screen)
{
    if (!screen)
        return {};
    if (screen->serialNumber().isEmpty())
        return screen->name();
    return screen->manufacturer() + "/" + screen->model() + "/" + screen->serialNumber();
}

QScreen* wallScreen(const QString& id)
{
    const auto screens = QGuiApplication::screens();
    for (auto* screen : screens)
        if (!id.isEmpty() && wallScreenId(screen) == id)
            return screen;
    return QGuiApplication::primaryScreen();
}

void WallLayout::configure(const QString& profile, const QString& layout, const QVariantList& points, int minimum)
{
    QStringList next;
    for (const auto& point : points)
        next.push_back(point.toString());
    while (next.size() < std::min(minimum, 16))
        next.append(QString{});
    next.resize(std::min<qsizetype>(next.size(), 16));
    const auto key = profile.isEmpty() || layout.isEmpty() || layout == "temporary"
                         ? QString{}
                         : QStringLiteral("profiles/") + profile + "/wall/" +
                               QString::fromLatin1(
                                   QCryptographicHash::hash(layout.toUtf8(), QCryptographicHash::Sha256).toHex());
    if (next == cameras_ && key == settingsKey_)
        return;
    if (key != settingsKey_) {
        settingsKey_ = key;
        QSettings settings;
        adaptive_ = !key.isEmpty() && settings.value(key + "/adaptive").toBool();
        alarmSlot_ = !key.isEmpty() && settings.value(key + "/alarm-slot").toBool();
        ratios_.clear();
        if (!key.isEmpty()) {
            const auto ratios = settings.value(key + "/proportions").toMap();
            for (auto it = ratios.begin(); it != ratios.end(); ++it) {
                const auto ratio = it.value().toDouble();
                if (std::isfinite(ratio) && ratio >= 0.2 && ratio <= 8)
                    ratios_[it.key()] = ratio;
            }
        }
    }
    cameras_ = std::move(next);
    if (cameras_.size() == 16)
        alarmSlot_ = false;
    expanded_ = -1;
    emit changed();
}

void WallLayout::observeSize(const QString& point, const QSize& size)
{
    if (point.isEmpty() || !cameras_.contains(point) || ratios_.contains(point) || size.isEmpty())
        return;
    ratios_[point] = std::clamp(double(size.width()) / size.height(), 0.2, 8.0);
    if (!settingsKey_.isEmpty()) {
        QVariantMap saved;
        for (auto it = ratios_.begin(); it != ratios_.end(); ++it)
            saved[it.key()] = it.value();
        QSettings().setValue(settingsKey_ + "/proportions", saved);
    }
    if (adaptive_)
        emit changed();
}

void WallLayout::setAdaptive(bool enabled)
{
    if (enabled == adaptive_)
        return;
    adaptive_ = enabled;
    if (!settingsKey_.isEmpty())
        QSettings().setValue(settingsKey_ + "/adaptive", enabled);
    emit changed();
}

void WallLayout::setAlarmSlot(bool enabled)
{
    if (enabled == alarmSlot_ || (enabled && cameras_.size() >= 16))
        return;
    alarmSlot_ = enabled;
    if (!settingsKey_.isEmpty())
        QSettings().setValue(settingsKey_ + "/alarm-slot", enabled);
    if (expanded_ >= count())
        expanded_ = -1;
    emit changed();
}

void WallLayout::setExpanded(int index)
{
    if (index < -1 || index >= count() || index == expanded_)
        return;
    expanded_ = index;
    emit changed();
}

QList<double> WallLayout::proportions() const
{
    QList<double> result;
    for (const auto& camera : cameras_)
        result.append(ratios_.value(camera, 16.0 / 9.0));
    if (alarmSlot_)
        result.append(16.0 / 9.0);
    return result;
}

QVariantList WallLayout::geometry(const QSizeF& area, qreal spacing) const
{
    const auto cells = count();
    QVariantList result;
    if (cells == 0 || area.isEmpty())
        return result;
    if (expanded_ >= 0 && cells > 1) {
        const auto stripHeight = area.height() * 0.22;
        const auto width = std::max(0.0, (area.width() - spacing * (cells - 2)) / (cells - 1));
        qreal x = 0;
        for (int i = 0; i < cells; ++i)
            if (i == expanded_)
                result.append(QRectF(0, 0, area.width(), std::max(0.0, area.height() - stripHeight - spacing)));
            else {
                result.append(QRectF(x, area.height() - stripHeight, width, stripHeight));
                x += width + spacing;
            }
        return result;
    }
    const auto columns = int(std::ceil(std::sqrt(cells)));
    const auto rows = (cells + columns - 1) / columns;
    const auto usableWidth = std::max(0.0, area.width() - spacing * (columns - 1));
    const auto usableHeight = std::max(0.0, area.height() - spacing * (rows - 1));
    if (!adaptive_) {
        const auto width = usableWidth / columns, height = usableHeight / rows;
        for (int index = 0; index < cells; ++index)
            result.append(QRectF((index % columns) * (width + spacing), (index / columns) * (height + spacing),
                                 width, height));
        return result;
    }

    // Choose the row capacity that displays the largest picture area while preserving camera order.
    const auto ratios = proportions();
    double best = -1;
    for (int capacity = 1; capacity <= cells; ++capacity) {
        const auto rowCount = (cells + capacity - 1) / capacity;
        QList<double> sums(rowCount, 0.);
        for (int index = 0; index < cells; ++index)
            sums[index / capacity] += ratios[index];
        double heightWeights = 0;
        for (const auto sum : sums)
            heightWeights += 1 / sum;
        const auto availHeight = std::max(0.0, area.height() - spacing * (rowCount - 1));
        QVariantList candidate;
        double score = 0;
        qreal y = 0;
        for (int row = 0; row < rowCount; ++row) {
            const auto height = availHeight / (sums[row] * heightWeights);
            const auto first = row * capacity, last = std::min(cells, first + capacity);
            const auto rowWidth = std::max(0.0, area.width() - spacing * (last - first - 1));
            qreal x = 0;
            for (int index = first; index < last; ++index) {
                const auto width = rowWidth * ratios[index] / sums[row];
                const auto visibleHeight = std::min(height, width / ratios[index]);
                score += visibleHeight * visibleHeight * ratios[index];
                candidate.append(QRectF(x, y, width, height));
                x += width + spacing;
            }
            y += height + spacing;
        }
        if (score > best) {
            best = score;
            result = std::move(candidate);
        }
    }
    return result;
}
} // namespace bacuri::vms::client
