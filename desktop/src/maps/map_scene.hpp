#pragma once
#include "site/pending_reply.hpp"
#include "site/site_access.hpp"
#include "site/site_proxy.hpp"
#include <QPointer>
#include <QSet>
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
    Q_PROPERTY(bool loadAssets MEMBER loadAssets_ FINAL)
    Q_PROPERTY(bool supportsNeighbors READ supportsNeighbors NOTIFY changed FINAL)
    Q_PROPERTY(QVariantList links READ links NOTIFY linksChanged FINAL)
    Q_PROPERTY(QStringList placedPoints READ placedPoints NOTIFY linksChanged FINAL)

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
    bool supportsNeighbors() const
    {
        return supportsNeighbors_;
    }
    QVariantList links() const
    {
        return links_;
    }
    QStringList placedPoints() const
    {
        return placed_.values();
    }

    Q_INVOKABLE void attach(QObject* site, const QString& scope);
    Q_INVOKABLE void select(const QString& surface);
    Q_INVOKABLE void retry();
    Q_INVOKABLE void read();
    Q_INVOKABLE QVariantMap neighbors(const QString& point, bool archive) const;
    QString manualNeighbor(const QString& point, const QString& direction) const;

  signals:
    void changed();
    void linksChanged();

  private:
    void invalidate();
    void updateSurface(bool selectionChanged);
    void clearAsset();
    void loadAsset(const QString& key, bool plan);
    void applyScene(const QJsonObject& scene);
    QPointer<SiteAccess> site_;
    QString scope_, surface_, assetKey_, asset_, status_;
    QVariantList surfaces_, placements_, markers_;
    QVariantList links_;
    QSet<QString> placed_;
    QVariantMap current_;
    PendingReply request_, resource_;
    std::unique_ptr<SiteProxy> tiles_;
    QTimer poll_;
    bool loadAssets_{true};
    bool supportsNeighbors_{};
};
} // namespace bacuri::vms::client
