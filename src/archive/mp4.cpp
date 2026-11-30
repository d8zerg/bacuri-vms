#include "archive/mp4.hpp"
#include <unistd.h>
#include <sodium.h>
#include <array>
#include <cerrno>
#include <span>
#include <stdexcept>
#include <string_view>
#include <system_error>

namespace bacuri::vms::archive
{
namespace
{
struct Box {
    std::string type;
    std::uint64_t content, end;
};

std::uint64_t read_big_endian(std::span<const unsigned char> bytes)
{
    std::uint64_t value{};
    for (const auto byte : bytes)
        value = (value << 8) | byte;
    return value;
}

Box read_box(int fd, std::uint64_t offset, std::uint64_t limit)
{
    std::array<unsigned char, 16> header{};
    if (limit - offset < 8) {
        throw std::invalid_argument("Truncated MP4 header");
    }
    const auto count = pread(fd, header.data(), header.size(), static_cast<off_t>(offset));
    if (count < 0) {
        throw std::system_error(errno, std::generic_category(), "Cannot read MP4 header");
    }
    if (count < 8) {
        throw std::invalid_argument("Truncated MP4 header");
    }
    const std::span bytes(header);
    std::uint64_t length = read_big_endian(bytes.first<4>());
    const std::uint64_t prefix = length == 1 ? 16 : 8;
    if (prefix == 16) {
        if (count < 16) {
            throw std::invalid_argument("Truncated MP4 extended size");
        }
        length = read_big_endian(bytes.last<8>());
    }
    if (length < prefix || length > limit - offset) {
        throw std::invalid_argument("Invalid MP4 box size");
    }
    return {std::string(reinterpret_cast<const char*>(header.data() + 4), 4), offset + prefix, offset + length};
}

bool contains_box(int fd, const Box& parent, std::string_view type)
{
    for (auto offset = parent.content; offset < parent.end;) {
        const auto child = read_box(fd, offset, parent.end);
        if (child.type == type) {
            return true;
        }
        offset = child.end;
    }
    return false;
}
} // namespace

MediaDigest digest_media(int fd, std::stop_token stop)
{
    crypto_hash_sha256_state state{};
    crypto_hash_sha256_init(&state);
    std::array<unsigned char, 64uz * 1024> buffer{};
    std::int64_t total{};
    for (;;) {
        if (stop.stop_requested())
            throw std::system_error(std::make_error_code(std::errc::operation_canceled));
        auto count = read(fd, buffer.data(), buffer.size());
        if (count < 0 && errno == EINTR) {
            continue;
        }
        if (count < 0) {
            throw std::system_error(errno, std::generic_category(), "Cannot read archive media");
        }
        if (count == 0) {
            break;
        }
        crypto_hash_sha256_update(&state, buffer.data(), static_cast<unsigned long long>(count));
        total += count;
    }
    std::array<unsigned char, crypto_hash_sha256_BYTES> hash{};
    std::array<char, crypto_hash_sha256_BYTES * 2 + 1> hex{};
    crypto_hash_sha256_final(&state, hash.data());
    sodium_bin2hex(hex.data(), hex.size(), hash.data(), hash.size());
    return {total, hex.data()};
}

FragmentLayout verify_fragment_layout(int fd, std::uint64_t size)
{
    FragmentLayout result{};
    bool initialized{}, fragment{}, media{}, indexed{};
    for (std::uint64_t offset = 0; offset < size;) {
        const auto box = read_box(fd, offset, size);
        if (offset == 0 && box.type != "ftyp") {
            throw std::invalid_argument("Missing MP4 type");
        }
        if (box.type == "moov") {
            initialized = contains_box(fd, box, "trak") && contains_box(fd, box, "mvex");
        }
        if (box.type == "moof") {
            if (!result.media_begin) {
                result.media_begin = offset;
            }
            fragment = initialized && contains_box(fd, box, "traf");
        }
        if (box.type == "mdat") {
            media = fragment && box.content < box.end;
        }
        if (box.type == "mfra") {
            result.media_end = offset;
            indexed = media && box.end == size && contains_box(fd, box, "tfra") && contains_box(fd, box, "mfro");
        }
        offset = box.end;
    }
    if (!indexed) {
        throw std::invalid_argument("Missing fMP4 initialization, media or random-access index");
    }
    return result;
}
} // namespace bacuri::vms::archive
