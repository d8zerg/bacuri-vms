#include "live/wall_preview.hpp"
#include "media/wall_texture.hpp"

namespace bacuri::vms::client
{
namespace
{
struct FeedKey {
    SiteAccess* site;
    QString camera, profile, revision;
    friend bool operator==(const FeedKey&, const FeedKey&) = default;
    friend size_t qHash(const FeedKey& key, size_t seed) noexcept
    {
        return qHashMulti(seed, key.site, key.camera, key.profile, key.revision);
    }
};

std::shared_ptr<LivePreview> feed(SiteAccess* workspace, const QString& point, const QString& quality,
                                  const QVariant& revision)
{
    static QHash<FeedKey, std::weak_ptr<LivePreview>> feeds;
    const FeedKey key{workspace, point, quality, revision.toString()};
    if (auto existing = feeds.value(key).lock(); existing && existing->point() == point)
        return existing;
    feeds.removeIf([](const auto& it) { return it.value().expired(); });
    auto result = std::make_shared<LivePreview>();
    result->enableWallOutput();
    result->setQuality(quality);
    feeds[key] = result;
    result->open(workspace, point);
    return result;
}
} // namespace

WallPreview::WallPreview(QQuickItem* parent) : QQuickItem(parent)
{
    setFlag(ItemHasContents);
}

WallPreview::~WallPreview()
{
    disconnect(waiting_);
    disconnect(state_);
    disconnect(frame_);
}

void WallPreview::open(QObject* workspace, const QString& id, const QString& quality)
{
    auto* site = qobject_cast<SiteAccess*>(workspace);
    const auto revision = site ? site->point(id).value("access_revision") : QVariant{};
    const bool same = site == site_ && id == id_ && revision == revision_;
    if (!same || id.isEmpty() || !site || !site->ready()) {
        disconnect(waiting_);
        disconnect(state_);
        disconnect(frame_);
        pending_.reset();
        current_.reset();
        publish();
    }
    if (!site || id.isEmpty() || !site->ready())
        return;
    if (same && quality == quality_ &&
        ((current_ && current_->point() == id) || (pending_ && pending_->point() == id)))
        return;
    id_ = id;
    quality_ = quality;
    site_ = site;
    revision_ = revision;
    disconnect(waiting_);
    pending_ = feed(site, id, quality, revision);
    waiting_ = connect(pending_.get(), &LivePreview::changed, this, &WallPreview::feedChanged);
    feedChanged();
}

void WallPreview::feedChanged()
{
    if (pending_ && pending_->ready()) {
        disconnect(waiting_);
        disconnect(state_);
        disconnect(frame_);
        current_ = std::move(pending_);
        state_ = connect(current_.get(), &LivePreview::changed, this, &WallPreview::feedChanged);
        frame_ = connect(current_.get(), &LivePreview::pictureChanged, this, [this] {
            picture_ = current_->wallPicture();
            update();
        });
    }
    publish();
}

void WallPreview::publish()
{
    picture_ = current_ ? current_->wallPicture() : NativeFrame::Sample{};
    update();
    emit changed();
}

QSGNode* WallPreview::updatePaintNode(QSGNode* node, UpdatePaintNodeData*)
{
    return updateWallTexture(node, window(), boundingRect(), picture_);
}

QVariantMap WallPreview::videoReport() const
{
    if (!current_)
        return {};
    auto result = current_->report().toVariantMap();
    result.insert("shared_gl_texture", isWallTexture(picture_));
    return result;
}
} // namespace bacuri::vms::client
