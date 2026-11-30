#include "archive/investigation.hpp"
#include "site/utc_time.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <algorithm>
#include <numeric>
#include <QTimeZone>

namespace bacuri::vms::client
{
InvestigationTrack::InvestigationTrack(QObject* parent) : QObject(parent)
{
    connect(&catalog_, &ArchiveQuery::complete, this, [this](const QVariantList& rows) {
        const auto span = query_.value("interval").toObject();
        const auto start = micros(span.value("start").toString());
        const auto end = micros(span.value("end").toString());
        recordings_ = ArchiveQuery::playable(rows);
        rows_.clear();
        for (const auto& value : rows) {
            auto row = value.toMap();
            auto interval = row.value("interval").toMap();
            const auto first = micros(interval.value("start").toString());
            const auto last = micros(interval.value("end").toString());
            if (!first || !last || !start || !end || *last <= *start || *first >= *end)
                continue;
            if (*first < *start)
                interval["start"] = span.value("start").toString();
            if (*last > *end)
                interval["end"] = span.value("end").toString();
            row["interval"] = interval;
            rows_.append(row);
        }
        catalogPending_ = false;
        emit changed();
    });
    connect(&catalog_, &ArchiveQuery::failed, this, [this](const QString& error) {
        if (expandedCatalog_ && site_) {
            expandedCatalog_ = false;
            const auto span = query_.value("interval").toObject();
            catalog_.start(*site_, point_, QDateTime::fromString(span.value("start").toString(), Qt::ISODateWithMs),
                           QDateTime::fromString(span.value("end").toString(), Qt::ISODateWithMs));
            return;
        }
        error_ = error;
        catalogPending_ = false;
        emit changed();
    });
}

InvestigationTrack::~InvestigationTrack()
{
    clear();
}

void InvestigationTrack::clear()
{
    disconnect(siteDestroyed_);
    disconnect(access_);
    disconnect(points_);
    catalog_.cancel();
    if (auto* reply = std::exchange(reply_, {}).data())
        reply->abort();
    rows_.clear();
    recordings_.clear();
    coverage_.clear();
    hits_.clear();
    frames_.clear();
    error_.clear();
    next_.clear();
    catalogPending_ = false;
}

void InvestigationTrack::load(QObject* source, const QString& id, const QVariantMap& options)
{
    clear();
    site_ = qobject_cast<SiteAccess*>(source);
    const auto interval = options.value("interval").toMap();
    const auto from = QDateTime::fromString(interval.value("start").toString(), Qt::ISODateWithMs);
    const auto end = QDateTime::fromString(interval.value("end").toString(), Qt::ISODateWithMs);
    if (!site_ || !site_->ready() || !site_->sessionActions() || site_->point(id).isEmpty() || !from.isValid() ||
        end <= from || from.msecsTo(end) > 3600000) {
        emit changed();
        return;
    }
    point_ = id;
    query_ = QJsonObject::fromVariantMap(options);
    query_["points"] = QJsonArray{id};
    const auto verify = [this, revision = site_->point(id).value("access_revision")] {
        const auto point = site_->point(point_);
        if (!site_->ready() || point.isEmpty() || point.value("access_revision") != revision) {
            clear();
            error_ = site_->describeError("forbidden");
            emit changed();
        }
    };
    siteDestroyed_ = connect(site_, &QObject::destroyed, this, [this] {
        clear();
        emit changed();
    });
    access_ = connect(site_, &SiteAccess::accessChanged, this, verify);
    points_ = connect(site_, &SiteAccess::pointsChanged, this, verify);
    catalogPending_ = true;
    // The catalog clips rows to the query. Media sessions can deliver only complete recording blocks.
    expandedCatalog_ = true;
    constexpr int blockMarginSeconds = 30;
    catalog_.start(*site_, id, from.addSecs(-blockMarginSeconds), end.addSecs(blockMarginSeconds));
    next_ = interval.value("start").toString();
    more();
}

void InvestigationTrack::more()
{
    if (!site_ || next_.isEmpty() || reply_)
        return;
    auto interval = query_.value("interval").toObject();
    interval["start"] = next_;
    auto query = query_;
    query["interval"] = interval;
    auto* reply = site_->pointRequest(point_, "archive-search", {}, query);
    if (!reply) {
        next_.clear();
        emit changed();
        return;
    }
    reply_ = reply;
    QTimer::singleShot(10000, reply, [reply] {
        if (reply->isRunning())
            reply->abort();
    });
    connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
    connect(reply, &QNetworkReply::finished, this, [this, reply, interval] {
        if (reply_ != reply)
            return;
        reply_.clear();
        next_.clear();
        if (reply->error() != QNetworkReply::NoError)
            error_ = site_->actionFailure(reply);
        else {
            const auto result = QJsonDocument::fromJson(reply->readAll()).array();
            if (result.size() == 1 && result.first().toObject().value("point_id") == point_) {
                const auto track = result.first().toObject();
                coverage_.append(track.value("coverage").toArray().toVariantList());
                // Previews are carried inline. Keep a bounded page of images while retaining the frame index.
                hits_ = track.value("hits").toArray().toVariantList();
                for (const auto& value : track.value("frames").toArray())
                    if (const auto time = micros(value.toString());
                        time && (frames_.isEmpty() || (*time + 999) / 1000 > frames_.last()))
                        frames_.append((*time + 999) / 1000);
                const auto next = track.value("next").toString();
                const auto at = micros(next);
                if (at && at > micros(interval.value("start").toString()) &&
                    at < micros(interval.value("end").toString()))
                    next_ = next;
            }
        }
        emit changed();
    });
    emit changed();
}

QVariantMap InvestigationTrack::recordingAt(qint64 utcMs) const
{
    for (const auto& item : recordings_) {
        const auto row = item.toMap();
        const auto span = row.value("interval").toMap();
        const auto begin = micros(span.value("start").toString());
        const auto end = micros(span.value("end").toString());
        if (row.value("state") != "recorded" || !begin || !end || utcMs * 1000 < *begin || utcMs * 1000 >= *end)
            continue;
        constexpr qint64 hourUs = 3600000000;
        if (*end - *begin <= hourUs)
            return span;
        // Overlap the two session windows so that their switch falls inside a decodable block.
        auto bounded = span;
        if (utcMs * 1000 < std::midpoint(*begin, *end))
            bounded["end"] = QDateTime::fromMSecsSinceEpoch((*begin + hourUs) / 1000, QTimeZone::UTC).toString(Qt::ISODateWithMs);
        else
            bounded["start"] = QDateTime::fromMSecsSinceEpoch((*end - hourUs + 999) / 1000, QTimeZone::UTC).toString(Qt::ISODateWithMs);
        return bounded;
    }
    return {};
}

qint64 InvestigationTrack::adjacentFrame(qint64 utcMs, int direction) const
{
    if (direction > 0) {
        const auto frame = std::ranges::upper_bound(frames_, utcMs);
        return frame == frames_.end() ? 0 : *frame;
    }
    const auto frame = std::ranges::lower_bound(frames_, utcMs);
    return frame == frames_.begin() ? 0 : *std::prev(frame);
}

InvestigationClock::InvestigationClock(QObject* parent) : QObject(parent)
{
    timer_.setInterval(40);
    connect(&timer_, &QTimer::timeout, this, &InvestigationClock::publish);
}

qint64 InvestigationClock::position() const
{
    return playing() ? std::min(end_ - 1, origin_ + qint64(double(running_.elapsed()) * rate_)) : origin_;
}

void InvestigationClock::setRange(qint64 start, qint64 end)
{
    timer_.stop();
    previewing_ = false;
    from_ = start;
    end_ = end;
    origin_ = start;
    emit changed();
    emit synchronize(true);
}

void InvestigationClock::setPlaying(bool value)
{
    if (value == playing() || end_ <= from_)
        return;
    origin_ = position();
    previewing_ = false;
    if (value) {
        if (origin_ >= end_ - 1)
            origin_ = from_;
        running_.start();
        timer_.start();
    } else
        timer_.stop();
    emit changed();
    emit synchronize(true);
}

void InvestigationClock::setRate(double value)
{
    value = std::clamp(value, 0.25, 4.0);
    if (rate_ == value)
        return;
    origin_ = position();
    running_.start();
    rate_ = value;
    emit changed();
    if (playing())
        emit synchronize(true);
}

void InvestigationClock::seek(qint64 utcMs)
{
    if (end_ <= from_)
        return;
    timer_.stop();
    previewing_ = false;
    origin_ = std::clamp(utcMs, from_, end_ - 1);
    emit changed();
    emit synchronize(true);
}

void InvestigationClock::preview(qint64 utcMs)
{
    if (end_ <= from_)
        return;
    timer_.stop();
    previewing_ = true;
    origin_ = std::clamp(utcMs, from_, end_ - 1);
    emit changed();
    emit synchronize(true);
}

void InvestigationClock::publish()
{
    if (position() >= end_ - 1) {
        setPlaying(false);
        return;
    }
    emit changed();
    emit synchronize(false);
}
} // namespace bacuri::vms::client
