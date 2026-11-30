#pragma once

#include "live/live_preview.hpp"

namespace bacuri::vms::client
{
class WallPreview : public QQuickItem
{
    Q_OBJECT
    Q_PROPERTY(bool ready READ ready NOTIFY changed FINAL)
    Q_PROPERTY(bool stale READ stale NOTIFY changed FINAL)
    Q_PROPERTY(QSize frameSize READ frameSize NOTIFY changed FINAL)
    Q_PROPERTY(int secondsSinceFrame READ secondsSinceFrame NOTIFY changed FINAL)
  public:
    explicit WallPreview(QQuickItem* parent = nullptr);
    ~WallPreview() override;
    bool ready() const
    {
        return bool(picture_);
    }
    bool stale() const
    {
        return current_ && current_->stale();
    }
    QSize frameSize() const
    {
        return current_ ? current_->frameSize() : QSize{};
    }
    int secondsSinceFrame() const
    {
        return current_ ? current_->secondsSinceFrame() : 0;
    }
    Q_INVOKABLE void open(QObject* site, const QString& id, const QString& quality);
    Q_INVOKABLE QVariantMap videoReport() const;
  signals:
    void changed();

  protected:
    QSGNode* updatePaintNode(QSGNode* node, UpdatePaintNodeData*) override;

  private:
    void present(std::shared_ptr<LivePreview> source);
    void feedChanged();
    void publish();
    QString id_, quality_;
    QVariant revision_;
    QPointer<SiteAccess> site_;
    std::shared_ptr<LivePreview> current_, pending_;
    QMetaObject::Connection state_, frame_, waiting_;
    NativeFrame::Sample picture_;
};
} // namespace bacuri::vms::client
