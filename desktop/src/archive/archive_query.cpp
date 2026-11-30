#include "archive/archive_query.hpp"
#include "site/utc_time.hpp"
#include <QJsonArray>
#include <QJsonDocument>

namespace bacuri::vms::client
{
void ArchiveQuery::cancel()
{
    reply_.cancel();
    rows_.clear();
    cursor_.clear();
    nextUs_ = 0;
}

void ArchiveQuery::start(SiteAccess& site, const QString& point, QDateTime start, QDateTime end)
{
    cancel();
    site_ = &site;
    point_ = point;
    revision_ = site.point(point).value("access_revision");
    start_ = start.toUTC();
    end_ = end.toUTC();
    if (start_.isValid() && end_ > start_ && start_.msecsTo(end_) <= 86400000)
        page();
    else
        emit failed(site.describeError("invalid_request"));
}

void ArchiveQuery::page()
{
    pageEnd_ = std::min(start_.addSecs(3600), end_);
    QUrlQuery query{{"presentation", "masked"},
                    {"start", start_.toString(Qt::ISODateWithMs)},
                    {"end", pageEnd_.toString(Qt::ISODateWithMs)}};
    if (!cursor_.isEmpty())
        query.addQueryItem("cursor", cursor_);
    auto* reply = site_->pointRequest(point_, "archive", query);
    if (!reply) {
        emit failed(site_->describeError("dependency_unavailable"));
        return;
    }
    reply_.track(reply, this, [this](QNetworkReply* completed) {
        if (!site_ || !site_->ready() || site_->point(point_).value("access_revision") != revision_)
            return;
        if (completed->error() != QNetworkReply::NoError) {
            emit failed(site_->actionFailure(completed));
            return;
        }
        const auto body = QJsonDocument::fromJson(completed->readAll()).object();
        const auto items = body.value("items");
        const auto next = body.value("next_cursor").toString();
        const auto entries = items.toArray();
        const auto boundary =
            entries.isEmpty()
                ? 0
                : micros(entries.last().toObject().value("interval").toObject().value("end").toString())
                      .value_or(0);
        const bool validIntervals = std::ranges::all_of(entries, [](const QJsonValue& entry) {
            const auto span = entry.toObject().value("interval").toObject();
            const auto start = micros(span.value("start").toString());
            const auto end = micros(span.value("end").toString());
            return start && end && *start < *end;
        });
        if (!items.isArray() || !validIntervals ||
            (!next.isEmpty() && (boundary <= std::max(nextUs_, start_.toMSecsSinceEpoch() * 1000) ||
                                 boundary >= pageEnd_.toMSecsSinceEpoch() * 1000))) {
            emit failed(site_->describeError("invalid_request"));
            return;
        }
        rows_.append(entries.toVariantList());
        cursor_ = next;
        if (!next.isEmpty()) {
            nextUs_ = boundary;
            page();
        } else if (pageEnd_ < end_) {
            nextUs_ = 0;
            start_ = pageEnd_;
            page();
        } else
            emit complete(std::exchange(rows_, {}));
    });
}

// Media sessions authorize complete blocks, even when the clock quality changes inside a block.
QVariantList ArchiveQuery::playable(const QVariantList& rows)
{
    QVariantList result;
    for (const auto& value : rows) {
        auto row = value.toMap();
        const auto interval = row.value("interval").toMap();
        if (row.value("state") == "recorded" && !result.isEmpty()) {
            auto previous = result.last().toMap();
            auto range = previous.value("interval").toMap();
            const auto previousEnd = micros(range.value("end").toString());
            if (previous.value("state") == "recorded" && previousEnd &&
                previousEnd == micros(interval.value("start").toString())) {
                range["end"] = interval.value("end");
                previous["interval"] = range;
                if (previous.value("time_basis") != row.value("time_basis") ||
                    previous.value("uncertainty_us") != row.value("uncertainty_us"))
                    previous["mixed_quality"] = true;
                result.last() = previous;
                continue;
            }
        }
        result.append(row);
    }
    return result;
}
} // namespace bacuri::vms::client
