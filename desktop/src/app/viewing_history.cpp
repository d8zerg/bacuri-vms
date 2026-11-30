#include "app/viewing_history.hpp"
#include "app/workspace.hpp"
#include <QGuiApplication>
#include <QQuickItem>
#include <QScreen>
#include <QSettings>
#include <xcb/xcb.h>
#include <cstdlib>
#include <memory>

namespace bacuri::vms::client
{
namespace
{
template <class T> auto response(T* ptr)
{
    return std::unique_ptr<T, decltype(&std::free)>(ptr, &std::free);
}

// The X server orders siblings from bottom to top. Include siblings of the
// window manager's frame as well as popup windows above the client itself.
QRegion exposed(QQuickWindow* window)
{
    const auto screen = window->screen();
    if (!window->isExposed() || !window->isVisible() || window->visibility() == QWindow::Minimized || !screen ||
        QGuiApplication::applicationState() != Qt::ApplicationActive)
        return {};
    const auto scale = window->devicePixelRatio();
    QRegion region(QRect(QPoint(), window->size() * scale));
    const auto* native = qGuiApp->nativeInterface<QNativeInterface::QX11Application>();
    if (!native)
        return window->isActive() ? region : QRegion{};
    auto* connection = native->connection();
    const auto id = static_cast<xcb_window_t>(window->winId());
    auto child = id;
    while (child != XCB_WINDOW_NONE) {
        const auto chain = response(xcb_query_tree_reply(connection, xcb_query_tree(connection, child), nullptr));
        if (!chain)
            return {};
        if (chain->parent == XCB_WINDOW_NONE)
            break;
        const auto tree =
            response(xcb_query_tree_reply(connection, xcb_query_tree(connection, chain->parent), nullptr));
        if (!tree)
            return {};
        const auto siblings = xcb_query_tree_children(tree.get());
        bool above = false;
        for (int i = 0; i < xcb_query_tree_children_length(tree.get()); ++i) {
            const auto other = siblings[i];
            if (other == child) {
                above = true;
                continue;
            }
            if (!above)
                continue;
            const auto attrs = response(xcb_get_window_attributes_reply(
                connection, xcb_get_window_attributes(connection, other), nullptr));
            if (!attrs || attrs->map_state != XCB_MAP_STATE_VIEWABLE ||
                attrs->_class != XCB_WINDOW_CLASS_INPUT_OUTPUT)
                continue;
            const auto geometry =
                response(xcb_get_geometry_reply(connection, xcb_get_geometry(connection, other), nullptr));
            const auto xy = response(xcb_translate_coordinates_reply(
                connection, xcb_translate_coordinates(connection, other, id, 0, 0), nullptr));
            if (geometry && xy) {
                const int border = geometry->border_width;
                region -= QRect(xy->dst_x - border, xy->dst_y - border, geometry->width + 2 * border,
                                geometry->height + 2 * border);
                if (region.isEmpty())
                    return {};
            }
        }
        child = chain->parent;
    }
    return region;
}
QString historyKey(const QString& profile)
{
    return "profiles/" + profile + "/missed-events";
}
} // namespace

ViewingHistory::ViewingHistory(Workspace* site) : QObject(site), site_(site) {}

ViewingHistory::History& ViewingHistory::load(const QString& profile)
{
    if (!profiles_.contains(profile)) {
        const auto saved = QSettings().value(historyKey(profile)).toMap();
        profiles_.insert(profile, {saved.value("spans").toMap(), saved.value("reviews").toMap(), false});
    }
    return profiles_[profile];
}
qint64 ViewingHistory::begin(const QString& profile, const QString& layout, qint64 now)
{
    auto& h = load(profile);
    if (!h.reviews.contains(layout))
        reviewed(profile, layout, now);
    return h.reviews.value(layout).toLongLong();
}
void ViewingHistory::reviewed(const QString& profile, const QString& layout, qint64 until)
{
    auto& h = load(profile);
    h.reviews[layout] = std::max(until, h.reviews.value(layout).toLongLong());
    qint64 oldest = until;
    for (const auto& time : h.reviews)
        oldest = std::min(oldest, time.toLongLong());
    for (auto it = h.spans.begin(); it != h.spans.end();) {
        auto spans = it.value().toList();
        while (spans.size() >= 2 && spans[1].toLongLong() <= oldest)
            spans.remove(0, 2);
        if (spans.isEmpty())
            it = h.spans.erase(it);
        else {
            it.value() = spans;
            ++it;
        }
    }
    h.dirty = true;
    flush();
}
void ViewingHistory::flush()
{
    QSettings settings;
    for (auto it = profiles_.begin(); it != profiles_.end(); ++it) {
        if (!it->dirty)
            continue;
        settings.setValue(historyKey(it.key()), QVariantMap{{"spans", it->spans}, {"reviews", it->reviews}});
        it->dirty = false;
    }
    lastWrite_ = QDateTime::currentMSecsSinceEpoch();
}
void ViewingHistory::setPaused(bool value)
{
    if (paused_ == value)
        return;
    paused_ = value;
    samples_.clear();
    flush();
    emit pausedChanged();
}
void ViewingHistory::reset()
{
    flush();
    samples_.clear();
    profiles_.clear();
    setPaused(false);
}
bool ViewingHistory::seen(const QString& profile, const QString& point, qint64 at) const
{
    const auto spans = profiles_.value(profile).spans.value(point).toList();
    // Pairs are ordered half-open UTC intervals. upper_bound handles both endpoints.
    return (std::upper_bound(spans.cbegin(), spans.cend(), at,
                             [](qint64 t, const QVariant& v) { return t < v.toLongLong(); }) -
            spans.cbegin()) %
               2 !=
           0;
}
void ViewingHistory::sample(QQuickWindow* window, const QVariantList& surfaces, const QVariantList& obstructions)
{
    if (!window || !site_->ready() || profiles_.isEmpty() || paused_)
        return;
    const auto now = QDateTime::currentMSecsSinceEpoch();
    if (!windows_.contains(window)) {
        windows_.insert(window);
        connect(window, &QObject::destroyed, this, [this, window] {
            samples_.remove(window);
            windows_.remove(window);
        });
    }
    auto& prev = samples_[window];
    QSet<QString> visible;
    auto region = surfaces.isEmpty() ? QRegion{} : exposed(window);
    const auto scale = window->devicePixelRatio();
    for (const auto& value : obstructions) {
        auto* item = value.value<QQuickItem*>();
        if (!item || !item->isVisible() || item->window() != window)
            continue;
        const auto rect = item->mapRectToScene(item->boundingRect());
        region -= QRectF(rect.topLeft() * scale, rect.size() * scale).toAlignedRect();
    }
    QRegion screens;
    for (auto* screen : QGuiApplication::screens())
        screens += screen->geometry();
    for (const auto& surface : surfaces) {
        auto* item = surface.value<QQuickItem*>();
        if (!item || !item->isVisible() || item->window() != window || region.isEmpty())
            continue;
        const auto rect = item->mapRectToScene(item->boundingRect());
        if (rect.isEmpty())
            continue;
        const auto pixels = QRectF(rect.topLeft() * scale, rect.size() * scale).toAlignedRect();
        if (!(QRegion(pixels) - region).isEmpty())
            continue;
        if (!(QRegion(rect.toAlignedRect().translated(window->mapToGlobal(QPoint()))) - screens).isEmpty())
            continue;
        bool clipped = false;
        for (auto* parent = item->parentItem(); parent; parent = parent->parentItem())
            if (parent->clip() && !parent->mapRectToScene(parent->boundingRect()).contains(rect)) {
                clipped = true;
                break;
            }
        if (clipped)
            continue;
        const auto point = item->property("watchPoint").toString();
        if (point.isEmpty() || !site_->point(point).value("id").isValid())
            continue;
        visible.insert(point);
        const auto profile = site_->profile(point);
        if (!prev.points.contains(point) || prev.time >= now || now - prev.time > 1500 ||
            !profiles_.contains(profile))
            continue;
        auto& h = profiles_[profile];
        auto spans = h.spans.value(point).toList();
        if (spans.size() >= 2 && spans.last().toLongLong() >= prev.time)
            spans.last() = now;
        else
            spans << prev.time << now;
        h.spans[point] = spans;
        h.dirty = true;
    }
    if (!prev.points.isEmpty() && visible != prev.points)
        flush();
    prev = {now, visible};
    if (now - lastWrite_ >= 5000)
        flush();
}
} // namespace bacuri::vms::client
