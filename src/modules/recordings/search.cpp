#include "application/control_api/http_json.hpp"
#include "modules/events/video_json.hpp"
#include "archive/analysis_json.hpp"
#include "modules/maps/operations.hpp"
#include "modules/events/video_rules.hpp"
#include "modules/recordings/search.hpp"
#include "modules/recordings/operations.hpp"
#include "modules/access/operations.hpp"
#include "modules/access/session.hpp"
#include "application/control_api/playback_time_json.hpp"
#include "archive/analysis.hpp"
#include <algorithm>
#include <set>
#include <span>

namespace bacuri::vms::control::recordings
{
namespace
{
constexpr std::size_t blocks_per_page = 16;
constexpr std::size_t hits_per_page = 48;
constexpr std::size_t frames_per_page = 4096;

Json empty_track(const std::string& point)
{
    return {{"point_id", point},       {"coverage", Json::array()}, {"hits", Json::array()},
            {"frames", Json::array()}, {"gaps", Json::array()},     {"next", nullptr}};
}

std::optional<Json> event_page(postgresql::Database& db, const std::string& site, const std::string& user,
                               const std::string& point, Window span, const events::VideoEvent* after)
{
    using Range = std::pair<std::int64_t, std::int64_t>;
    const bool full =
        access::allowed(db, site, user, point, "view", "", std::to_string(span.start), std::to_string(span.end));
    const auto ranges = full ? std::vector<Range>{{span.start, span.end}}
                             : access::view_intervals(db, site, user, point, span.start, span.end);
    if (ranges.empty())
        return {};
    auto row = empty_track(point);
    auto& items = row["events"] = Json::array();
    events::VideoEvent last;
    for (auto [start, end] : ranges) {
        if (after && end <= after->at)
            continue;
        // Archive and thumbnail privacy policies cover vendor metadata as well as images.
        // Only already published alarm references are safe to return for these points.
        const auto t = std::to_string(start);
        const auto next = std::to_string(start + 1);
        const bool restricted = !access::allowed(db, site, user, point, "view", "archive", t, next) ||
                                !access::allowed(db, site, user, point, "view", "thumbnail", t, next);
        auto page = events::video_context(db, site, point, start, end, "", after, true, restricted);
        const auto capacity = 256 - items.size();
        const bool more = page.size() > capacity;
        if (more)
            page.resize(capacity);
        if (!page.empty()) {
            last = page.back();
            if (restricted) {
                for (const auto& event : page)
                    items.push_back({{"id", event.alert_id},
                                     {"alert_id", event.alert_id},
                                     {"at", utc_text(event.at)},
                                     {"topic", "motion"},
                                     {"source", ""},
                                     {"rule_revision", "0"}});
            } else {
                auto records = events::video_events_json(db, site, point, page);
                items.insert(items.end(), records.begin(), records.end());
            }
        }
        if (more) {
            row["next_event"] = {{"at", utc_text(last.at)}, {"source_id", last.source_id}, {"id", last.id}};
            break;
        }
    }
    return row;
}
} // namespace
void search_index(const Request& req, Response& res, const Sessions& sessions, const std::string& site)
{
    allow(req, res, {http::verb::post});
    postgresql::Database db;
    const auto user = sessions.authenticate(db, req, true).user;
    db.exec("BEGIN ISOLATION LEVEL REPEATABLE READ");
    access::site_role(db, site, user, access::RoleLock::read);
    auto body = object_body(req, {"points", "interval", "region", "threshold", "min_cells", "motion", "plan",
                                  "event_query", "events_only", "after_event"});
    if (!body.contains("points") || !body.at("points").is_array() || body.at("points").empty() ||
        body.at("points").size() > 4 || !body.contains("interval"))
        throw Failure{ErrorCode::invalid_request};
    const auto span = window(body.at("interval"));
    if (body.contains("events_only") && !body.at("events_only").is_boolean())
        throw Failure{ErrorCode::invalid_request};
    const bool events_only = body.value("events_only", false);
    if (!events_only)
        require_available(db, site);
    else if (body.contains("region") || body.contains("threshold") || body.contains("min_cells") ||
             body.contains("motion") || body.contains("event_query"))
        throw Failure{ErrorCode::invalid_request};
    std::optional<events::VideoEvent> after;
    if (body.contains("after_event")) {
        const auto& cursor = body.at("after_event");
        if (!events_only || body.at("points").size() != 1 || !cursor.is_object() || cursor.size() != 3)
            throw Failure{ErrorCode::invalid_request};
        after.emplace();
        after->at = parse_utc(string_field(cursor, "at", 32));
        after->source_id = string_field(cursor, "source_id", 36);
        after->id = string_field(cursor, "id", 36);
        if (!canonical_id(after->source_id) || !canonical_id(after->id) || after->at < span.start ||
            after->at >= span.end)
            throw Failure{ErrorCode::invalid_request};
    }
    int threshold = 24, minimum = 1;
    bool motion = true;
    std::vector<archive::MotionArea> roi;
    try {
        if (body.contains("region") && !body.at("region").is_null())
            roi.push_back(body.at("region").get<archive::MotionArea>());
        threshold = body.value("threshold", 24);
        minimum = body.value("min_cells", 1);
        motion = body.value("motion", true);
        if (threshold < 1 || threshold > 255 || minimum < 1 || minimum > 192)
            throw std::invalid_argument("Invalid motion threshold");
    } catch (const std::exception&) {
        throw Failure{ErrorCode::invalid_request};
    }
    const auto plan = body.contains("plan") ? string_field(body, "plan", 36) : "",
               event = body.contains("event_query") ? string_field(body, "event_query", 128, true) : "";
    if (!plan.empty() && !canonical_id(plan))
        throw Failure{ErrorCode::invalid_request};
    Json result = Json::array();
    std::set<std::string> unique;
    for (const auto& entry : body.at("points")) {
        if (!entry.is_string() || !canonical_id(entry.get<std::string>()) ||
            !unique.insert(entry.get<std::string>()).second)
            throw Failure{ErrorCode::invalid_request};
        const std::string point = entry;
        if (!plan.empty() && !point_on_plan(db, site, point, plan))
            continue;
        if (events_only) {
            if (auto row = event_page(db, site, user, point, span, after ? &*after : nullptr))
                result.push_back(std::move(*row));
            continue;
        }
        std::vector<archive::MotionArea> masks;
        bool permitted = true;
        for (const auto* surface : {"archive", "thumbnail"}) {
            if (access::allowed(db, site, user, point, "view", surface, std::to_string(span.start),
                                std::to_string(span.end)))
                continue;
            auto mask = access::delivery_regions(db, site, point, surface);
            if (mask.empty() || !access::allowed(db, site, user, point, "view", "", std::to_string(span.start),
                                                 std::to_string(span.end))) {
                permitted = false;
                break;
            }
            masks.insert(masks.end(), mask.begin(), mask.end());
        }
        if (!permitted)
            continue;
        auto contexts = masks.empty() ? events::video_context(db, site, point, span.start, span.end, event)
                                      : std::vector<events::VideoEvent>{};
        std::vector<std::int64_t> anchors;
        if (!event.empty()) {
            for (const auto& item : contexts)
                anchors.push_back(item.at);
        }

        auto row = empty_track(point);
        // Limit a response by blocks, frames and previews. Continuation begins at the first omitted timestamp.
        auto blocks = indexed_blocks(db, site, point, span.start, span.end, blocks_per_page + 1);
        auto horizon = span.end;
        for (const auto& b : blocks) {
            const auto base = b.begin, end = b.end;
            if (row["coverage"].size() >= blocks_per_page || row["hits"].size() >= hits_per_page ||
                row["frames"].size() >= frames_per_page) {
                horizon = std::max(base, span.start);
                break;
            }
            auto first = std::max(base, span.start), last = std::min(end, horizon);
            const auto& index = b.index;
            if (index) {
                // Bound every lane by the first omitted frame, even when the page ends inside a block.
                const auto frames = std::span{index->frames};
                const auto first_frame = std::ranges::lower_bound(frames, first - base);
                const auto remaining = frames_per_page - row["frames"].size();
                const auto available = frames.subspan(static_cast<std::size_t>(first_frame - frames.begin()));
                if (available.size() > remaining && base + available[remaining] < last)
                    horizon = last = base + available[remaining];
                for (const auto& sample : index->samples) {
                    const auto at = base + sample.offset;
                    if (at < first || at >= last)
                        continue;
                    if (!event.empty() &&
                        std::ranges::none_of(anchors, [&](auto anchor) { return std::abs(at - anchor) < 250000; }))
                        continue;
                    auto measured = archive::measure_motion(sample.cells, threshold, roi, masks);
                    if (motion && measured.cells < minimum)
                        continue;
                    if (row["hits"].size() == hits_per_page) {
                        horizon = last = at;
                        break;
                    }
                    row["hits"].push_back({{"at", ProtoTime::ToString(ProtoTime::MicrosecondsToTimestamp(at))},
                                           {"cells", measured.cells},
                                           {"preview", archive::mask_preview(sample.image, masks)}});
                }
                for (const auto frame : available) {
                    const auto at = base + frame;
                    if (at >= last)
                        break;
                    row["frames"].push_back(utc_text(at));
                }
            }
            if (last > first)
                row["coverage"].push_back(
                    {{"interval", Window{first, last}},
                     {"indexed", index.has_value()},
                     {"basis", b.basis},
                     {"uncertainty_us", b.uncertainty ? Json(*b.uncertainty) : Json(nullptr)},
                     {"binding_revision", b.binding}});
            if (horizon != span.end)
                break;
        }
        if (horizon < span.end)
            row["next"] = ProtoTime::ToString(ProtoTime::MicrosecondsToTimestamp(horizon));
        if (horizon > span.start)
            for (const auto& hole :
                 coverage(db, site, point, std::to_string(span.start), std::to_string(horizon), {}, ""))
                if (hole.state != "recorded")
                    row["gaps"].push_back({{"interval", Window{hole.begin, hole.end}}, {"reason", hole.reason}});
        std::erase_if(contexts, [&](const auto& item) { return item.at >= horizon; });
        row["events"] = events::video_events_json(db, site, point, contexts);
        result.push_back(std::move(row));
    }
    db.exec("COMMIT");
    respond(res, result);
}
} // namespace bacuri::vms::control::recordings
