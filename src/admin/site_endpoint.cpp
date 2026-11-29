#include "site_endpoint.hpp"

#include <gio/gio.h>
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netdb.h>
#include <unistd.h>
#include <algorithm>
#include <array>
#include <fstream>
#include <iostream>
#include <memory>
#include <regex>
#include <map>
#include <set>
#include <vector>
#include <stdexcept>

namespace bacuri::vms::setup
{
Endpoint endpoint(std::string host)
{
    std::array<unsigned char, 16> bytes{};
    for (int family : {AF_INET, AF_INET6}) {
        if (inet_pton(family, host.c_str(), bytes.data()) != 1)
            continue;
        std::unique_ptr<GInetAddress, decltype(&g_object_unref)> ip{g_inet_address_new_from_string(host.c_str()),
                                                                    g_object_unref};
        if (!ip || g_inet_address_get_is_loopback(ip.get()) || g_inet_address_get_is_any(ip.get()) ||
            g_inet_address_get_is_link_local(ip.get()) || g_inet_address_get_is_multicast(ip.get()) ||
            (family == AF_INET6 && std::all_of(bytes.begin(), bytes.begin() + 10, [](auto b) { return b == 0; }) &&
             bytes[10] == 255 && bytes[11] == 255))
            throw std::invalid_argument("Select a LAN address");
        char normalized[INET6_ADDRSTRLEN]{};
        inet_ntop(family, bytes.data(), normalized, sizeof(normalized));
        host = normalized;
        std::string alias = "bacuri-";
        constexpr std::string_view hex = "0123456789abcdef";
        for (size_t i = 0; i < (family == AF_INET ? 4u : 16u); ++i) {
            alias += hex[bytes[i] >> 4];
            alias += hex[bytes[i] & 15];
        }
        alias += ".local";
        return {host, family == AF_INET ? host : "[" + host + "]", alias, "IP:" + host + ",DNS:" + alias, true};
    }
    std::ranges::transform(host, host.begin(), [](char c) { return g_ascii_tolower(c); });
    if (host.ends_with('.'))
        host.pop_back();
    static const std::regex dns("([a-z0-9]([a-z0-9-]{0,61}[a-z0-9])?\\.)+[a-z]([a-z0-9-]{0,61}[a-z0-9])?");
    if (host.size() > 253 || !std::regex_match(host, dns) || host.ends_with(".localhost") ||
        host == "localhost.localdomain")
        throw std::invalid_argument("Select a fully qualified DNS name or a LAN IP address");
    return {host, host, host, "DNS:" + host, false};
}

namespace
{
using Choice = std::pair<std::string, std::string>;
std::vector<Choice> local_endpoints()
{
    ifaddrs* raw{};
    if (getifaddrs(&raw))
        throw std::runtime_error("Cannot read host interfaces");
    std::unique_ptr<ifaddrs, decltype(&freeifaddrs)> interfaces(raw, freeifaddrs);
    std::map<std::string, std::string> addresses;
    std::set<std::string> names;
    auto numeric = [](const sockaddr* sa, socklen_t size) {
        char value[NI_MAXHOST]{};
        return getnameinfo(sa, size, value, sizeof(value), nullptr, 0, NI_NUMERICHOST) ? std::string{}
                                                                                       : std::string(value);
    };
    for (auto* i = raw; i; i = i->ifa_next) {
        if (!i->ifa_addr || !(i->ifa_flags & IFF_UP) || (i->ifa_flags & IFF_LOOPBACK))
            continue;
        const std::string_view device{i->ifa_name};
        if (device == "docker0" || (device.size() == 15 && device.starts_with("br-") &&
                                    device.substr(3).find_first_not_of("0123456789abcdef") == device.npos))
            continue;
        const int family = i->ifa_addr->sa_family;
        if (family != AF_INET && family != AF_INET6)
            continue;
        auto addr = numeric(i->ifa_addr, family == AF_INET ? sizeof(sockaddr_in) : sizeof(sockaddr_in6));
        try {
            addresses.emplace(endpoint(addr).host, device);
        } catch (const std::invalid_argument&) {
        }
    }
    char hostname[256]{};
    if (!gethostname(hostname, sizeof(hostname) - 1)) {
        std::vector<std::string> candidates{hostname};
        if (!candidates.front().contains('.'))
            candidates.push_back(candidates.front() + ".local");
        for (const auto& candidate : candidates) {
            addrinfo hints{};
            hints.ai_flags = AI_CANONNAME;
            hints.ai_socktype = SOCK_STREAM;
            addrinfo* result{};
            if (getaddrinfo(candidate.c_str(), nullptr, &hints, &result))
                continue;
            std::unique_ptr<addrinfo, decltype(&freeaddrinfo)> owned(result, freeaddrinfo);
            const auto name = result->ai_canonname ? result->ai_canonname : candidate;
            for (auto* i = result; i; i = i->ai_next)
                if (addresses.contains(numeric(i->ai_addr, i->ai_addrlen))) {
                    try {
                        auto e = endpoint(name);
                        if (!e.ip)
                            names.insert(e.host);
                    } catch (const std::invalid_argument&) {
                    }
                    break;
                }
        }
    }
    std::vector<Choice> choices;
    for (const auto& name : names)
        choices.emplace_back(name, "DNS");
    choices.insert(choices.end(), addresses.begin(), addresses.end());
    return choices;
}
} // namespace
std::string choose_host()
{
    auto choices = local_endpoints();
    std::ifstream input("/dev/tty");
    std::ofstream tty("/dev/tty");
    if (!tty || !input)
        throw std::runtime_error("Specify the site DNS name or IP for unattended setup");
    tty << "Site DNS name or LAN IP\n";
    for (size_t i = 0; i < choices.size(); ++i)
        tty << i + 1 << ") " << choices[i].first << " (" << choices[i].second << ")" << '\n';
    const bool first = !choices.empty() && (choices.size() == 1 || !endpoint(choices.front().first).ip);
    tty << (first ? "Enter a number or address [1]: " : "Enter a number or address: ") << std::flush;
    std::string choice;
    if (!std::getline(input, choice))
        throw std::runtime_error("No site address selected");
    if (choice.empty() && first)
        return choices.front().first;
    for (size_t i = 0; i < choices.size(); ++i)
        if (choice == std::to_string(i + 1))
            return choices[i].first;
    return endpoint(choice).host;
}
std::string encoded_name(const std::string& fallback, bool interactive)
{
    const auto* configured = g_getenv("BACURI_SITE_NAME");
    auto name = configured && *configured ? std::string(configured) : fallback;
    if (interactive && (!configured || !*configured)) {
        std::ifstream input("/dev/tty");
        std::ofstream output("/dev/tty");
        output << "Site display name [" << fallback << "]: " << std::flush;
        std::string label;
        if (!std::getline(input, label))
            throw std::runtime_error("No site name supplied");
        if (!label.empty())
            name = label;
    }
    if (name.find_first_not_of(" ") == std::string::npos || name.size() > 240 ||
        !g_utf8_validate(name.c_str(), -1, nullptr) ||
        std::ranges::any_of(name, [](char c) { return g_ascii_iscntrl(c); }))
        throw std::invalid_argument("Invalid site display name");
    std::unique_ptr<char, decltype(&g_free)> encoded(g_uri_escape_string(name.c_str(), nullptr, false), g_free);
    return encoded.get();
}
} // namespace bacuri::vms::setup
