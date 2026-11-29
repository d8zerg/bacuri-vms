#pragma once
#include "site/site_access.hpp"
#include "site/site_proxy.hpp"
#include <QPointer>
#include <QTimer>
#include <memory>

namespace bacuri::vms::client
{
class MapScene : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList surfaces READ surfaces NOTIFY changed FINAL)
    Q_PROPERTY(QVariantList markers READ markers NOTIFY changed FINAL)
    Q_PROPERTY(QString surface READ surface NOTIFY changed FINAL)
    Q_PROPERTY(QVariantMap current READ current NOTIFY changed FINAL)
    Q_PROPERTY(QString asset READ asset NOTIFY changed FINAL)
    Q_PROPERTY(QString status READ status NOTIFY changed FINAL)

  public:
    explicit MapScene(QObject* parent = nullptr);
    ~MapScene() override;
    QVariantList surfaces() const
    {
        return surfaces_;
    }
    QVariantList markers() const
    {
        return markers_;
    }
    QVariantMap current() const
    {
        return current_;
    }
    QString surface() const
    {
        return surface_;
    }
    QString asset() const
    {
        return asset_;
    }
    QString status() const
    {
        return status_;
    }

    Q_INVOKABLE void attach(QObject* site, const QString& scope);
    Q_INVOKABLE void select(const QString& surface);
    Q_INVOKABLE void retry();
    Q_INVOKABLE void read();

  signals:
    void changed();

  private:
    void invalidate();
    void updateSurface(bool selectionChanged);
    void clearAsset();
    void loadAsset(const QString& key, bool plan);
    void applyScene(const QJsonObject& scene);
    QPointer<SiteAccess> site_;
    QString scope_, surface_, assetKey_, asset_, status_;
    QVariantList surfaces_, placements_, markers_;
    QVariantMap current_;
    QPointer<QNetworkReply> request_, resource_;
    std::unique_ptr<SiteProxy> tiles_;
    QTimer poll_;
};
} // namespace bacuri::vms::client
