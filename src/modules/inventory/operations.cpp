#include "storage/postgresql/database.hpp"
#include "modules/inventory/operations.hpp"
#include "modules/inventory/orientation_json.hpp"

namespace bacuri::vms::control::inventory
{
std::map<std::string, std::int64_t> recording_bindings(postgresql::QuerySession& db, const std::string& site)
{
    auto rows = db.exec("SELECT point_id,max(binding_revision) FROM bacuri_inventory.point_bindings WHERE "
                        "site_id=$1 GROUP BY point_id",
                        {site});
    std::map<std::string, std::int64_t> result;
    for (int i = 0; i < rows.size(); ++i)
        result.emplace(rows.get(i), std::stoll(rows.get(i, 1)));
    return result;
}
std::map<std::string, SitePreferences> site_preferences(postgresql::QuerySession& db,
                                                        const std::vector<std::string>& sites)
{
    std::map<std::string, SitePreferences> result;
    if (sites.empty())
        return result;
    auto rows = db.exec("SELECT site_id,time_zone,keymap,keymap_revision FROM bacuri_inventory.sites WHERE "
                        "site_id=ANY($1::uuid[])",
                        {postgresql::array_parameter(sites)});
    for (int i = 0; i < rows.size(); ++i)
        result.emplace(rows.get(i), SitePreferences{rows.get(i, 1), rows.get(i, 2), rows.get(i, 3)});
    return result;
}
std::optional<std::string> publish_keymap(postgresql::QuerySession& db, const std::string& site,
                                          const std::string& bindings, const std::string& revision)
{
    auto rows = db.exec("UPDATE bacuri_inventory.sites SET keymap=$2::jsonb,keymap_revision=keymap_revision+1 "
                        "WHERE site_id=$1 AND keymap_revision::text=$3 RETURNING keymap_revision",
                        {site, bindings, revision});
    return rows.size() ? std::optional{rows.get(0)} : std::nullopt;
}
std::vector<CameraNeighbor> camera_neighbors(postgresql::QuerySession& db, const std::string& site,
                                             const std::vector<std::string>& visible, bool all)
{
    const auto rows = db.exec(
        "SELECT point_id,direction,target_point_id FROM bacuri_inventory.camera_neighbors WHERE site_id=$1 AND "
        "($3::boolean OR (point_id=ANY($2::uuid[]) AND target_point_id=ANY($2::uuid[]))) ORDER BY "
        "point_id,direction",
        {site, postgresql::array_parameter(visible), all ? "true" : "false"});
    std::vector<CameraNeighbor> result;
    for (int i = 0; i < rows.size(); ++i)
        result.push_back({rows.get(i), rows.get(i, 1), rows.get(i, 2)});
    return result;
}
void set_camera_neighbor(postgresql::QuerySession& db, const std::string& site, const CameraNeighbor& link)
{
    db.exec("INSERT INTO bacuri_inventory.camera_neighbors (site_id,point_id,direction,target_point_id) "
            "VALUES ($1,$2,$3,$4) ON CONFLICT (site_id,point_id,direction) "
            "DO UPDATE SET target_point_id=excluded.target_point_id",
            {site, link.point, link.direction, link.target});
}
void remove_camera_neighbor(postgresql::QuerySession& db, const std::string& site, const std::string& point,
                            const std::string& direction)
{
    db.exec("DELETE FROM bacuri_inventory.camera_neighbors WHERE site_id=$1 AND point_id=$2 AND direction=$3",
            {site, point, direction});
}
AlertPolicy alert_policy(postgresql::QuerySession& db, const std::string& site, const std::string& point)
{
    const auto rows =
        db.exec("SELECT priority,procedure FROM bacuri_inventory.alert_policies WHERE site_id=$1 AND point_id=$2",
                {site, point});
    return rows.size() ? AlertPolicy{rows.get(0), rows.get(0, 1)} : AlertPolicy{};
}
void set_alert_policy(postgresql::QuerySession& db, const std::string& site, const std::string& point,
                      const AlertPolicy& policy)
{
    db.exec("INSERT INTO bacuri_inventory.alert_policies VALUES ($1,$2,$3,$4) ON CONFLICT(site_id,point_id) "
            "DO UPDATE SET priority=excluded.priority,procedure=excluded.procedure",
            {site, point, policy.priority, policy.procedure});
}
bool lock_point(postgresql::Database& db, const std::string& site, const std::string& point)
{
    return db
        .exec("SELECT FROM bacuri_inventory.observation_points WHERE site_id=$1 AND point_id=$2 FOR KEY SHARE",
              {site, point})
        .size();
}
bool lock_site(postgresql::Database& db, const std::string& site)
{
    return db.exec("SELECT FROM bacuri_inventory.sites WHERE site_id=$1 FOR UPDATE", {site}).size();
}
void ensure_site(postgresql::Database& db, const std::string& site)
{
    db.exec("INSERT INTO bacuri_inventory.sites VALUES ($1,'Local site','UTC') ON CONFLICT DO NOTHING", {site});
}
bool has_binding(postgresql::Database& db, const std::string& site, const std::string& point,
                 const std::string& revision, bool current)
{
    return db
        .exec(
            "SELECT FROM bacuri_inventory.point_bindings WHERE site_id=$1 AND point_id=$2 AND binding_revision=$3 "
            "AND (NOT $4::boolean OR binding_revision=(SELECT max(binding_revision) FROM "
            "bacuri_inventory.point_bindings "
            "WHERE site_id=$1 AND point_id=$2))",
            {site, point, revision, current ? "true" : "false"})
        .size();
}
bool lock_camera_revision(postgresql::Database& db, const std::string& site, const std::string& point,
                          const std::string& device, const std::string& revision)
{
    return db
        .exec("SELECT FROM bacuri_inventory.camera_registry r JOIN bacuri_inventory.configuration_progress p "
              "USING(site_id,device_id) "
              "WHERE r.site_id=$1 AND r.point_id=$2 AND r.device_id=$3 AND p.desired_revision=$4 FOR SHARE OF r,p",
              {site, point, device, revision})
        .size();
}

bool site_exists(postgresql::Database& db, const std::string& site)
{
    return db.exec("SELECT FROM bacuri_inventory.sites WHERE site_id=$1", {site}).size();
}

bool point_exists(postgresql::Database& db, const std::string& site, const std::string& point)
{
    return db
        .exec("SELECT FROM bacuri_inventory.observation_points WHERE site_id=$1 AND point_id=$2", {site, point})
        .size();
}

std::map<std::string, CameraOrientation> camera_orientations(postgresql::QuerySession& db, const std::string& site,
                                                             const std::vector<std::string>& points)
{
    using Json = nlohmann::json;
    std::map<std::string, CameraOrientation> result;
    if (points.empty())
        return result;
    auto rows = db.exec(R"sql(
      SELECT r.point_id,r.device_id,coalesce(cfg.settings->'onvif_control' ? 'PTZ' AND
        coalesce((cfg.settings->'onvif_control'->>'ptz_profile')::boolean,true),false),
        t.sample,to_char(t.observed_at AT TIME ZONE 'UTC','YYYY-MM-DD"T"HH24:MI:SS.MS"Z"'),
        t.available AND t.observed_at > now()-interval '15 seconds',cfg.settings->'onvif_control'->>'profile',p.desired_revision
      FROM bacuri_inventory.camera_registry r
      JOIN bacuri_inventory.configuration_progress p USING(site_id,device_id)
      JOIN bacuri_inventory.configuration_versions cfg ON (cfg.site_id,cfg.device_id,cfg.revision)=(r.site_id,r.device_id,p.desired_revision)
      LEFT JOIN bacuri_inventory.ptz_telemetry t ON (t.site_id,t.device_id,t.revision)=(r.site_id,r.device_id,p.desired_revision)
      WHERE r.site_id=$1 AND r.point_id=ANY($2::uuid[])
    )sql",
                        {site, postgresql::array_parameter(points)});
    for (int i = 0; i < rows.size(); ++i) {
        CameraOrientation device{rows.get(i, 1),
                                 rows.get(i, 6),
                                 rows.get(i, 7),
                                 rows.get(i, 2) == "t",
                                 rows.get(i, 5) == "t",
                                 rows.get(i, 4),
                                 {}};
        if (const auto stored = rows.get(i, 3); !stored.empty())
            device.position = Json::parse(stored).get<CameraPosition>();
        result[rows.get(i)] = std::move(device);
    }
    return result;
}
} // namespace bacuri::vms::control::inventory
