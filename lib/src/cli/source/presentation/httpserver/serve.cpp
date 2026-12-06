#include "httpserver/serve.h"

#include <httplib.h>

#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdint>
#include <exception>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>

#include "httpserver/device_auth.h"
#include "httpserver/http_types.h"
#include "httpserver/machine_link.h"
#include "httpserver/machine_sessions.h"
#include "httpserver/shutdown.h"
#include "platform/network.h"
#include "platform/platform.h"
#include "tls/identity.h"

namespace apogee::httpserver {
namespace {

/// How often the hangup watcher looks for a SIGHUP (62b).
constexpr std::chrono::milliseconds kHangupPoll{200};

/// The server a signal stops. One process serves one port.
std::atomic<httplib::Server*> active_server{nullptr};

/// Whether a `StopOnSignals` stands: the handler stands itself again only
/// then, never after the scope has put back what was there.
std::atomic<bool> signals_standing{false};

void on_signal(int signal) {
    // Windows took the handler down to call it: stood again, the next Ctrl-C
    // is another stop rather than the default action (57j).
    if (signals_standing.load()) {
        platform::rearm_signal(signal, on_signal);
    }
    stop_serving();
}

/// A SIGHUP asked for a reload (62b): the handler only raises it.
std::atomic<bool> hangup_asked{false};

void on_hangup_signal(int signal) {
    (void)signal;
    hangup_asked.store(true);
}

std::string lower(std::string_view text) {
    std::string out{text};
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

HttpRequest translate(const httplib::Request& request) {
    HttpRequest out;
    out.method = request.method;
    out.path = request.path;
    for (const auto& [key, value] : request.params) {
        out.query.emplace(key, value);
    }
    for (const auto& [key, value] : request.headers) {
        out.headers[lower(key)] = value;
    }
    out.body = request.body;
    out.remote_address = request.remote_addr;
    return out;
}

void apply(HttpResponse out, httplib::Response& response) {
    response.status = out.status;
    for (const auto& [key, value] : out.headers) {
        response.set_header(key, value);
    }
    if (out.streamed()) {
        // The whole stream runs inside ONE provider call: the loop writes
        // frames as the model produces them, each `sink.write` going straight
        // to the socket, and `done()` ends the chunked body. A write that
        // fails tells the writer the client is gone.
        auto stream = std::make_shared<StreamBody>(std::move(out.stream));
        response.set_chunked_content_provider(
            out.content_type, [stream](std::size_t /*offset*/, httplib::DataSink& sink) {
                (*stream)([&sink](std::string_view piece) {
                    return sink.write(piece.data(), piece.size());
                });
                sink.done();
                return true;
            });
        return;
    }
    if (!out.body.empty()) {
        response.set_content(out.body, out.content_type);
    }
}

/// The machine mode over the network's WebSocket (59b).
constexpr std::string_view kMachinePath = "/v1/harness/machine";
/// How often a connection is pinged, and how many missed pongs drop it: a
/// phone that left the network is detached in well under a minute, and its
/// session runs on.
constexpr std::chrono::seconds kPingInterval{15};
constexpr int kMaxMissedPongs = 2;
/// The most a device that stopped reading may have queued before its
/// connection is dropped -- it comes back from its cursor.
constexpr std::size_t kMaxBacklog = std::size_t{32} * 1024 * 1024;
/// A WebSocket close reason is at most 123 bytes.
constexpr std::size_t kMaxCloseReason = 123;

bool asks_upgrade(const httplib::Request& request) {
    return lower(request.get_header_value("Upgrade")).find("websocket") != std::string::npos;
}

/// One paired device's connection over the upgraded socket: one text message
/// per JSONL line. Lines out go through a `QueuedSender`, so the relay never
/// waits on the device; the close is done by the connection's own thread, in
/// `receive`, after what was queued before it has gone.
class WebSocketLink final : public MachineLink {
public:
    WebSocketLink(httplib::ws::WebSocket& socket, const DeviceGate& gate, HttpRequest request,
                  std::string device)
        : socket_{socket},
          gate_{gate},
          request_{std::move(request)},
          device_{std::move(device)},
          sender_{[this](const std::string& line) { return socket_.send(line); }, kMaxBacklog,
                  [this] { close("this device stopped reading -- reconnect from your cursor"); }} {}

    bool send(std::string_view line) override {
        {
            const std::lock_guard lock{mutex_};
            if (closing_) {
                return false;
            }
        }
        return sender_.push(line);
    }

    LinkRead receive(std::string& line, std::chrono::milliseconds timeout) override {
        {
            const std::lock_guard lock{mutex_};
            if (closing_) {
                return LinkRead::Closed;
            }
        }
        if (shutdown_requested() || !socket_.is_open()) {
            return LinkRead::Closed;
        }
        socket_.set_read_timeout(timeout);
        switch (socket_.read(line)) {
            case httplib::ws::ReadResult::Text:
                return LinkRead::Line;
            case httplib::ws::ReadResult::Timeout:
                return LinkRead::Timeout;
            case httplib::ws::ReadResult::Binary:
                (void)send(
                    R"({"type":"net_refused","reason":"a line is a text message, not binary"})");
                return LinkRead::Timeout;
            case httplib::ws::ReadResult::Fail:
                break;
        }
        return LinkRead::Closed;
    }

    void close(std::string_view reason) override {
        const std::lock_guard lock{mutex_};
        if (!closing_) {
            closing_ = true;
            reason_ = std::string{reason.substr(0, kMaxCloseReason)};
        }
    }

    [[nodiscard]] std::string device() const override {
        return device_;
    }

    [[nodiscard]] bool admitted() override {
        return gate_.admit(request_).has_value();
    }

    [[nodiscard]] std::optional<secrets::DeviceView> credential() override {
        return gate_.admit(request_);
    }

    /// On the connection's own thread, as its handler returns: what was
    /// queued goes, then the close frame with its reason.
    void finish() {
        sender_.drain(std::chrono::seconds{2});
        sender_.stop();
        std::string reason;
        {
            const std::lock_guard lock{mutex_};
            reason = reason_.empty() ? std::string{"connection closed"} : reason_;
        }
        if (socket_.is_open()) {
            socket_.close(httplib::ws::CloseStatus::Normal, reason);
        }
    }

private:
    httplib::ws::WebSocket& socket_;
    const DeviceGate& gate_;
    HttpRequest request_;
    std::string device_;
    std::mutex mutex_;
    bool closing_ = false;
    std::string reason_;
    QueuedSender sender_;
};

/// Mounts the machine mode's WebSocket (59b): its upgrade gated before the
/// protocol switches -- the request gate and the device gate, `401` with no
/// upgrade for an unpaired caller -- then each connection served by the
/// relay on its own thread.
void mount_machine(httplib::Server& server, Mux& mux) {
    server.set_pre_routing_handler([&mux](const httplib::Request& request,
                                          httplib::Response& response) {
        if (!asks_upgrade(request)) {
            return httplib::Server::HandlerResponse::Unhandled;
        }
        const HttpRequest translated = translate(request);
        const std::optional<HttpResponse> refusal = request.path == kMachinePath
                                                        ? mux.upgrade_refusal(translated)
                                                        : std::optional{mux.dispatch(translated)};
        if (!refusal.has_value()) {
            return httplib::Server::HandlerResponse::Unhandled;
        }
        apply(*refusal, response);
        return httplib::Server::HandlerResponse::Handled;
    });
    server.WebSocket(std::string{kMachinePath}, [&mux](const httplib::Request& request,
                                                       httplib::ws::WebSocket& socket) {
        const HttpRequest translated = translate(request);
        const DeviceGate* gate = mux.device_gate();
        MachineSessions* sessions = mux.machine_sessions();
        const std::optional<secrets::DeviceView> device =
            gate == nullptr ? std::nullopt : gate->admit(translated);
        if (sessions == nullptr || !device.has_value()) {
            socket.close(httplib::ws::CloseStatus::PolicyViolation, "device revoked");
            return;
        }
        WebSocketLink link{socket, *gate, translated, device->name};
        sessions->serve(link);
        link.finish();
    });
    server.set_websocket_ping_interval(kPingInterval);
    server.set_websocket_max_missed_pongs(kMaxMissedPongs);
}

/// httplib's own pool, counting (62a): the listener enqueues one task per
/// accepted socket, which processes and closes it -- so a connection is open
/// from its enqueue to its task's end, one still waiting for a thread
/// included.
class CountingTaskQueue final : public httplib::TaskQueue {
public:
    explicit CountingTaskQueue(ServeCounters& counters)
        : counters_{counters},
          pool_{CPPHTTPLIB_THREAD_POOL_COUNT, CPPHTTPLIB_THREAD_POOL_MAX_COUNT} {}

    bool enqueue(std::function<void()> fn) override {
        counters_.open_connections.fetch_add(1);
        const bool queued = pool_.enqueue([this, task = std::move(fn)]() {
            const Closed closed{counters_};
            task();
        });
        if (!queued) {
            counters_.open_connections.fetch_sub(1);
        }
        return queued;
    }

    void shutdown() override {
        pool_.shutdown();
    }

    void on_idle() override {
        pool_.on_idle();
    }

private:
    /// The connection closes however its task ends.
    struct Closed {
        explicit Closed(ServeCounters& held) : counters{held} {}

        ~Closed() {
            counters.open_connections.fetch_sub(1);
        }

        Closed(const Closed&) = delete;
        Closed& operator=(const Closed&) = delete;
        Closed(Closed&&) = delete;
        Closed& operator=(Closed&&) = delete;
        ServeCounters& counters;
    };

    ServeCounters& counters_;
    httplib::ThreadPool pool_;
};

/// One request in flight, from its handler's start to its response's end --
/// a streamed body's last byte included.
class InFlight {
public:
    explicit InFlight(ServeCounters* counters) : counters_{counters} {
        if (counters_ != nullptr) {
            counters_->in_flight.fetch_add(1);
        }
    }

    ~InFlight() {
        if (counters_ != nullptr) {
            counters_->in_flight.fetch_sub(1);
        }
    }

    InFlight(const InFlight&) = delete;
    InFlight& operator=(const InFlight&) = delete;
    InFlight(InFlight&&) = delete;
    InFlight& operator=(InFlight&&) = delete;

private:
    ServeCounters* counters_;
};

}  // namespace

std::string bind_refusal(const BindOptions& bind) {
    if (bind.host.empty()) {
        return "--bind needs a host";
    }
    if (bind.port < 0 || bind.port > 65535) {
        return "--port must be between 0 and 65535";
    }
    if (is_loopback_host(bind.host) || bind.allow_remote) {
        return {};
    }
    if (!bind.bind_from_config.empty()) {
        return "refusing to bind " + bind.host + ": serve.bind in " + bind.bind_from_config +
               " is " + bind.host +
               ", and a non-loopback bind exposes the inference plane -- unauthenticated by "
               "design, for OpenAI-client compatibility -- to the network. Set "
               "serve.allow_remote true (or pass --allow-remote) to confirm this is a server "
               "deployment, or set serve.bind back to 127.0.0.1";
    }
    return "refusing to bind " + bind.host +
           ": a non-loopback bind exposes the inference plane -- unauthenticated by design, "
           "for OpenAI-client compatibility -- to the network. Re-run with --allow-remote to "
           "confirm this is a server deployment, or keep the default --bind 127.0.0.1";
}

bool host_check_applies(const BindOptions& bind) {
    return is_loopback_host(bind.host) && !bind.allow_remote;
}

void stop_serving() noexcept {
    // The flag first, so a stream blocked waiting for its next event sees it
    // on its next poll; then the socket, which ends the accept loop.
    request_shutdown();
    if (httplib::Server* server = active_server.load()) {
        server->stop();
    }
}

StopOnSignals::StopOnSignals(bool hangup_reloads) {
    signals_standing.store(true);
    previous_int_ = std::signal(SIGINT, on_signal);
    previous_term_ = std::signal(SIGTERM, on_signal);
#ifdef SIGHUP
    // A SIGHUP ignored at start (`nohup`) stays ignored (62b).
    previous_hup_ = std::signal(SIGHUP, hangup_reloads ? on_hangup_signal : on_signal);
    if (previous_hup_ == SIG_IGN) {
        (void)std::signal(SIGHUP, SIG_IGN);
    } else {
        hup_installed_ = true;
    }
#else
    (void)hangup_reloads;
#endif
}

StopOnSignals::~StopOnSignals() {
    signals_standing.store(false);
    (void)std::signal(SIGINT, previous_int_);
    (void)std::signal(SIGTERM, previous_term_);
#ifdef SIGHUP
    if (hup_installed_) {
        (void)std::signal(SIGHUP, previous_hup_);
    }
#endif
}

bool take_hangup() noexcept {
    return hangup_asked.exchange(false);
}

bool hangup_supported() noexcept {
#ifdef SIGHUP
    return true;
#else
    return false;
#endif
}

void run_server(Mux& mux, Handler& handler, const ServeOptions& options) {
    if (const std::string refusal = bind_refusal(options.bind); !refusal.empty()) {
        throw std::runtime_error(refusal);
    }
    // The request gate's Host check is for a loopback bind (57n): under
    // --allow-remote, loopback included, the operator's proxy owns the name
    // the server is reached by. Set before the first request, never after.
    mux.set_host_check(host_check_applies(options.bind));

    clear_shutdown();
    // TLS (59a): httplib's server over mbedTLS, its own send and receive
    // callbacks on the socket this file accepts -- mbedTLS's socket module is
    // compiled out, so nothing else in the link may listen or accept.
    std::unique_ptr<httplib::Server> owned;
    if (options.tls.has_value()) {
        tls::initialize_crypto();
        const httplib::SSLServer::PemMemory pem{
            .cert_pem = options.tls->certificate_pem.c_str(),
            .cert_pem_len = options.tls->certificate_pem.size() + 1,
            .key_pem = options.tls->private_key_pem.c_str(),
            .key_pem_len = options.tls->private_key_pem.size() + 1,
            .client_ca_pem = nullptr,
            .client_ca_pem_len = 0,
            .private_key_password = nullptr};
        auto secure = std::make_unique<httplib::SSLServer>(pem);
        if (!secure->is_valid()) {
            throw std::runtime_error(
                "could not start TLS with this identity (the certificate and key do not load)");
        }
        owned = std::move(secure);
    } else {
        owned = std::make_unique<httplib::Server>();
    }
    httplib::Server& server = *owned;
    server.set_payload_max_length(kMaxPayloadBytes);

    // Every method routes through the mux, which answers 404 and 405 itself
    // in the error shape a client library understands.
    ServeCounters* counters = options.counters;
    if (counters != nullptr) {
        server.new_task_queue = [counters]() -> httplib::TaskQueue* {
            // httplib owns and deletes what this returns (its listen loop
            // holds it in a unique_ptr).
            return std::make_unique<CountingTaskQueue>(*counters).release();
        };
    }
    const auto dispatch = [&mux, counters](const httplib::Request& request,
                                           httplib::Response& response) {
        auto in_flight = std::make_shared<InFlight>(counters);
        HttpResponse out = mux.dispatch(translate(request));
        if (out.streamed()) {
            // Held by the stream, so it counts until the body's last byte.
            out.stream = [held = std::move(in_flight),
                          stream = std::move(out.stream)](const WriteFn& write) { stream(write); };
        }
        apply(std::move(out), response);
    };
    if (mux.machine_sessions() != nullptr && mux.harness_mounted()) {
        mount_machine(server, mux);
    }
    server.Get(".*", dispatch);
    server.Post(".*", dispatch);
    server.Put(".*", dispatch);
    server.Patch(".*", dispatch);
    server.Delete(".*", dispatch);

    // What the library refuses before a handler runs -- a body over the
    // limit, a malformed request line -- still comes back as JSON.
    server.set_error_handler([](const httplib::Request& request, httplib::Response& response) {
        if (response.body.empty()) {
            apply(error_response(response.status,
                                 "request refused: " + request.method + " " + request.path,
                                 kNotFoundError),
                  response);
        }
    });
    server.set_exception_handler(
        [](const httplib::Request&, httplib::Response& response, std::exception_ptr error) {
            std::string what = "internal error";
            try {
                if (error) {
                    std::rethrow_exception(error);
                }
            } catch (const std::exception& e) {
                what = e.what();
            } catch (...) {
                what = "an exception that is not a std::exception";
            }
            apply(error_response(500, what, kServerError), response);
        });
    if (options.on_log) {
        server.set_logger(
            [&options](const httplib::Request& request, const httplib::Response& response) {
                options.on_log(request.method + " " + request.path + " -> " +
                               std::to_string(response.status));
            });
    }

    // One listener per port (62d): httplib's default option is SO_REUSEPORT,
    // under which a second serve on a taken port binds beside the first and
    // quietly splits its requests. A second listener now fails instead.
    server.set_socket_options([](socket_t socket) {
        (void)platform::set_exclusive_address(static_cast<std::intptr_t>(socket));
    });

    int port = options.bind.port;
    if (port == 0) {
        port = server.bind_to_any_port(options.bind.host);
        if (port < 0) {
            throw std::runtime_error("could not bind " + options.bind.host + " to a free port");
        }
    } else if (!server.bind_to_port(options.bind.host, port)) {
        const bool in_use = platform::last_error_address_in_use();
        throw std::runtime_error(
            "could not bind " + options.bind.host + ":" + std::to_string(port) +
            (in_use ? ": address already in use -- another server listens there"
                    : " (port in use, or not an address of this machine)"));
    }
    if (options.on_listening) {
        options.on_listening(options.tls.has_value() ? "https" : "http", options.bind.host, port);
    }

    // The sweeper: idle sessions leave the live set on a timer. A condition
    // variable rather than a sleep so shutdown does not wait out an interval.
    std::mutex sweep_mutex;
    std::condition_variable sweep_signal;
    bool sweep_stop = false;
    const std::chrono::seconds interval =
        options.sweep_interval.count() > 0 ? options.sweep_interval : std::chrono::seconds{1};
    std::thread sweeper{[&] {
        std::unique_lock<std::mutex> lock{sweep_mutex};
        while (!sweep_signal.wait_for(lock, interval, [&] { return sweep_stop; })) {
            lock.unlock();
            (void)handler.sessions().evict_idle(options.session_ttl);
            // A network machine session idles out the same way, never one
            // running a turn or waiting on a question (59b).
            if (MachineSessions* machine = mux.machine_sessions()) {
                (void)machine->evict_idle(options.session_ttl);
            }
            lock.lock();
        }
    }};

    // The hangup watcher (62b): the signal's handler only raises a flag;
    // this thread reloads, off the handler and off the accept loop.
    std::thread hangup_watch;
    if (options.on_hangup) {
        (void)take_hangup();
        hangup_watch = std::thread{[&] {
            std::unique_lock<std::mutex> lock{sweep_mutex};
            while (!sweep_signal.wait_for(lock, kHangupPoll, [&] { return sweep_stop; })) {
                if (take_hangup()) {
                    lock.unlock();
                    options.on_hangup();
                    lock.lock();
                }
            }
        }};
    }

    active_server.store(&server);
    bool clean = false;
    {
        const StopOnSignals signals{static_cast<bool>(options.on_hangup)};
        // Blocks until stop(). An in-flight turn finishes before the pool joins.
        clean = server.listen_after_bind();
    }
    active_server.store(nullptr);

    {
        const std::lock_guard<std::mutex> lock{sweep_mutex};
        sweep_stop = true;
    }
    sweep_signal.notify_all();
    sweeper.join();
    if (hangup_watch.joinable()) {
        hangup_watch.join();
    }

    if (!clean) {
        throw std::runtime_error("the listener failed");
    }
}

}  // namespace apogee::httpserver
