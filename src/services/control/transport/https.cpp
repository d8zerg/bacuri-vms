#include "services/control/transport/https.hpp"
#include "services/control/transport/alert_socket.hpp"
#include "application/control_api/api.hpp"
#include "observability/metrics.hpp"
#include "platform/identifiers.hpp"

#include <boost/asio/as_tuple.hpp>
#include <boost/asio/awaitable.hpp>
#include <boost/asio/co_spawn.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/signal_set.hpp>
#include <boost/asio/ssl.hpp>
#include <boost/asio/thread_pool.hpp>
#include <boost/asio/use_awaitable.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>

#include <csignal>
#include <set>
#include <utility>

namespace bacuri::vms::control
{
namespace
{
namespace net = boost::asio;
namespace beast = boost::beast;
namespace ssl = net::ssl;
using tcp = net::ip::tcp;

using namespace std::chrono_literals;

constexpr auto io_timeout = 5s;
constexpr std::size_t max_connections = 36;
constexpr unsigned max_requests_per_connection = 100;

const char* name(Workload workload)
{
    switch (workload) {
    case Workload::credential:
        return "credential";
    case Workload::long_running:
        return "long_running";
    case Workload::interactive:
        break;
    }
    return "interactive";
}

// Handling time from the complete request to the ready response, by workload and status class.
void observe(Workload workload, unsigned status, std::chrono::steady_clock::duration elapsed)
{
    auto& registry = observability::Registry::process();
    const observability::Labels labels{{"workload", name(workload)}};
    registry
        .histogram({.name = "bacuri_http_request_duration_seconds", .help = "Time to handle an HTTPS request."},
                   observability::interaction_buckets, labels)
        .observe(elapsed);
    registry
        .counter({.name = "bacuri_http_responses_total", .help = "HTTPS responses by workload and status class."},
                 {{"workload", name(workload)}, {"status", std::to_string(status / 100) + "xx"}})
        .increment();
}

struct Workers {
    net::thread_pool interactive{8};
    net::thread_pool credential{2};
    net::thread_pool long_running{4};

    net::thread_pool& operator[](Workload workload)
    {
        switch (workload) {
        case Workload::credential:
            return credential;
        case Workload::long_running:
            return long_running;
        case Workload::interactive:
            break;
        }
        return interactive;
    }
    void join()
    {
        interactive.join();
        credential.join();
        long_running.join();
    }
};

net::awaitable<Response> process(const HttpHandler& handler, const Request& request, const std::string& peer)
{
    co_return handler(request, peer);
}

net::awaitable<MediaChunk> read_chunk(MediaBody& body)
{
    co_return body.next();
}

net::awaitable<void> send_media(TlsStream& stream, net::thread_pool& workers, Response& response)
{
    auto& transport = beast::get_lowest_layer(stream);
    transport.socket().set_option(net::socket_base::send_buffer_size{64 * 1024});
    response.content_length(response.media_size);
    http::response<http::empty_body> header{response.base()};
    auto remaining = response.media_size;
    bool started = false;
    while (remaining) {
        auto chunk = co_await net::co_spawn(workers, read_chunk(*response.media), net::use_awaitable);
        if (chunk.bytes.empty() || chunk.bytes.size() > remaining ||
            std::chrono::steady_clock::now() >= chunk.deadline) {
            throw std::runtime_error("Archive stream interrupted");
        }
        transport.expires_at(chunk.deadline);
        if (!started) {
            co_await http::async_write(stream, header, net::use_awaitable);
            started = true;
        }
        co_await net::async_write(stream, net::buffer(chunk.bytes), net::use_awaitable);
        remaining -= chunk.bytes.size();
    }
}

constexpr unsigned max_body_bytes = 6 * 1024 * 1024;

bool take_resource(std::string_view& path, std::string_view prefix)
{
    if (!path.starts_with(prefix) || !platform::canonical_id(path.substr(prefix.size(), 36)))
        return false;
    path.remove_prefix(prefix.size() + 36);
    return true;
}

unsigned request_body_limit(http::verb method, std::string_view target)
{
    auto path = target.substr(0, target.find('?'));
    if (take_resource(path, "/api/v1/sites/")) {
        if (method == http::verb::post && path == "/maps/plans")
            return max_body_bytes;
        // A case may carry 32 materials with 64 bookmarks each, including JSON-escaped Unicode.
        if ((method == http::verb::post && path == "/investigation-assignees") ||
            (method == http::verb::put && take_resource(path, "/investigations/") && path.empty()))
            return 4 * 1024 * 1024;
        if (method == http::verb::put && take_resource(path, "/maps/sources/") && path == "/chunks")
            return 1024 * 1024;
    } else if (method == http::verb::post && take_resource(path, "/api/v1/media-sessions/") && path == "/offer") {
        return 65536;
    }
    return 32768;
}

net::awaitable<void> exchange(std::shared_ptr<TlsStream> connection, Workers& workers, const HttpHandler& handler,
                              const WorkloadClassifier& classify)
{
    auto& stream = *connection;
    auto& transport = beast::get_lowest_layer(stream);
    const auto peer = transport.socket().remote_endpoint().address().to_string();
    transport.expires_after(io_timeout);
    co_await stream.async_handshake(ssl::stream_base::server, net::use_awaitable);
    beast::flat_buffer buffer;
    for (unsigned sequence = 1; sequence <= max_requests_per_connection; ++sequence) {
        http::request_parser<http::string_body> parser;
        parser.header_limit(8192);
        parser.body_limit(max_body_bytes);
        transport.expires_after(io_timeout);
        auto [error, header_size] =
            co_await http::async_read_header(stream, buffer, parser, net::as_tuple(net::use_awaitable));
        if (error == http::error::end_of_stream || error == net::error::eof) {
            break;
        }

        const auto target = std::string_view{parser.get().target()};
        if (!error) {
            const auto limit = request_body_limit(parser.get().method(), target);
            parser.body_limit(limit);
            if (parser.content_length().value_or(0) > limit) {
                error = http::error::body_limit;
            }
        }
        Response response;
        auto expectation = parser.get()[http::field::expect];
        if (!error && !expectation.empty() && !beast::iequals(expectation, "100-continue")) {
            response = request_response();
            problem(response, Failure{ErrorCode::expectation_failed});
        } else {
            if (!error && !expectation.empty() && !parser.is_done()) {
                http::response<http::empty_body> interim{http::status::continue_, parser.get().version()};
                co_await http::async_write(stream, interim, net::use_awaitable);
            }
            if (!error && !parser.is_done()) {
                auto result = co_await http::async_read(stream, buffer, parser, net::as_tuple(net::use_awaitable));
                error = std::get<0>(result);
            }
            if (error) {
                if (error.category() != make_error_code(http::error::bad_method).category()) {
                    break;
                }
                response = request_response();
                const auto cause = error == http::error::body_limit     ? ErrorCode::payload_too_large
                                   : error == http::error::header_limit ? ErrorCode::headers_too_large
                                                                        : ErrorCode::invalid_request;
                problem(response, Failure{cause});
            } else {
                const auto request = parser.release();
                // Blocking database, camera and password operations run on the pool of their workload.
                const auto workload = classify(request);
                auto& pool = workers[workload];
                const auto started = std::chrono::steady_clock::now();
                response = co_await net::co_spawn(pool, process(handler, request, peer), net::use_awaitable);
                observe(workload, response.result_int(), std::chrono::steady_clock::now() - started);
                if (response.alerts) {
                    co_await stream_alerts(connection, workers.interactive, request, std::move(response.alerts));
                    co_return;
                }
                response.version(request.version());
                response.keep_alive(request.keep_alive() && sequence < max_requests_per_connection);
                if (response.media) {
                    co_await send_media(stream, pool, response);
                } else {
                    response.prepare_payload();
                    transport.expires_after(io_timeout);
                    co_await http::async_write(stream, response, net::use_awaitable);
                }
                if (response.keep_alive()) {
                    continue;
                }
                break;
            }
        }
        response.keep_alive(false);
        response.prepare_payload();
        transport.expires_after(io_timeout);
        co_await http::async_write(stream, response, net::use_awaitable);
        break;
    }
    transport.expires_after(io_timeout);
    co_await stream.async_shutdown(net::as_tuple(net::use_awaitable));
}

using Connections = std::set<std::shared_ptr<TlsStream>>;

net::awaitable<void> accept_connections(tcp::acceptor& listener, ssl::context& tls, Connections& active,
                                        Workers& workers, const HttpHandler& handler,
                                        const WorkloadClassifier& classify)
{
    while (listener.is_open()) {
        auto socket = co_await listener.async_accept(net::use_awaitable);
        if (!listener.is_open()) {
            co_return;
        }
        if (active.size() >= max_connections) {
            continue;
        }
        auto stream = std::make_shared<TlsStream>(std::move(socket), tls);
        active.insert(stream);
        net::co_spawn(listener.get_executor(), exchange(stream, workers, handler, classify),
                      [&active, stream](const std::exception_ptr&) { active.erase(stream); });
    }
}
} // namespace

void listen_https(const HttpsSettings& settings, const HttpHandler& handler, const WorkloadClassifier& workload)
{
    net::io_context io{1};
    ssl::context tls{ssl::context::tls_server};
    if (SSL_CTX_set_min_proto_version(tls.native_handle(), TLS1_2_VERSION) != 1) {
        throw std::runtime_error("Cannot set minimum TLS version");
    }
    tls.use_certificate_chain_file(settings.certificate_chain);
    tls.use_private_key_file(settings.private_key, ssl::context::pem);
    if (SSL_CTX_check_private_key(tls.native_handle()) != 1) {
        throw std::runtime_error("Invalid TLS key pair");
    }

    Workers workers;
    tcp::acceptor listener{io, {net::ip::make_address(settings.address), settings.port}};
    Connections active;
    net::signal_set signals{io, SIGINT, SIGTERM};
    signals.async_wait([&](const boost::system::error_code&, int) {
        listener.close();
        for (const auto& stream : active) {
            beast::get_lowest_layer(*stream).close();
        }
    });
    std::exception_ptr listener_error;
    net::co_spawn(io, accept_connections(listener, tls, active, workers, handler, workload),
                  [&](std::exception_ptr error) {
                      if (listener.is_open()) {
                          listener_error = std::move(error);
                          signals.cancel();
                      }
                  });
    io.run();
    workers.join();
    if (listener_error) {
        std::rethrow_exception(listener_error);
    }
}
} // namespace bacuri::vms::control
