#pragma once
#include "site/site_access.hpp"
#include "media/stream_group.hpp"
#include <QQuickItem>
#include <QQmlEngine>
#include <QTimer>
#include <QElapsedTimer>
namespace bacuri::vms::client
{
class LivePreview : public QQuickItem
{
    Q_OBJECT
    Q_PROPERTY(QString point READ point NOTIFY changed FINAL)
    Q_PROPERTY(bool ready READ ready NOTIFY changed FINAL)
    Q_PROPERTY(QSize frameSize READ frameSize NOTIFY changed FINAL)
    Q_PROPERTY(QQuickItem* surface MEMBER surface_ REQUIRED FINAL)
    Q_PROPERTY(QQuickItem* standbySurface MEMBER standbySurface_ FINAL)
    Q_PROPERTY(QQuickItem* presentedSurface READ presentedSurface NOTIFY changed FINAL)
    Q_PROPERTY(bool preferMain MEMBER preferMain_ FINAL)
    Q_PROPERTY(QString quality READ quality WRITE setQuality NOTIFY changed FINAL)
    Q_PROPERTY(QVariantMap video READ video NOTIFY changed FINAL)
    Q_PROPERTY(bool stale READ stale NOTIFY changed FINAL)
    Q_PROPERTY(int secondsSinceFrame READ secondsSinceFrame NOTIFY changed FINAL)
  public:
    using QQuickItem::QQuickItem;
    ~LivePreview() override;
    QString point() const
    {
        return point_;
    }
    bool ready() const
    {
        return ready_;
    }
    QSize frameSize() const
    {
        return frameSize_;
    }
    QQuickItem* presentedSurface() const
    {
        return presented_ ? presented_ : surface_;
    }
    QString quality() const
    {
        return quality_;
    }
    void setQuality(const QString& quality);
    QVariantMap video() const
    {
        return video_;
    }
    bool stale() const
    {
        return stale_;
    }
    int secondsSinceFrame() const
    {
        return secondsSinceFrame_;
    }
    Q_INVOKABLE void open(QObject* site, const QString& id, bool thumbnail = false);
    Q_INVOKABLE void close();
    void enableWallOutput()
    {
        wallOutput_ = true;
    }
    NativeFrame::Sample wallPicture() const;
    QJsonObject report() const;
  signals:
    void changed();
    void pictureChanged();

  private:
    bool permitted(const QVariantMap& point) const;
    bool thumbnail_{};
    void negotiate(const QString& codec);
    void tick();
    void start(SiteAccess* site, const QString& id, DecoderChoice decoder);
    void clearSession();
    void reconnect(bool degrade);
    QString requestedQuality() const;
    QPointer<SiteAccess> workspace_;
    QPointer<QQuickItem> surface_;
    QPointer<QQuickItem> standbySurface_;
    QPointer<QQuickItem> presented_;
    QPointer<QQuickItem> receiving_;
    bool preferMain_{true};
    QMetaObject::Connection rights_, state_, siteDestroyed_;
    QString point_, session_, quality_{"auto"}, requested_;
    QVariantMap video_, incomingVideo_;
    QSize frameSize_;
    QVariant revision_;
    quint64 generation_{};
    std::unique_ptr<StreamGroup> playback_;
    std::unique_ptr<StreamGroup> retained_;
    VideoStream* stream_{};
    GstElement* peer_{};
    QTimer poll_, expiry_, retry_;
    QElapsedTimer startup_, lastFrame_, reduced_;
    std::optional<std::int64_t> lastPts_;
    bool sent_{}, ready_{}, stale_{};
    bool wallOutput_{}, wallSoftware_{};
    int secondsSinceFrame_{};
    DecoderChoice decoder_{DecoderChoice::automatic};
};
} // namespace bacuri::vms::client
