#pragma once

#include <concepts>
#include <cstddef>
#include <string_view>

namespace bacuri::vms::domain
{
// The JSON contract measures Unicode scalar values. The caller supplies decoded, valid UTF text.
template <typename Char>
    requires(std::same_as<Char, char> || std::same_as<Char, char16_t>)
constexpr bool fits_text(std::basic_string_view<Char> text, std::size_t limit)
{
    for (const auto unit : text) {
        if (unit == 0)
            return false;
        if constexpr (std::same_as<Char, char>) {
            if ((static_cast<unsigned char>(unit) & 0xc0U) == 0x80U)
                continue;
        } else if (unit >= 0xdc00 && unit <= 0xdfff) {
            continue;
        }
        if (limit == 0)
            return false;
        --limit;
    }
    return true;
}
} // namespace bacuri::vms::domain
