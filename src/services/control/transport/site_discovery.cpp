#include "site_discovery.hpp"

#include <gio/gio.h>
#include <chrono>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <thread>
#include <vector>

namespace bacuri::vms::control
{
namespace
{
using Reply = std::unique_ptr<GVariant, decltype(&g_variant_unref)>;
constexpr auto avahi = "org.freedesktop.Avahi";
constexpr auto group = "org.freedesktop.Avahi.EntryGroup";
Reply call(GDBusConnection* bus, const char* path, const char* interface, const char* method, GVariant* args)
{
    GError* error{};
    Reply result{g_dbus_connection_call_sync(bus, avahi, path, interface, method, args, nullptr,
                                             G_DBUS_CALL_FLAGS_NONE, 3000, nullptr, &error),
                 g_variant_unref};
    if (!result) {
        std::string message = error->message;
        g_error_free(error);
        throw std::runtime_error(message);
    }
    return result;
}
void wait(std::stop_token stop, int seconds)
{
    for (int i = 0; i < seconds * 5 && !stop.stop_requested(); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
}
} // namespace
void publish_site(std::stop_token stop, const std::string& origin, const std::string& browser_host,
                  const std::string& encoded_name, const std::string& id)
{
    std::unique_ptr<GUri, decltype(&g_uri_unref)> uri{g_uri_parse(origin.c_str(), G_URI_FLAGS_NONE, nullptr),
                                                      g_uri_unref};
    std::unique_ptr<char, decltype(&g_free)> name{g_uri_unescape_string(encoded_name.c_str(), nullptr), g_free};
    if (!uri || !g_uri_get_host(uri.get()) || !name || !*name || strlen(name.get()) > 240)
        return;
    const std::string host = g_uri_get_host(uri.get());
    const int port = g_uri_get_port(uri.get()) < 0 ? 443 : g_uri_get_port(uri.get());
    std::string last_error;
    while (!stop.stop_requested()) {
        try {
            std::unique_ptr<char, decltype(&g_free)> address{
                g_dbus_address_get_for_bus_sync(G_BUS_TYPE_SYSTEM, nullptr, nullptr), g_free};
            if (!address)
                throw std::runtime_error("System bus is unavailable");
            constexpr auto flags = static_cast<GDBusConnectionFlags>(
                G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT | G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION);
            std::unique_ptr<GDBusConnection, decltype(&g_object_unref)> bus{
                g_dbus_connection_new_for_address_sync(address.get(), flags, nullptr, nullptr, nullptr),
                g_object_unref};
            if (!bus)
                throw std::runtime_error("System bus is unavailable");
            g_dbus_connection_set_exit_on_close(bus.get(), false);
            auto entry = call(bus.get(), "/", "org.freedesktop.Avahi.Server", "EntryGroupNew", nullptr);
            const char* path{};
            g_variant_get(entry.get(), "(&o)", &path);
            try {
                if (g_hostname_is_ip_address(host.c_str()) && browser_host != host) {
                    // AVAHI_PUBLISH_NO_REVERSE leaves the host's existing reverse record intact.
                    call(bus.get(), path, group, "AddAddress",
                         g_variant_new("(iiuss)", -1, -1, 16u, browser_host.c_str(), host.c_str()));
                }
                GVariantBuilder txt;
                g_variant_builder_init(&txt, G_VARIANT_TYPE("aay"));
                auto fields = std::vector<std::string>{"id=" + id, "name=" + std::string(name.get()),
                                                       "host=" + host.substr(0, 240)};
                if (host.size() > 240)
                    fields.push_back("suffix=" + host.substr(240));
                for (const auto& field : fields) {
                    g_variant_builder_add_value(&txt, g_variant_new_fixed_array(G_VARIANT_TYPE_BYTE, field.data(),
                                                                                field.size(), sizeof(guint8)));
                }
                call(bus.get(), path, group, "AddService",
                     g_variant_new("(iiussssq@aay)", -1, -1, 0u, ("Bacuri " + id).c_str(), "_bacuri-vms._tcp",
                                   "local", "", port, g_variant_builder_end(&txt)));
                call(bus.get(), path, group, "Commit", nullptr);
                while (!stop.stop_requested()) {
                    auto state = call(bus.get(), path, group, "GetState", nullptr);
                    int status{};
                    g_variant_get(state.get(), "(i)", &status);
                    if (status >= 3)
                        throw std::runtime_error("DNS-SD name conflict or publication failure");
                    if (status == 2)
                        last_error.clear();
                    wait(stop, 5);
                }
            } catch (...) {
                try {
                    call(bus.get(), path, group, "Free", nullptr);
                } catch (const std::exception&) {
                }
                throw;
            }
            call(bus.get(), path, group, "Free", nullptr);
        } catch (const std::exception& e) {
            if (last_error != e.what())
                std::fprintf(stderr, "Site discovery: %s\n", e.what());
            last_error = e.what();
            wait(stop, 5);
        }
    }
}
} // namespace bacuri::vms::control
