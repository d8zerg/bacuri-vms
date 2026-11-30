#include "application/control_api/http_json.hpp"
#include "modules/investigations/case_json.hpp"
#include "application/export/package.hpp"
#include "application/control_api/playback_time.hpp"
#include "modules/investigations/cases.hpp"
#include "modules/events/operations.hpp"
#include "archive/evidence.hpp"
#include "domain/image_region_json.hpp"
#include "modules/access/operations.hpp"
#include "modules/recordings/operations.hpp"

#include <set>
#include <tuple>

namespace bacuri::vms::control
{
namespace
{
bool export_permitted(postgresql::Database& db, const std::string& site, const std::string& point,
                      const std::string& user, Window interval, bool derivative)
{
    try {
        access::export_permission(db, site, point, user, std::to_string(interval.start),
                                  std::to_string(interval.end), derivative);
        return true;
    } catch (const Failure& failure) {
        if (failure.error != ErrorCode::forbidden)
            throw;
        return false;
    }
}

Json case_options(postgresql::Database& db, const std::string& site, const std::string& user,
                  const investigations::ExportCase& file)
{
    recordings::require_available(db, site);
    bool original = true, derivative = true, audio_allowed = true, sound = false;
    auto materials = Json::array();
    for (const auto& item : file.materials) {
        const Window interval{parse_utc(item.interval.start), parse_utc(item.interval.end)};
        const auto begin = std::to_string(interval.start), end = std::to_string(interval.end);
        const auto spans = recordings::manifests_for_export(db, site, item.point_id, begin, end, {});
        const auto masks = access::export_regions(db, site, item.point_id);
        const bool derivative_here =
            !spans.empty() && export_permitted(db, site, item.point_id, user, interval, true);
        const bool original_here =
            !spans.empty() && export_permitted(db, site, item.point_id, user,
                                               {std::min(interval.start, spans.front().begin_us()),
                                                std::max(interval.end, spans.back().end_us())},
                                               false);
        const bool allowed_sound = access::allowed(db, site, user, item.point_id, "audio", "", begin, end);
        bool recorded_sound = false;
        auto sources = Json::array();
        std::set<std::tuple<std::string, std::string, std::string, std::string>> seen;
        for (const auto& span : spans) {
            const auto& track = span.tracks.front();
            const auto [it, added] = seen.emplace(span.recording_node.to_string(), span.device.to_string(),
                                                  span.channel.to_string(), track.codec);
            if (added) {
                const auto& [node, camera, channel, codec] = *it;
                sources.push_back(
                    {{"node_id", node}, {"device_id", camera}, {"channel_id", channel}, {"codec", codec}});
            }
            if (span.audio) {
                using Pcm = domain::ArchiveSound;
                const auto audio_start = span.audio->start_us;
                const auto audio_end =
                    audio_start + span.audio->size_bytes / Pcm::bytes_per_sample * Pcm::sample_period_us;
                if (std::max(interval.start, audio_start) < std::min(interval.end, audio_end))
                    recorded_sound = true;
            }
        }
        materials.push_back({{"point_id", item.point_id},
                             {"available", !spans.empty()},
                             {"sources", sources},
                             {"masks", masks},
                             {"audio", allowed_sound && recorded_sound}});
        original &= original_here;
        derivative &= derivative_here;
        audio_allowed &= allowed_sound;
        sound |= recorded_sound;
    }
    return {{"revision", file.revision},
            {"original", original},
            {"derivative", derivative},
            {"audio", audio_allowed && sound},
            {"materials", materials}};
}
} // namespace

void export_case(const Request& req, Response& res, const Sessions& sessions, const Key& key,
                 const std::string& site, const std::string& id)
{
    allow(req, res, {http::verb::get, http::verb::post});
    postgresql::Database auth;
    if (req.method() == http::verb::get) {
        const auto user = sessions.authenticate(auth, req, false).user;
        auth.exec("BEGIN ISOLATION LEVEL REPEATABLE READ");
        const auto file = investigations::case_for_export(auth, site, id, user);
        const auto options = case_options(auth, site, user, file);
        auth.exec("COMMIT");
        return respond(res, options);
    }
    auto who = sessions.authenticate(auth, req, true);
    auto options = object_body(req, {"mode", "reason", "audio", "revision"});
    const auto reason = string_field(options, "reason", 512), mode = string_field(options, "mode", 16),
               revision = string_field(options, "revision", 19);
    if (mode != "original" && mode != "derivative")
        throw Failure{ErrorCode::invalid_request};
    auto file = investigations::case_for_export(auth, site, id, who.user);
    if (file.revision != revision)
        throw Failure{ErrorCode::revision_conflict};
    auto capacity = std::make_shared<ExportSlot>();
    auto stream = std::make_shared<ExportBody>(capacity);
    auto dir = stream->root / "data";
    fs::create_directory(dir);
    options.erase("revision");
    std::vector<std::shared_ptr<ExportBody>> grants;
    std::vector<std::string> paths;
    std::uintmax_t bytes = 0;
    auto manifest = Json{{"format", "bacuri.vms.case.v1"},
                         {"case", Json(file)},
                         {"export_id", archive::uuid()},
                         {"site_id", site},
                         {"reason", reason},
                         {"mode", mode},
                         {"parts", Json::array()}};
    for (const auto& item : file.materials) {
        auto name = "material-" + std::to_string(paths.size() + 1);
        Request inner = req;
        options["interval"] = item.interval;
        inner.body() = options.dump();
        inner.prepare_payload();
        Response part;
        grants.push_back(prepare_fragment(inner, part, sessions, key, site, item.point_id, capacity, dir / name));
        for (const auto& entry : fs::directory_iterator(dir / name)) {
            bytes += entry.file_size();
            if (bytes > archive::evidence_limit)
                throw Failure{ErrorCode::export_too_large};
        }
        const Window bounds{parse_utc(item.interval.start), parse_utc(item.interval.end)};
        manifest["parts"].push_back(
            {{"directory", name},
             {"manifest_sha256", archive::file_digest(dir / name / "manifest.json").sha256},
             {"point_id", item.point_id},
             {"begin_utc_us", bounds.start},
             {"end_utc_us", bounds.end}});
        paths.push_back(std::move(name));
    }
    const auto description = manifest.dump(2);
    write_text(dir / "manifest.json", description);
    write_text(dir / "manifest.sig",
               archive::sign_description(load_key(setting("BACURI_EXPORT_KEY_FILE")), description));
    pack(stream->root, paths);
    stream->group_lease = [grants = std::move(grants), site, id, user = who.user, revision] {
        postgresql::Database db;
        if (investigations::case_for_export(db, site, id, user).revision != revision)
            throw Failure{ErrorCode::forbidden};
        auto deadline = std::chrono::steady_clock::time_point::max();
        for (const auto& grant : grants)
            deadline = std::min(deadline, grant->authorize());
        return deadline;
    };
    stream->deadline = stream->authorize();
    const auto tar = stream->root / "export.tar";
    stream->input.open(tar, std::ios::binary);
    if (!stream->input)
        throw Failure{ErrorCode::media_service_unavailable};
    for (const auto& item : file.materials)
        events::record_export(auth, site, item.point_id, who.user, "", "applied", reason,
                              events::CaseExportAudit{id, revision, mode, item.interval.start, item.interval.end,
                                                      manifest.at("export_id").get<std::string>()});
    res.result(http::status::ok);
    res.set(http::field::content_type, "application/x-tar");
    res.set(http::field::content_disposition, "attachment; filename=\"bacuri-case-" + id + ".tar\"");
    res.media_size = fs::file_size(tar);
    fs::remove_all(stream->root);
    res.media = std::move(stream);
}
} // namespace bacuri::vms::control
