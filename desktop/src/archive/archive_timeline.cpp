#include "archive/archive_timeline.hpp"
#include "site/utc_time.hpp"
#include <QJsonArray>
#include <QJsonDocument>
#include <optional>

namespace bacuri::vms::client
{
namespace
{
QString stamp(qint64 ms)
{
    return QDateTime::fromMSecsSinceEpoch(ms, QTimeZone::UTC).toString(Qt::ISODateWithMs);
}
std::optional<double> millis(const QString& stamp)
{
    return micros(stamp).transform([](qint64 value) { return static_cast<double>(value) / 1000.0; });
}
} // namespace
ArchiveTimeline::ArchiveTimeline(QObject* parent) : QObject(parent)
{
    publish_.setInterval(150);
    publish_.setSingleShot(true);
    connect(&publish_, &QTimer::timeout, this, &ArchiveTimeline::changed);
    connect(&coverage_, &ArchiveQuery::complete, this, [this](const QVariantList& rows) {
        for (const auto& item : rows) {
            const auto row = item.toMap();
            addRange(row, row.value("state").toString());
            if (row.value("state") == "recorded" &&
                (row.value("time_basis") == "reception" || row.value("uncertainty_us").toLongLong() > 0))
                addRange(row, "uncertain");
        }
        emit changed();
    });
    connect(&coverage_, &ArchiveQuery::failed, this, [this](QString message) {
        error_ = message;
        emit changed();
    });
}
ArchiveTimeline::~ArchiveTimeline()
{
    cancelReads();
}

void ArchiveTimeline::cancelReads()
{
    disconnect(siteDestroyed_);
    disconnect(rights_);
    disconnect(points_);
    coverage_.cancel();
    const auto requests = std::exchange(requests_, {});
    for (const auto& reply : requests)
        if (reply)
            reply->abort();
    publish_.stop();
}

void ArchiveTimeline::clear()
{
    cancelReads();
    lastBand_.clear();
    bands_.clear();
    occupied_.clear();
    error_.clear();
    emit changed();
}
void ArchiveTimeline::load(QObject* source, const QString& point, qint64 from, qint64 until)
{
    clear();
    site_ = qobject_cast<SiteAccess*>(source);
    if (!site_ || !site_->ready() || !site_->sessionActions() || site_->point(point).isEmpty() || until <= from ||
        until - from > 86400000)
        return;
    from_ = from;
    until_ = until;
    point_ = point;
    const auto verify = [this, revision = site_->point(point).value("access_revision")] {
        if (!site_->ready() || site_->point(point_).isEmpty() ||
            site_->point(point_).value("access_revision") != revision)
            clear();
    };
    siteDestroyed_ = connect(site_, &QObject::destroyed, this, &ArchiveTimeline::clear);
    rights_ = connect(site_, &SiteAccess::accessChanged, this, verify);
    points_ = connect(site_, &SiteAccess::pointsChanged, this, verify);
    coverage_.start(*site_, point_, QDateTime::fromMSecsSinceEpoch(from, QTimeZone::utc()),
                    QDateTime::fromMSecsSinceEpoch(until, QTimeZone::utc()));
    read("holds", {}, [this](const QJsonDocument& data) {
        for (const auto& row : data.array())
            addRange(row.toObject().toVariantMap(), "protected");
        emit changed();
    });
    indexPage(stamp(from), std::min(until, from + 3600000));
}
void ArchiveTimeline::read(const QString& action, const QJsonObject& body,
                           std::function<void(const QJsonDocument&)> accept)
{
    auto* reply = site_->pointRequest(point_, action, {}, body);
    if (!reply)
        return;
    requests_.append(reply);
    connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
    connect(reply, &QNetworkReply::finished, this, [this, reply, accept = std::move(accept)] {
        if (requests_.removeOne(reply) && reply->error() == QNetworkReply::NoError)
            accept(QJsonDocument::fromJson(reply->readAll()));
    });
}
void ArchiveTimeline::addRange(const QVariantMap& row, const QString& kind)
{
    const auto range = row.value("interval").toMap();
    const auto lower = millis(range.value("start").toString());
    const auto upper = millis(range.value("end").toString());
    if (!lower || !upper)
        return;
    const auto start = std::max(double(from_), *lower);
    const auto end = std::min(double(until_), *upper);
    if (end <= start)
        return;
    const auto previous = lastBand_.value(kind, -1);
    if (previous >= 0) {
        auto band = bands_[previous].toMap();
        if (band.value("end").toDouble() == start) {
            band["end"] = end;
            bands_[previous] = band;
            return;
        }
    }
    lastBand_[kind] = bands_.size();
    bands_.append(QVariantMap{{"kind", kind}, {"start", start}, {"end", end}});
}
void ArchiveTimeline::indexPage(QString at, qint64 pageEnd)
{
    const QJsonObject interval{{"start", at}, {"end", stamp(pageEnd)}};
    read("archive-search", {{"points", QJsonArray{point_}}, {"interval", interval}},
         [this, at, pageEnd](const QJsonDocument& data) {
             for (const auto& value : data.array()) {
                 const auto track = value.toObject();
                 if (track.value("point_id") != point_)
                     continue;
                 for (const auto& row : track.value("coverage").toArray())
                     addRange(row.toObject().toVariantMap(),
                              row.toObject().value("indexed").toBool() ? "indexed" : "index_gap");
                 for (const auto& lane : {QString("hits"), QString("events"), QString("frames")}) {
                     if (lane == "frames" && until_ - from_ > 2000)
                         continue;
                     for (const auto& item : track.value(lane).toArray()) {
                         const auto instant =
                             millis(lane == "frames" ? item.toString() : item.toObject().value("at").toString());
                         if (!instant || *instant < double(from_) || *instant >= double(until_))
                             continue;
                         const double t = *instant;
                         const auto bin = int(1024 * (t - double(from_)) / double(until_ - from_));
                         if (occupied_[lane].contains(bin))
                             continue;
                         occupied_[lane].insert(bin);
                         QVariantMap mark{{"kind", lane}, {"start", t}, {"end", t}};
                         if (lane == "hits")
                             mark["strength"] = item.toObject().value("cells").toDouble() / 192;
                         bands_.append(mark);
                     }
                 }
                 if (!publish_.isActive())
                     publish_.start();
                 const auto next = track.value("next").toString();
                 const auto cursor = millis(next);
                 const auto current = millis(at);
                 if (cursor && current && *cursor > *current && *cursor < double(pageEnd))
                     indexPage(next, pageEnd);
                 else if (pageEnd < until_)
                     indexPage(stamp(pageEnd), std::min(until_, pageEnd + 3600000));
                 break;
             }
         });
}
} // namespace bacuri::vms::client
