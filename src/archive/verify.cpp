#include "archive/manifest_json.hpp"
#include "archive/verify.hpp"
#include <system_error>
#include "archive/mp4.hpp"
#include "platform/identifiers.hpp"
#include "platform/scope_exit.hpp"
#include <sodium.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <array>
#include <fstream>
#include <set>
#include <span>
#include <string_view>

namespace bacuri::vms::archive
{
namespace
{
void require(bool ok)
{
    if (!ok)
        throw std::invalid_argument("Invalid evidence package");
}
template <std::size_t N> auto unhex(const std::string& s)
{
    std::array<unsigned char, N> bytes{};
    require(s.size() == 2 * N &&
            sodium_hex2bin(bytes.data(), N, s.data(), s.size(), nullptr, nullptr, nullptr) == 0);
    return bytes;
}
std::string read_text(const std::filesystem::path& p, std::size_t limit)
{
    require(is_regular_file(symlink_status(p)) && file_size(p) <= limit);
    std::ifstream f{p, std::ios::binary};
    f.exceptions(std::ios::badbit);
    require(f.is_open());
    return {std::istreambuf_iterator<char>{f}, {}};
}

void verify_wave(const std::filesystem::path& path, std::int64_t size)
{
    using Pcm = domain::ArchiveSound;
    std::ifstream in(path, std::ios::binary);
    std::array<unsigned char, 44> header{};
    require(bool(in.read(reinterpret_cast<char*>(header.data()), header.size())));
    const auto tag = [&](std::size_t offset, std::string_view name) {
        return std::string_view(reinterpret_cast<const char*>(header.data() + offset), name.size()) == name;
    };
    const auto little = [&](std::size_t offset, unsigned count) {
        std::uint32_t value{};
        for (unsigned i = 0; i < count; ++i)
            value |= std::uint32_t(header.at(offset + i)) << (i * 8);
        return value;
    };
    require(tag(0, "RIFF") && little(4, 4) == size - 8 && tag(8, "WAVEfmt ") && little(16, 4) == 16 &&
            little(20, 2) == 1 && little(22, 2) == 1 && little(24, 4) == Pcm::sample_rate &&
            little(28, 4) == Pcm::sample_rate * Pcm::bytes_per_sample && little(32, 2) == Pcm::bytes_per_sample &&
            little(34, 2) == 16 && tag(36, "data") && little(40, 4) == size - 44);
}
} // namespace
MediaDigest file_digest(const std::filesystem::path& path, std::stop_token stop)
{
    const int fd = open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        throw std::runtime_error("Cannot open evidence media");
    platform::ScopeExit close_media{[fd] { close(fd); }};
    struct stat s{};
    require(fstat(fd, &s) == 0 && S_ISREG(s.st_mode) && s.st_size > 0 && s.st_size <= evidence_limit);
    return digest_media(fd, stop);
}
namespace
{
VerifiedEvidence verify_directory(const std::filesystem::path& dir, const TrustedExportKey& trusted,
                                  bool allow_case, std::stop_token stop)
{
    const auto description = read_text(dir / "manifest.json", 4uz * 1024 * 1024);
    const auto sig = unhex<crypto_sign_BYTES>(read_text(dir / "manifest.sig", 2uz * crypto_sign_BYTES));
    require(trusted.algorithm == "Ed25519");
    const auto pub = unhex<crypto_sign_PUBLICKEYBYTES>(trusted.public_key);
    require(crypto_sign_verify_detached(sig.data(), reinterpret_cast<const unsigned char*>(description.data()),
                                        description.size(), pub.data()) == 0);
    const auto m = Json::parse(description);
    if (allow_case && m.at("format") == "bacuri.vms.case.v1") {
        const auto& c = m.at("case");
        const auto& parts = m.at("parts");
        const auto mode = m.at("mode").get<std::string>();
        require((mode == "original" || mode == "derivative") && m.at("site_id") == trusted.site_id &&
                platform::canonical_id(c.at("id").get_ref<const std::string&>()) && !m.at("reason").empty() &&
                parts.is_array() && !parts.empty() && parts.size() <= 32 &&
                parts.size() == c.at("materials").size());
        std::set<std::string> expected{"manifest.json", "manifest.sig"};
        for (std::size_t i = 0; i < parts.size(); ++i) {
            const auto name = "material-" + std::to_string(i + 1);
            const auto& part = parts.at(i);
            const auto& item = c.at("materials").at(i);
            require(part.at("directory") == name && part.at("point_id") == item.at("point_id") &&
                    std::filesystem::is_directory(std::filesystem::symlink_status(dir / name)) &&
                    part.at("manifest_sha256") == file_digest(dir / name / "manifest.json", stop).sha256);
            const auto inner = verify_directory(dir / name, trusted, false, stop);
            require(inner.fragment && mode == inner.mode && part.at("point_id") == inner.fragment->point_id &&
                    part.at("begin_utc_us") == inner.fragment->begin_us &&
                    part.at("end_utc_us") == inner.fragment->end_us);
            expected.insert(name);
        }
        for (const auto& entry : std::filesystem::directory_iterator(dir))
            require(expected.erase(entry.path().filename().string()) == 1);
        require(expected.empty());
        return {description, mode, {}};
    }
    const bool v2 = m.at("format") == "bacuri.vms.export.v2";
    require((m.at("format") == "bacuri.vms.export.v1" || v2) && m.at("site_id") == trusted.site_id &&
            platform::canonical_id(m.at("point_id").get_ref<const std::string&>()) &&
            platform::canonical_id(m.at("export_id").get_ref<const std::string&>()));
    std::set<std::string> files{"manifest.json", "manifest.sig"};
    auto cursor = m.at("begin_utc_us").get<std::int64_t>();
    const auto end = m.at("end_utc_us").get<std::int64_t>();
    require(cursor < end && m.at("periods").is_array());
    int clips = 0;
    for (const auto& span : m.at("periods")) {
        if (stop.stop_requested())
            throw std::system_error(std::make_error_code(std::errc::operation_canceled));
        const auto a = span.at("begin_utc_us").get<std::int64_t>(), b = span.at("end_utc_us").get<std::int64_t>();
        require(a == cursor && a < b && b <= end);
        cursor = b;
        if (span.at("state") == "gap") {
            require(!span.at("reason").get_ref<const std::string&>().empty());
            continue;
        }
        const auto file = "clip-" + std::to_string(++clips) + ".mp4";
        require(span.at("state") == "recorded" && span.at("file") == file);
        const auto source = parse_manifest(span.at("source"));
        require(source.recording.binding().point.to_string() == m.at("point_id").get_ref<const std::string&>() &&
                source.recording.block().site.to_string() == m.at("site_id").get_ref<const std::string&>() &&
                source.begin_us() <= a && b <= source.end_us());
        const auto digest = file_digest(dir / file, stop);
        require(span.at("sha256") == digest.sha256 && digest.bytes == span.at("size_bytes"));
        if (span.at("transform") == "original") {
            require(archive::digest_hex(source.sha256) == digest.sha256 && source.begin_us() == a &&
                    source.end_us() == b);
        } else if (v2 && span.at("transform") == "original_with_decode_context") {
            require(m.at("mode") == "original" && digest.sha256 == archive::digest_hex(source.sha256));
        } else
            require((span.at("transform") == "h264_frame_selection" ||
                     (v2 && span.at("transform") == "h264_masked_selection")) &&
                    span.at("frame_count") > 0);
        if (v2) {
            const bool original =
                span.at("transform") == "original" || span.at("transform") == "original_with_decode_context";
            require(span.at("codec") == (original ? source.tracks.front().codec : "h264"));
            require(span.at("masks").is_array() &&
                    (span.at("transform") == "h264_masked_selection") == !span.at("masks").empty());
            if (!span.at("audio").is_null()) {
                const auto& audio = span.at("audio");
                const auto name = "audio-" + std::to_string(clips) + ".wav";
                require(m.at("audio_requested") == true && audio.at("file") == name &&
                        audio.at("codec") == "pcm_s16le" && audio.at("channels") == 1 &&
                        audio.at("sample_rate") == domain::ArchiveSound::sample_rate);
                const auto ab = audio.at("begin_utc_us").get<std::int64_t>(),
                           ae = audio.at("end_utc_us").get<std::int64_t>();
                using Pcm = domain::ArchiveSound;
                require(a <= ab && ab < ae && ae <= b && (ae - ab) % Pcm::sample_period_us == 0);
                const auto d = file_digest(dir / name, stop);
                require(audio.at("sha256") == d.sha256 && audio.at("size_bytes") == d.bytes &&
                        d.bytes == 44 + Pcm::bytes_per_sample * ((ae - ab) / Pcm::sample_period_us));
                verify_wave(dir / name, d.bytes);
                files.insert(name);
            }
        }
        files.insert(file);
    }
    require(clips > 0 && cursor == end);
    for (const auto& entry : std::filesystem::directory_iterator(dir))
        require(files.erase(entry.path().filename().string()) == 1);
    require(files.empty());
    return {description, v2 ? m.at("mode").get<std::string>() : "selection",
            VerifiedFragment{m.at("point_id"), m.at("begin_utc_us"), m.at("end_utc_us")}};
}
} // namespace
VerifiedEvidence verify_evidence(const std::filesystem::path& dir, const TrustedExportKey& trusted,
                                 std::stop_token stop)
{
    return verify_directory(dir, trusted, true, stop);
}
} // namespace bacuri::vms::archive
