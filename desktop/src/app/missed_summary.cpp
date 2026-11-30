#include "app/missed_summary.hpp"
#include "site/utc_time.hpp"
#include <QCryptographicHash>
#include <QJsonDocument>

namespace bacuri::vms::client
{
namespace
{
QString utc(qint64 ms)
{
    return QDateTime::fromMSecsSinceEpoch(ms, QTimeZone::UTC).toString(Qt::ISODateWithMs);
}
QString utcMicros(qint64 value)
{
    const auto whole = std::chrono::floor<std::chrono::milliseconds>(std::chrono::microseconds(value)).count();
    return utc(whole).chopped(1) + QString::number(value - whole * 1000).rightJustified(3, '0') + 'Z';
}
} // namespace

void MissedSummary::stop()
{
    jobs_.clear();
    if (auto old = std::exchange(reply_, {}))
        old->abort();
    collected_.clear();
}
void MissedSummary::clear()
{
    stop();
    rows_.clear();
    revisions_.clear();
    points_.clear();
    layout_.clear();
    since_.clear();
    until_.clear();
    error_.clear();
    endMs_ = 0;
    emit changed();
}
bool MissedSummary::layout(const QString& key, const QVariantList& list)
{
    QStringList points;
    for (const auto& value : list) {
        auto id = value.toString();
        if (!workspace_->point(id).value("site_id").toString().isEmpty() && !points.contains(id))
            points << id;
    }
    points.sort();
    if (points.isEmpty()) {
        clear();
        return false;
    }
    const auto layout =
        QString::fromLatin1(QCryptographicHash::hash((key == "temporary" ? points.join('/') : key).toUtf8(),
                                                     QCryptographicHash::Sha256)
                                .toHex());
    if (points == points_ && layout == layout_)
        return false;
    clear();
    layout_ = layout;
    points_ = points;
    const auto now = QDateTime::currentMSecsSinceEpoch();
    bool resumed = false;
    for (const auto& point : points_) {
        const auto since = workspace_->viewing()->begin(workspace_->profile(point), layout_, now);
        if (since < now)
            resumed = true;
        revisions_[point] = workspace_->point(point).value("access_revision").toString();
    }
    emit changed();
    return resumed;
}
void MissedSummary::accessChanged()
{
    for (const auto& point : std::as_const(points_)) {
        const auto row = workspace_->point(point);
        if (row.isEmpty() || row.value("access_revision").toString() != revisions_.value(point)) {
            clear();
            return;
        }
    }
}
void MissedSummary::search(bool automatic)
{
    if (!available() || !workspace_->ready() || (automatic && busy()))
        return;
    stop();
    rows_.clear();
    error_.clear();
    automatic_ = automatic;
    endMs_ = QDateTime::currentMSecsSinceEpoch();
    auto earliest = endMs_;
    for (const auto& point : points_) {
        auto start = workspace_->viewing()->begin(workspace_->profile(point), layout_, endMs_);
        earliest = std::min(earliest, start);
        while (start < endMs_) {
            const auto end = std::min(start + 3600000, endMs_);
            jobs_.enqueue({point, utc(start), utc(end), {}});
            start = end;
        }
    }
    since_ = utc(earliest);
    until_ = utc(endMs_);
    emit changed();
    next();
}
void MissedSummary::acknowledge()
{
    if (busy() || !error_.isEmpty() || !endMs_)
        return;
    for (const auto& point : points_)
        workspace_->viewing()->reviewed(workspace_->profile(point), layout_, endMs_);
    rows_.clear();
    endMs_ = 0;
    emit changed();
}
void MissedSummary::fail(const QString& cause)
{
    stop();
    rows_.clear();
    error_ = workspace_->describeError(cause);
    emit changed();
    if (automatic_)
        emit present();
}
void MissedSummary::next()
{
    if (jobs_.isEmpty()) {
        std::sort(collected_.begin(), collected_.end(), [](const QVariant& a, const QVariant& b) {
            const auto x = a.toMap(), y = b.toMap();
            if (x.value("time_us") != y.value("time_us"))
                return x.value("time_us").toLongLong() < y.value("time_us").toLongLong();
            return x.value("id").toString() < y.value("id").toString();
        });
        rows_ = std::move(collected_);
        emit changed();
        if (automatic_ && !rows_.isEmpty())
            emit present();
        return;
    }
    auto job = jobs_.dequeue();
    const auto site = workspace_->point(job.point).value("site_id").toString();
    const bool paged = workspace_->supportsCapability(site, "archive_event_pages");
    QJsonArray points{job.point};
    if (job.cursor.isEmpty()) {
        for (auto it = jobs_.begin(); it != jobs_.end() && points.size() < 4;) {
            if (it->start == job.start && it->end == job.end && it->cursor.isEmpty() &&
                workspace_->point(it->point).value("site_id") == site && !points.contains(it->point)) {
                points.append(it->point);
                it = jobs_.erase(it);
            } else
                ++it;
        }
    }
    QJsonObject body{{"points", points}, {"interval", QJsonObject{{"start", job.start}, {"end", job.end}}}};
    if (paged) {
        body["events_only"] = true;
        if (!job.cursor.isEmpty())
            body["after_event"] = job.cursor;
    }
    auto* reply = workspace_->alertRequest(site, "archive-search", "POST", body, {});
    if (!reply) {
        fail("dependency_unavailable");
        return;
    }
    reply_ = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply, job, paged, site, points]() mutable {
        reply->deleteLater();
        if (reply_ != reply)
            return;
        reply_.clear();
        const auto data = QJsonDocument::fromJson(reply->readAll());
        if (reply->error() != QNetworkReply::NoError || !data.isArray()) {
            fail(data.object().value("code").toString("dependency_unavailable"));
            return;
        }
        for (const auto& track : data.array()) {
            const auto row = track.toObject();
            auto page = job;
            page.point = row.value("point_id").toString();
            if (!points.contains(page.point) || workspace_->point(page.point).value("site_id") != site)
                continue;
            const auto events = row.value("events").toArray();
            if (!row.value("events").isArray()) {
                fail("dependency_unavailable");
                return;
            }
            if (!paged && events.size() >= 256) {
                // Older sites expose a bounded event list without a tie-break cursor.
                const auto first = micros(page.start), last = micros(page.end);
                if (!first || !last || *last - *first < 2) {
                    fail("rate_limited");
                    return;
                }
                const auto split = utcMicros(*first + (*last - *first) / 2);
                jobs_.prepend({page.point, split, page.end, {}});
                jobs_.prepend({page.point, page.start, split, {}});
                continue;
            }
            for (const auto& value : events) {
                const auto event = value.toObject();
                const auto at = event.value("at").toString();
                const auto time = micros(at);
                if (!time) {
                    fail("invalid_request");
                    return;
                }
                if (workspace_->viewing()->seen(workspace_->profile(page.point), page.point, *time / 1000))
                    continue;
                collected_ << QVariantMap{{"point", page.point},
                                          {"at", at},
                                          {"time_us", *time},
                                          {"site", site},
                                          {"id", event.value("id").toString()},
                                          {"alert", event.value("alert_id").toString()},
                                          {"topic", event.value("topic").toString()}};
            }
            const auto cursor = row.value("next_event").toObject();
            if (paged && !cursor.isEmpty()) {
                if (cursor == page.cursor) {
                    fail("invalid_request");
                    return;
                }
                page.cursor = cursor;
                jobs_.prepend(page);
            } else if (!paged && row.value("next").isString()) {
                const auto start = row.value("next").toString();
                if (micros(start) <= micros(page.start) || micros(start) >= micros(page.end)) {
                    fail("invalid_request");
                    return;
                }
                jobs_.prepend({page.point, start, page.end, {}});
            }
        }
        next();
    });
}
} // namespace bacuri::vms::client
