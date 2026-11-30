#include "live/wall_preview.hpp"
#include "media/wall_texture.hpp"

namespace bacuri::vms::client
{
namespace
{
struct FeedKey {
    QString camera, profile, revision;
    friend bool operator==(const FeedKey&, const FeedKey&) = default;
    friend size_t qHash(const FeedKey& key, size_t seed) noexcept
    {
        return qHashMulti(seed, key.camera, key.profile, key.revision);
    }
};

class WallFeeds final : public QObject
{
    Q_OBJECT
  public:
    explicit WallFeeds(SiteAccess& site) : QObject(&site), site_(site) {}

    static WallFeeds& forSite(SiteAccess& site)
    {
        if (auto* pool = site.findChild<WallFeeds*>(Qt::FindDirectChildrenOnly))
            return *pool;
        return *new WallFeeds(site);
    }

    std::shared_ptr<LivePreview> find(const FeedKey& key) const
    {
        auto preview = feeds_.value(key).lock();
        return preview && preview->point() == key.camera ? preview : nullptr;
    }

    std::shared_ptr<LivePreview> acquire(const FeedKey& key)
    {
        if (auto preview = find(key))
            return preview;
        feeds_.removeIf([](const auto& it) { return it.value().expired(); });
        auto preview = std::make_shared<LivePreview>();
        preview->enableWallOutput();
        preview->setQuality(key.profile);
        feeds_.insert(key, preview);
        preview->open(&site_, key.camera);
        return preview;
    }

  private:
    SiteAccess& site_;
    QHash<FeedKey, std::weak_ptr<LivePreview>> feeds_;
};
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
    const auto point = site ? site->point(id) : QVariantMap{};
    const auto revision = point.value("access_revision");
    const bool available =
        site && site->ready() && !id.isEmpty() && point.value("can_live", point.value("can_preview")).toBool();
    const bool same = site == site_ && id == id_ && revision == revision_;
    if (!same || !available) {
        disconnect(waiting_);
        pending_.reset();
        present({});
    }
    if (!available) {
        publish();
        return;
    }
    if (same && quality == quality_ &&
        ((current_ && current_->point() == id && current_->quality() == quality) ||
         (pending_ && pending_->point() == id)))
        return;
    id_ = id;
    quality_ = quality;
    site_ = site;
    revision_ = revision;
    disconnect(waiting_);
    auto& feeds = WallFeeds::forSite(*site);
    const FeedKey key{id, quality, revision.toString()};
    pending_ = feeds.acquire(key);
    if (!current_ && (!pending_->ready() || pending_->stale())) {
        const auto other = feeds.find({id, quality == "main" ? "secondary" : "main", key.revision});
        if (other && other->ready() && !other->stale() && other->wallPicture())
            present(other);
    }
    waiting_ = connect(pending_.get(), &LivePreview::changed, this, &WallPreview::feedChanged);
    feedChanged();
}

void WallPreview::present(std::shared_ptr<LivePreview> source)
{
    disconnect(state_);
    disconnect(frame_);
    current_ = std::move(source);
    if (current_) {
        state_ = connect(current_.get(), &LivePreview::changed, this, &WallPreview::feedChanged);
        frame_ = connect(current_.get(), &LivePreview::pictureChanged, this, [this] {
            picture_ = current_->wallPicture();
            update();
        });
    }
}

void WallPreview::feedChanged()
{
    if (pending_ && pending_->ready() && (!current_ || (!pending_->stale() && pending_->wallPicture()))) {
        disconnect(waiting_);
        present(std::move(pending_));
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
    result.insert("point_id", current_->point());
    result.insert("shared_gl_texture", isWallTexture(picture_));
    return result;
}
} // namespace bacuri::vms::client

#include "wall_preview.moc"
