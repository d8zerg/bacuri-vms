#include "modules/events/alert_work.hpp"
#include "application/control_api/http_json.hpp"
#include "application/control_api/playback_time.hpp"
#include "modules/access/operations.hpp"
#include "modules/recordings/recorder.hpp"
#include <set>

namespace bacuri::vms::control
{
namespace
{
struct Scope {
    std::string site, station, user;
    bool admin;
    std::set<std::string> points;
    bool permits(const std::string& point) const
    {
        return admin || points.contains(point);
    }
};

Json summary(postgresql::Database& db, const Scope& scope, const std::string& since)
{
    const auto rows = db.exec(R"sql(
        SELECT point_id,kind,object_id,count(*) FROM (
          SELECT point_id,'open' AS kind,alert_id::text AS object_id FROM bacuri_events.alerts
            WHERE site_id=$1 AND work_state<>'closed'
          UNION ALL
          SELECT point_id,action,coalesce(export_details->>'id',alert_id::text,reason) FROM bacuri_events.alert_audit
            WHERE site_id=$1 AND initiator_id=$2 AND outcome='applied' AND recorded_at >= $3::timestamptz
            AND action IN ('claim','close','bookmark','export')
          UNION ALL
          SELECT point_id,'delegate',service_name FROM bacuri_events.alert_delegations
            WHERE site_id=$1 AND issuer_id=$2 AND revoked_at IS NULL AND expires_at>now()
        ) entries GROUP BY point_id,kind,object_id ORDER BY kind,point_id,object_id
    )sql",
                              {scope.site, scope.user, since});
    Json result = Json::array();
    for (int i = 0; i < rows.size(); ++i)
        if (scope.permits(rows.get(i)))
            result.push_back({{"point_id", rows.get(i)},
                              {"kind", rows.get(i, 1)},
                              {"object", rows.get(i, 2)},
                              {"count", std::stoll(rows.get(i, 3))}});
    if (const auto recorder = recordings::recorder_snapshot(scope.site))
        for (const auto& [point, state] : recorder->points)
            if (state.source == recordings::SourceReception::offline && scope.permits(point))
                result.push_back({{"point_id", point}, {"kind", "offline"}, {"object", ""}, {"count", 1}});
    return result;
}

Json read_record(postgresql::Database& db, const Scope& scope, const std::string& id)
{
    const auto rows = db.exec(R"sql(
        SELECT id,sender_id,recipient_id,note,summary,
            to_char(sent_at AT TIME ZONE 'UTC','YYYY-MM-DD"T"HH24:MI:SS.US"Z"'),
            to_char(accepted_at AT TIME ZONE 'UTC','YYYY-MM-DD"T"HH24:MI:SS.US"Z"')
        FROM bacuri_events.shift_handovers WHERE site_id=$1 AND station_id=$2
          AND ($3='' OR id=nullif($3,'')::uuid)
          AND (recipient_id IS NULL OR $4 IN (sender_id,recipient_id) OR $5::boolean)
        ORDER BY sent_at DESC LIMIT 1
    )sql",
                              {scope.site, scope.station, id, scope.user, scope.admin ? "true" : "false"});
    if (!rows.size()) {
        if (!id.empty())
            throw Failure{ErrorCode::not_found};
        return Json::object();
    }
    auto items = Json::parse(rows.get(0, 4));
    std::erase_if(items.get_ref<Json::array_t&>(),
                  [&](const Json& item) { return !scope.permits(item.at("point_id").get<std::string>()); });
    const auto recipient = rows.get(0, 2);
    return {{"id", rows.get(0)},
            {"sender", access::display_name(db, rows.get(0, 1))},
            {"mine", scope.user == rows.get(0, 1)},
            {"recipient", recipient.empty() ? "" : access::display_name(db, recipient)},
            {"note", rows.get(0, 3)},
            {"sent_at", rows.get(0, 5)},
            {"accepted_at", rows.get(0, 6)},
            {"items", std::move(items)}};
}

void audit(postgresql::Database& db, const Scope& scope, const std::string& id, const std::string& action)
{
    const Json details{{"handover", id}, {"station", scope.station}};
    db.exec("INSERT INTO bacuri_events.alert_audit(site_id,initiator_id,actor_kind,action,outcome,reason,details) "
            "VALUES($1,$2,'user',$3,'applied','',$4::jsonb)",
            {scope.site, scope.user, action, details.dump()});
}
} // namespace
void shift_handover(const Request& req, Response& res, const Sessions& sessions, const std::string& site,
                    const std::string& station, const std::string& id)
{
    const bool read = req.method() == http::verb::get;
    const bool preview = id == "preview";
    const bool send = id.empty();
    if (preview)
        allow(req, res, {http::verb::post});
    else
        allow(req, res, {http::verb::get, send ? http::verb::post : http::verb::put});
    postgresql::Database db;
    db.exec(read ? "BEGIN ISOLATION LEVEL REPEATABLE READ READ ONLY" : "BEGIN");
    if (!read)
        access::lock_policy(db, site, true);
    const auto user = sessions.authenticate(db, req, !read, !read).user;
    Scope scope{site,
                station,
                user,
                access::site_role(db, site, user, read ? access::RoleLock::read : access::RoleLock::shared) ==
                    "administrator",
                {}};
    if (!scope.admin) {
        const auto points = access::granted_point_ids(db, site, user);
        scope.points.insert(points.begin(), points.end());
    }
    if (preview) {
        const auto since = string_field(object_body(req, {"since"}), "since", 32);
        parse_utc(since);
        const auto items = summary(db, scope, since);
        db.exec("COMMIT");
        respond(res, {{"items", items}});
        return;
    }
    std::string target = id;
    if (!read) {
        db.exec("SELECT pg_advisory_xact_lock(hashtextextended($1,0))", {site + station});
        if (send) {
            const auto body = object_body(req, {"id", "since", "note"});
            target = string_field(body, "id", 36);
            const auto since = string_field(body, "since", 32), note = string_field(body, "note", 2048, true);
            parse_utc(since);
            if (!canonical_id(target))
                throw Failure{ErrorCode::invalid_request};
            const auto prior =
                db.exec("SELECT sender_id=$3 AND station_id=$4 AND since_at=$5::timestamptz AND note=$6 "
                        "FROM bacuri_events.shift_handovers WHERE site_id=$1 AND id=$2",
                        {site, target, user, station, since, note});
            if (prior.size() && prior.get(0) != "t")
                throw Failure{ErrorCode::idempotency_conflict};
            if (!prior.size()) {
                if (db.exec("SELECT FROM bacuri_events.shift_handovers WHERE site_id=$1 AND station_id=$2 AND "
                            "accepted_at IS NULL",
                            {site, station})
                        .size())
                    throw Failure{ErrorCode::revision_conflict};
                const auto items = summary(db, scope, since);
                const auto inserted =
                    db.exec("INSERT INTO "
                            "bacuri_events.shift_handovers(site_id,station_id,id,sender_id,since_at,note,summary) "
                            "VALUES($1,$2,$3,$4,$5,$6,$7::jsonb) ON CONFLICT(site_id,id) DO NOTHING RETURNING id",
                            {site, station, target, user, since, note, items.dump()});
                if (!inserted.size())
                    throw Failure{ErrorCode::idempotency_conflict};
                audit(db, scope, target, "shift_sent");
            }
        } else {
            object_body(req, {});
            const auto r = db.exec("SELECT sender_id,recipient_id FROM bacuri_events.shift_handovers WHERE "
                                   "site_id=$1 AND station_id=$2 AND id=$3 FOR UPDATE",
                                   {site, station, id});
            if (!r.size())
                throw Failure{ErrorCode::not_found};
            if (r.get(0) == user)
                throw Failure{ErrorCode::forbidden};
            if (r.get(0, 1).empty()) {
                db.exec("UPDATE bacuri_events.shift_handovers SET recipient_id=$4,accepted_at=clock_timestamp() "
                        "WHERE site_id=$1 AND station_id=$2 AND id=$3",
                        {site, station, id, user});
                audit(db, scope, id, "shift_accepted");
            } else if (r.get(0, 1) != user)
                throw Failure{ErrorCode::revision_conflict};
        }
    }
    const auto result = read_record(db, scope, target);
    db.exec("COMMIT");
    respond(res, result);
}
} // namespace bacuri::vms::control
