#pragma once

#include <QQuickFramebufferObject>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

#include <functional>
#include <memory>
#include <string>
#include <mutex>
#include <vector>

namespace QMapLibre
{
class Map;
}

namespace bacuri::vms::client
{
// A MapLibre map drawn into an OpenGL framebuffer of the Qt Quick scene graph. The map object
// lives on the GUI thread, its renderer on the render thread of the window.
class MapView : public QQuickFramebufferObject
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QString styleJson READ styleJson WRITE setStyleJson NOTIFY styleChanged)
    Q_PROPERTY(int projectionRevision READ projectionRevision NOTIFY projectionChanged)
    Q_PROPERTY(QString styleUrl READ styleUrl WRITE setStyleUrl NOTIFY styleUrlChanged)
    Q_PROPERTY(double latitude MEMBER latitude_ WRITE setLatitude)
    Q_PROPERTY(double longitude MEMBER longitude_ WRITE setLongitude)
    Q_PROPERTY(double zoom MEMBER zoom_ WRITE setZoom)
    Q_PROPERTY(double bearing MEMBER bearing_ WRITE setBearing)

  public:
    explicit MapView(QQuickItem* parent = nullptr);
    // Rewrites the resource URLs of maps created afterwards, such as site URLs to the local gateway.
    static void set_resource_transform(std::function<std::string(const std::string&)> transform);
    ~MapView() override;

    Renderer* createRenderer() const override;

    QString styleUrl() const
    {
        return style_url_;
    }
    void setStyleUrl(const QString& url);
    QString styleJson() const
    {
        return styleJson_;
    }
    void setStyleJson(const QString& style);
    int projectionRevision() const
    {
        return projectionRevision_;
    }
    Q_INVOKABLE QPointF unproject(const QPointF& pixel) const;
    Q_INVOKABLE QPointF project(double longitude, double latitude) const;
    Q_INVOKABLE void pan(double dx, double dy);
    void geometryChange(const QRectF& now, const QRectF& previous) override;
    void setLatitude(double value);
    void setLongitude(double value);
    void setZoom(double value);
    void setBearing(double value);

    // Render count and render time of the map in milliseconds.
    Q_INVOKABLE QVariantMap statistics() const;

    struct Metrics {
        std::mutex mutex;
        std::vector<double> renders;
    };
    std::shared_ptr<Metrics> metrics() const
    {
        return metrics_;
    }
    std::shared_ptr<QMapLibre::Map> map() const
    {
        return map_;
    }

  signals:
    void styleUrlChanged();
    void styleChanged();
    void projectionChanged();

  private:
    void apply_camera();

    std::shared_ptr<QMapLibre::Map> map_;
    std::shared_ptr<Metrics> metrics_{std::make_shared<Metrics>()};
    QString styleJson_;
    int projectionRevision_{};
    QString style_url_;
    double latitude_{};
    double longitude_{};
    double zoom_{14};
    double bearing_{};
};
} // namespace bacuri::vms::client
