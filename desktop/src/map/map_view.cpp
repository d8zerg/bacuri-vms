#include "map/map_view.hpp"

#include <QGuiApplication>
#include <QMapLibre/Map>
#include <QMapLibre/Settings>
#include <QOpenGLFramebufferObject>
#include <QQuickWindow>
#include <QScreen>

#include <chrono>

namespace bacuri::vms::client
{
namespace
{
std::function<std::string(const std::string&)>& resource_transform()
{
    static std::function<std::string(const std::string&)> transform;
    return transform;
}

class MapRenderer : public QQuickFramebufferObject::Renderer
{
  public:
    explicit MapRenderer(MapView* item)
        : map_(item->map()), metrics_(item->styleUrl().isEmpty() ? nullptr : item->metrics())
    {
        map_->createRenderer();
    }
    MapRenderer(const MapRenderer&) = delete;
    MapRenderer& operator=(const MapRenderer&) = delete;
    ~MapRenderer() override
    {
        map_->destroyRenderer();
    }

    QOpenGLFramebufferObject* createFramebufferObject(const QSize& size) override
    {
        QOpenGLFramebufferObjectFormat format;
        format.setAttachment(QOpenGLFramebufferObject::CombinedDepthStencil);
        return new QOpenGLFramebufferObject(size, format);
    }

    void synchronize(QQuickFramebufferObject* item) override
    {
        const auto ratio = item->window() != nullptr ? item->window()->effectiveDevicePixelRatio() : 1.0;
        size_ = (item->size() * ratio).toSize();
    }

    void render() override
    {
        const auto started = std::chrono::steady_clock::now();
        map_->setOpenGLFramebufferObject(framebufferObject()->handle(), size_);
        map_->render();
        if (metrics_) {
            std::scoped_lock lock(metrics_->mutex);
            metrics_->renders.push_back(
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
        }
    }

  private:
    std::shared_ptr<QMapLibre::Map> map_;
    std::shared_ptr<MapView::Metrics> metrics_;
    QSize size_;
};
} // namespace

MapView::MapView(QQuickItem* parent) : QQuickFramebufferObject{parent}
{
    QMapLibre::Settings settings;
    if (resource_transform())
        settings.setResourceTransform(resource_transform());
    settings.setCacheDatabasePath(QStringLiteral(":memory:"));
    const auto ratio =
        QGuiApplication::primaryScreen() != nullptr ? QGuiApplication::primaryScreen()->devicePixelRatio() : 1.0;
    map_ = std::shared_ptr<QMapLibre::Map>(new QMapLibre::Map(nullptr, settings, QSize{256, 256}, ratio),
                                           [](QMapLibre::Map* map) { map->deleteLater(); });
    connect(map_.get(), &QMapLibre::Map::needsRendering, this, &QQuickItem::update);
    setMirrorVertically(true);
}

MapView::~MapView() = default;

void MapView::set_resource_transform(std::function<std::string(const std::string&)> transform)
{
    resource_transform() = std::move(transform);
}

QQuickFramebufferObject::Renderer* MapView::createRenderer() const
{
    return new MapRenderer(const_cast<MapView*>(this));
}

void MapView::setStyleUrl(const QString& url)
{
    if (url == style_url_)
        return;
    style_url_ = url;
    map_->setStyleUrl(url);
    apply_camera();
    emit styleUrlChanged();
}

void MapView::setLatitude(double value)
{
    latitude_ = value;
    apply_camera();
}

void MapView::setLongitude(double value)
{
    longitude_ = value;
    apply_camera();
}

void MapView::setZoom(double value)
{
    zoom_ = value;
    apply_camera();
}

void MapView::setBearing(double value)
{
    bearing_ = value;
    map_->setBearing(value);
    update();
}

void MapView::apply_camera()
{
    map_->setCoordinateZoom(QMapLibre::Coordinate{latitude_, longitude_}, zoom_);
    ++projectionRevision_;
    emit projectionChanged();
    update();
}

void MapView::setStyleJson(const QString& style)
{
    if (styleJson_ == style || style.isEmpty())
        return;
    styleJson_ = style;
    map_->setStyleJson(style);
    apply_camera();
    emit styleChanged();
}
void MapView::geometryChange(const QRectF& now, const QRectF& previous)
{
    QQuickFramebufferObject::geometryChange(now, previous);
    if (map_ && now.size() != previous.size() && !now.isEmpty()) {
        map_->resize(now.size().toSize());
        ++projectionRevision_;
        emit projectionChanged();
    }
}
QPointF MapView::unproject(const QPointF& pixel) const
{
    const auto [latitude, longitude] = map_->coordinateForPixel(pixel);
    return {longitude, latitude};
}

QPointF MapView::project(double longitude, double latitude) const
{
    return map_->pixelForCoordinate({latitude, longitude});
}
void MapView::pan(double dx, double dy)
{
    map_->moveBy({dx, dy});
    const auto coordinate = map_->coordinate();
    latitude_ = coordinate.first;
    longitude_ = coordinate.second;
    ++projectionRevision_;
    emit projectionChanged();
    update();
}

QVariantMap MapView::statistics() const
{
    std::scoped_lock lock{metrics_->mutex};
    QVariantList values;
    for (const auto value : metrics_->renders)
        values.append(value);
    return {{"renders", static_cast<qlonglong>(metrics_->renders.size())}, {"render_ms", values}};
}
} // namespace bacuri::vms::client
