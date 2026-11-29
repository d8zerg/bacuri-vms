#pragma once

#include <string>

namespace bacuri::vms::setup
{
struct Endpoint {
    std::string host, authority, browser_host, san;
    bool ip{};
};
Endpoint endpoint(std::string host);
std::string choose_host();
std::string encoded_name(const std::string& fallback, bool interactive);
} // namespace bacuri::vms::setup
