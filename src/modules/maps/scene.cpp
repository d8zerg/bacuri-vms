#include "application/control_api/http_json.hpp"
#include "modules/maps/orientation_json.hpp"
#include "modules/maps/georeference_json.hpp"
#include "modules/inventory/orientation_json.hpp"
#include "modules/access/operations.hpp"
#include "modules/maps/scene.hpp"
#include "modules/maps/georeference.hpp"
#include <algorithm>
#include <map>
#include <cmath>
#include "modules/maps/packages.hpp"
#include "modules/maps/orientation.hpp"
#include <sodium.h>
#include <charconv>

namespace bacuri::vms::control
{
namespace
{
void valid(bool condition)
{
    if (!condition)
        throw Failure{ErrorCode::invalid_request};
}
void found(bool condition)
{
    if (!condition)
        throw Failure{ErrorCode::not_found};
}

struct Placement {
    std::string point;
    std::optional<std::string> plan, source_plan;
    double x{}, y{};
    std::optional<maps_view::ViewSector> view;
    std::optional<inventory::CameraOrientation> camera;
    std::optional<maps_view::Calibration> calibration;
    std::optional<maps_view::ViewSector> reference_view;
    bool has_bearing() const
    {
        return view && view->bearing.has_value();
    }
};
std::optional<maps_view::ViewSector> rotate(std::optional<maps_view::ViewSector> view, double angle)
{
    if (view && view->bearing)
        view->bearing = std::fmod(*view->bearing + angle + 360., 360.);
    return view;
}
void to_json(Json& j, const Placement& p)
{
    j = {{"point_id", p.point}, {"plan_id", p.plan ? Json(*p.plan) : Json(nullptr)}, {"x", p.x}, {"y", p.y}};
    if (p.source_plan)
        j["source_plan_id"] = *p.source_plan;
    if (p.view)
        j["view"] = *p.view;
    if (p.camera)
        j["camera"] = *p.camera;
    if (p.calibration)
        j["calibration"] = *p.calibration;
    if (p.reference_view)
        j["reference_view"] = *p.reference_view;
}
struct SceneRegion {
    std::string id, revision, name, source_time, style_url;
    std::array<double, 4> bounds;
    int min_zoom, max_zoom;
};
struct ScenePlan {
    std::string id, name, image_url;
    int width, height;
    std::optional<maps_geo::Footprint> footprint;
    std::optional<std::string> building;
    std::optional<maps_geo::PlanDefinition> definition;
};
struct MapScene {
    std::vector<SceneRegion> regions;
    std::vector<ScenePlan> plans;
    std::vector<Placement> placements;
    Json neighbors = Json::array();
};
void to_json(Json& j, const SceneRegion& r)
{
    j = {{"id", r.id},
         {"revision", r.revision},
         {"name", r.name},
         {"source_time", r.source_time},
         {"bounds", r.bounds},
         {"min_zoom", r.min_zoom},
         {"max_zoom", r.max_zoom},
         {"style_url", r.style_url},
         {"attribution", "© OpenStreetMap contributors · ODbL"}};
}
void to_json(Json& j, const ScenePlan& p)
{
    j = {{"id", p.id}, {"name", p.name}, {"width", p.width}, {"height", p.height}, {"image_url", p.image_url}};
    if (p.footprint)
        j["footprint"] = *p.footprint;
    if (p.building)
        j["building"] = *p.building;
    if (p.definition)
        j["definition"] = *p.definition;
}
void to_json(Json& j, const MapScene& s)
{
    j = {{"region", s.regions.empty() ? Json(nullptr) : Json(s.regions.front())},
         {"regions", s.regions},
         {"plans", s.plans},
         {"placements", s.placements},
         {"neighbors", s.neighbors},
         {"symbols", "/assets/sprite.svg"},
         {"fonts", {"/assets/inter-latin.woff2", "/assets/inter-cyrillic.woff2"}}};
}
MapScene scene(postgresql::Database& db, const std::string& site, const std::string& user, bool admin)
{
    MapScene result;
    const auto base = "/api/v1/sites/" + site + "/maps/";
    auto region = db.exec("SELECT revision,name,to_char(source_time AT TIME ZONE "
                          "'UTC','YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'),bounds,min_zoom,max_zoom,region_id FROM "
                          "bacuri_maps.map_regions WHERE site_id=$1 ORDER BY name,region_id",
                          {site});
    for (int i = 0; i < region.size(); ++i)
        result.regions.push_back({region.get(i, 6), region.get(i), region.get(i, 1), region.get(i, 2),
                                  base + region.get(i) + "/style",
                                  Json::parse(region.get(i, 3)).get<std::array<double, 4>>(),
                                  std::stoi(region.get(i, 4)), std::stoi(region.get(i, 5))});
    const auto points = admin ? "{}" : postgresql::array_parameter(access::granted_point_ids(db, site, user));
    const auto links =
        db.exec("SELECT point_id,direction,target_point_id FROM bacuri_maps.camera_neighbors WHERE site_id=$1 AND "
                "($3::boolean OR (point_id=ANY($2::uuid[]) AND target_point_id=ANY($2::uuid[]))) "
                "ORDER BY point_id,direction",
                {site, points, admin ? "true" : "false"});
    for (int i = 0; i < links.size(); ++i)
        result.neighbors.push_back(
            {{"point_id", links.get(i)}, {"direction", links.get(i, 1)}, {"target_point_id", links.get(i, 2)}});
    auto plans = db.exec(
        "SELECT plan_id,name,width,height,georeference FROM bacuri_maps.floor_plans p WHERE site_id=$1 AND "
        "($3::boolean OR EXISTS(SELECT FROM bacuri_maps.point_placements l WHERE l.site_id=p.site_id AND "
        "l.plan_id=p.plan_id AND l.point_id=ANY($2::uuid[]))) ORDER BY name,plan_id",
        {site, points, admin ? "true" : "false"});
    std::map<std::string, maps_geo::PlanTransform> transforms;
    for (int i = 0; i < plans.size(); ++i) {
        auto& plan = result.plans.emplace_back(ScenePlan{plans.get(i),
                                                         plans.get(i, 1),
                                                         base + "plans/" + plans.get(i),
                                                         std::stoi(plans.get(i, 2)),
                                                         std::stoi(plans.get(i, 3)),
                                                         {},
                                                         {},
                                                         {}});
        if (const auto stored = plans.get(i, 4); !stored.empty()) {
            auto definition = Json::parse(stored).get<maps_geo::PlanDefinition>();
            const auto& transform =
                transforms.try_emplace(plan.id, definition, plan.width, plan.height).first->second;
            plan.footprint = transform.footprint();
            plan.building = definition.building;
            if (admin)
                plan.definition = std::move(definition);
        }
    }
    auto markers =
        db.exec("SELECT point_id,plan_id,x,y,calibration,geo_primary FROM bacuri_maps.point_placements "
                "WHERE site_id=$1 AND ($3::boolean OR point_id=ANY($2::uuid[])) ORDER BY point_id,plan_id",
                {site, points, admin ? "true" : "false"});
    auto cameras = inventory::camera_orientations(db, site, markers.column(0));
    std::map<std::string, Placement> geographic;
    std::map<std::string, std::optional<maps_view::ViewSector>> plan_views, plan_references;
    auto& local = result.placements;
    for (int i = 0; i < markers.size(); ++i) {
        const auto point = markers.get(i), plan = markers.get(i, 1);
        Placement marker{point, {}, {}, std::stod(markers.get(i, 2)), std::stod(markers.get(i, 3)), {},
                         {},    {}, {}};
        if (!plan.empty())
            marker.plan = plan;
        if (auto it = cameras.find(point); it != cameras.end()) {
            const auto& camera = it->second;
            std::optional<maps_view::Calibration> cfg;
            if (auto stored = markers.get(i, 4); !stored.empty())
                cfg = Json::parse(stored).get<maps_view::Calibration>();
            marker.view = maps_view::sector(cfg, camera);
            if (cfg && cfg->device_id == camera.device_id && cfg->pan.has_value() == camera.ptz)
                marker.reference_view =
                    maps_view::ViewSector{maps_view::ViewState::fixed, cfg->bearing, cfg->hfov, {}, false};
            if (admin) {
                marker.camera = camera;
                if (cfg && cfg->device_id == camera.device_id)
                    marker.calibration = cfg;
            }
        }
        if (!marker.plan) {
            auto [it, inserted] = geographic.try_emplace(point, std::move(marker));
            if (!inserted && !it->second.has_bearing() && marker.has_bearing())
                it->second.view = marker.view;
            continue;
        }
        if (transforms.contains(plan)) {
            const auto heading = transforms.at(plan).heading();
            const auto remember = [&](auto& views, const auto& view) {
                auto [it, unique] = views.try_emplace(point, rotate(view, heading));
                if (!unique)
                    it->second.reset();
            };
            if (marker.has_bearing())
                remember(plan_views, marker.view);
            if (marker.reference_view)
                remember(plan_references, marker.reference_view);
        }
        if (markers.get(i, 5) == "t") {
            const auto& transform = transforms.at(plan);
            const auto pos = transform.project({marker.x, marker.y});
            Placement projected{point,   {},      plan,
                                pos.lng, pos.lat, rotate(marker.view, transform.heading()),
                                {},      {},      rotate(marker.reference_view, transform.heading())};
            geographic[point] = std::move(projected);
        }
        local.push_back(std::move(marker));
    }
    for (auto& [point, marker] : geographic) {
        if (const auto v = plan_views.find(point); !marker.has_bearing() && v != plan_views.end() && v->second)
            marker.view = v->second;
        if (const auto r = plan_references.find(point); !marker.reference_view && r != plan_references.end())
            marker.reference_view = r->second;
    }
    for (auto& marker : local) {
        const auto transform = transforms.find(*marker.plan);
        const auto global = geographic.find(marker.point);
        if (transform != transforms.end() && global != geographic.end()) {
            const auto heading = -transform->second.heading();
            if (!marker.has_bearing() && global->second.has_bearing())
                marker.view = rotate(global->second.view, heading);
            if (!marker.reference_view)
                marker.reference_view = rotate(global->second.reference_view, heading);
        }
    }
    for (auto& [point, marker] : geographic)
        local.push_back(std::move(marker));
    return result;
}
void png(Response& res, const postgresql::Rows& rows)
{
    found(rows.size());
    gsize length{};
    std::unique_ptr<guchar, decltype(&g_free)> bytes{g_base64_decode(rows.get(0).c_str(), &length), g_free};
    res.result(http::status::ok);
    res.set(http::field::content_type, "image/png");
    res.body().assign(reinterpret_cast<const char*>(bytes.get()), length);
}
int tile_coordinate(std::string_view value, int max)
{
    int n{};
    const auto [end, ec] = std::from_chars(value.data(), value.data() + value.size(), n);
    found(ec == std::errc{} && end == value.data() + value.size() && n >= 0 && n <= max);
    return n;
}
void region_resource(postgresql::Database& db, Response& res, const std::string& site, std::string_view path,
                     const std::string& origin)
{
    found(path.size() > 37 && canonical_id(path.substr(0, 36)) && path[36] == '/');
    const std::string revision{path.substr(0, 36)};
    path.remove_prefix(37);
    if (path == "style") {
        auto rows = db.exec(
            "SELECT bounds,min_zoom,max_zoom FROM bacuri_maps.map_regions WHERE site_id=$1 AND revision=$2",
            {site, revision});
        found(rows.size());
        const auto url = origin + "/api/v1/sites/" + site + "/maps/" + revision + "/tiles/{z}/{x}/{y}.png";
        const Json source{{"type", "raster"},
                          {"tiles", {url}},
                          {"tileSize", 256},
                          {"bounds", Json::parse(rows.get(0))},
                          {"minzoom", std::stoi(rows.get(0, 1))},
                          {"maxzoom", std::stoi(rows.get(0, 2))},
                          {"attribution", "© OpenStreetMap contributors · ODbL"}};
        respond(res, {{"version", 8},
                      {"sources", {{"region", source}}},
                      {"layers", Json::array({{{"id", "region"}, {"type", "raster"}, {"source", "region"}}})}});
        return;
    }
    found(path.starts_with("tiles/") && path.ends_with(".png"));
    path.remove_prefix(6);
    path.remove_suffix(4);
    auto split = path.find('/');
    found(split != path.npos);
    const int z = tile_coordinate(path.substr(0, split), 22), max = (1 << z) - 1;
    path.remove_prefix(split + 1);
    split = path.find('/');
    found(split != path.npos);
    const int x = tile_coordinate(path.substr(0, split), max), y = tile_coordinate(path.substr(split + 1), max);
    png(res, db.exec("SELECT encode(image,'base64') FROM bacuri_maps.map_tiles JOIN bacuri_maps.map_regions "
                     "USING(site_id,region_id) WHERE "
                     "site_id=$1 AND revision=$2 AND z=$3 AND x=$4 AND y=$5",
                     {site, revision, std::to_string(z), std::to_string(x), std::to_string(y)}));
}
Json add_plan(postgresql::Database& db, const Request& req, const std::string& site)
{
    const auto body = object_body(req, {"name", "png"});
    const auto name = string_field(body, "name", 128);
    valid(body.contains("png") && body["png"].is_string());
    const auto& encoded = body["png"].get_ref<const std::string&>();
    constexpr std::size_t maximum = 4uz * 1024 * 1024;
    valid(encoded.size() <= 4 * ((maximum + 2) / 3));
    std::string bytes(encoded.size() / 4 * 3 + 3, '\0');
    std::size_t length{};
    valid(sodium_base642bin(reinterpret_cast<unsigned char*>(bytes.data()), bytes.size(), encoded.data(),
                            encoded.size(), nullptr, &length, nullptr, sodium_base64_VARIANT_ORIGINAL) == 0);
    bytes.resize(length);
    MapImage image;
    try {
        image = read_map_png(bytes, false);
    } catch (const std::invalid_argument&) {
        throw Failure{ErrorCode::invalid_request};
    }
    found(inventory::lock_site(db, site));
    valid(db.exec("SELECT coalesce(sum(octet_length(image)),0)+$2::integer<=16777216 FROM bacuri_maps.floor_plans "
                  "WHERE "
                  "site_id=$1",
                  {site, std::to_string(image.png.size())})
              .get(0) == "t");
    std::unique_ptr<char, decltype(&g_free)> clean{
        g_base64_encode(reinterpret_cast<const guchar*>(image.png.data()), image.png.size()), g_free};
    auto plan = db.exec("INSERT INTO bacuri_maps.floor_plans(site_id,name,image,width,height) VALUES "
                        "($1,$2,decode($3,'base64'),$4,$5) RETURNING plan_id",
                        {site, name, clean.get(), std::to_string(image.width), std::to_string(image.height)});
    return {{"id", plan.get(0)}};
}
void place(postgresql::Database& db, const Request& req, const std::string& site)
{
    auto body = object_body(req, {"point_id", "plan_id", "x", "y"});
    auto point = string_field(body, "point_id", 36);
    valid(canonical_id(point) && body.contains("plan_id") && body.value("x", Json()).is_number() &&
          body.value("y", Json()).is_number());
    std::string plan;
    if (!body["plan_id"].is_null()) {
        plan = string_field(body, "plan_id", 36);
        valid(canonical_id(plan));
    }
    const double x = body["x"], y = body["y"];
    valid(plan.empty() ? (std::abs(x) <= 180 && std::abs(y) <= 85.051129)
                       : (x >= 0 && x <= 1 && y >= 0 && y <= 1));
    found(inventory::lock_point(db, site, point));
    if (plan.empty() &&
        db.exec("SELECT FROM bacuri_maps.point_placements WHERE site_id=$1 AND point_id=$2 AND geo_primary",
                {site, point})
            .size())
        throw Failure{ErrorCode::position_from_plan};
    if (plan.empty())
        found(db.exec("SELECT FROM bacuri_maps.map_regions WHERE site_id=$1 FOR SHARE", {site}).size());
    else
        found(db.exec("SELECT FROM bacuri_maps.floor_plans WHERE site_id=$1 AND plan_id=$2 FOR KEY SHARE",
                      {site, plan})
                  .size());
    db.exec("INSERT INTO bacuri_maps.point_placements (site_id,point_id,plan_id,x,y) VALUES "
            "($1,$2,nullif($3,'')::uuid,$4,$5) ON CONFLICT "
            "(site_id,point_id,plan_id) DO UPDATE SET x=excluded.x,y=excluded.y",
            {site, point, plan, body["x"].dump(), body["y"].dump()});
    if (!plan.empty())
        db.exec(R"sql(UPDATE bacuri_maps.point_placements l SET geo_primary=true
        WHERE site_id=$1 AND point_id=$2 AND plan_id=$3 AND EXISTS (SELECT FROM bacuri_maps.floor_plans p
        WHERE p.site_id=l.site_id AND p.plan_id=l.plan_id AND p.georeference IS NOT NULL)
        AND NOT EXISTS(SELECT FROM bacuri_maps.point_placements m WHERE m.site_id=l.site_id AND m.point_id=l.point_id AND (m.plan_id IS NULL OR m.geo_primary)))sql",
                {site, point, plan});
}
void set_neighbor(postgresql::Database& db, const Request& req, const std::string& site)
{
    const auto body = object_body(req, {"point_id", "direction", "target_point_id"});
    const auto point = string_field(body, "point_id", 36);
    const auto direction = string_field(body, "direction", 5);
    valid(canonical_id(point) && body.contains("target_point_id") &&
          (direction == "up" || direction == "right" || direction == "down" || direction == "left"));
    if (body["target_point_id"].is_null()) {
        db.exec("DELETE FROM bacuri_maps.camera_neighbors WHERE site_id=$1 AND point_id=$2 AND direction=$3",
                {site, point, direction});
        return;
    }
    const auto target = string_field(body, "target_point_id", 36);
    valid(canonical_id(target) && point != target);
    const auto [first, second] = std::minmax(point, target);
    found(inventory::lock_point(db, site, first) && inventory::lock_point(db, site, second));
    const auto endpoints = db.exec(
        "SELECT DISTINCT point_id FROM bacuri_maps.point_placements WHERE site_id=$1 AND point_id IN ($2,$3)",
        {site, point, target});
    found(endpoints.size() == 2);
    db.exec("INSERT INTO bacuri_maps.camera_neighbors (site_id,point_id,direction,target_point_id) "
            "VALUES ($1,$2,$3,$4) ON CONFLICT (site_id,point_id,direction) "
            "DO UPDATE SET target_point_id=excluded.target_point_id",
            {site, point, direction, target});
}
} // namespace

void maps(const Request& req, Response& res, const Sessions& sessions, const std::string& site,
          std::string_view path, const std::string& origin)
{
    const bool management = path == "maps/management" || path == "maps/sources" ||
                            path.starts_with("maps/sources/") ||
                            (path == "maps/jobs" || path.starts_with("maps/jobs/"));
    if (management) {
        const bool mutate = req.method() != http::verb::get;
        postgresql::Database db;
        db.exec("BEGIN");
        auto identity = sessions.authenticate(db, req, mutate, mutate);
        if (access::site_role(db, site, identity.user, access::RoleLock::shared) != "administrator")
            throw Failure{ErrorCode::forbidden};
        map_packages::manage(req, res, db, site, path);
        db.exec("COMMIT");
        return;
    }
    const bool upload = path == "maps/plans", placement = path == "maps/placement",
               calibration = path == "maps/calibration", preview = path == "maps/georeference/preview",
               reference = path == "maps/georeference", neighbor = path == "maps/neighbor",
               write = upload || placement || calibration || preview || reference || neighbor;
    allow(req, res,
          {(upload || preview)                                   ? http::verb::post
           : (placement || calibration || reference || neighbor) ? http::verb::put
                                                                 : http::verb::get});
    postgresql::Database db;
    db.exec(write ? "BEGIN" : "BEGIN ISOLATION LEVEL REPEATABLE READ READ ONLY");
    const auto identity = sessions.authenticate(db, req, write, write);
    const auto role =
        access::site_role(db, site, identity.user, write ? access::RoleLock::shared : access::RoleLock::read);
    if (write && role != "administrator")
        throw Failure{ErrorCode::forbidden};
    if (placement || calibration || preview || reference)
        maps_geo::lock_geography(db, site);
    if (neighbor) {
        set_neighbor(db, req, site);
        res.result(http::status::no_content);
    } else if (preview || reference) {
        auto result = maps_geo::georeference(db, req, site, reference);
        if (preview)
            respond(res, result);
        else
            res.result(http::status::no_content);
    } else if (upload)
        respond(res, add_plan(db, req, site), 201);
    else if (calibration) {
        maps_view::calibrate(db, req, site);
        res.result(http::status::no_content);
    } else if (placement) {
        place(db, req, site);
        res.result(http::status::no_content);
    } else if (path == "maps")
        respond(res, scene(db, site, identity.user, role == "administrator"));
    else if (path.starts_with("maps/plans/")) {
        const auto id = path.substr(11);
        found(canonical_id(id));
        png(res,
            db.exec(
                "SELECT encode(image,'base64') FROM bacuri_maps.floor_plans p WHERE site_id=$1 AND plan_id=$4 AND "
                "($3::boolean OR EXISTS(SELECT FROM bacuri_maps.point_placements l WHERE l.site_id=p.site_id AND "
                "l.plan_id=p.plan_id AND l.point_id=ANY($2::uuid[])))",
                {site,
                 role == "administrator"
                     ? "{}"
                     : postgresql::array_parameter(access::granted_point_ids(db, site, identity.user)),
                 role == "administrator" ? "true" : "false", std::string{id}}));
    } else
        region_resource(db, res, site, path.substr(5), origin);
    db.exec("COMMIT");
}
} // namespace bacuri::vms::control
