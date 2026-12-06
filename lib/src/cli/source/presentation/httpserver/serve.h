#pragma once

#include <chrono>
#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include "httpserver/handler.h"
#include "httpserver/http_types.h"
#include "httpserver/mux.h"
#include "httpserver/serve_counters.h"

/// The listener, and the bind policy in front of it.
///
/// **This is the one translation unit in the whole library that may reference
/// `listen()` and `accept()`.** The no-listen symbol check
/// (`tests/scripts/cmake/no_listen_symbols.cmake`) allow-lists this file's object by name
/// and fails the build if any other object -- ours or a third party's -- ever
/// references either. Only `apogee serve` owns a port; that rule is enforced,
/// and this file is its single, reviewed exception.
namespace apogee::httpserver {

struct BindOptions {
    /// Loopback by default. A non-loopback host exposes the inference plane
    /// -- unauthenticated by design, for OpenAI-client compatibility -- to
    /// the network, and is refused unless `allow_remote` says the operator
    /// meant it. Server deployments always pass it; the default exists so
    /// nobody exposes a model by omitting a flag.
    std::string host = "127.0.0.1";
    /// 0 asks the OS for a free port; the chosen one is reported through
    /// `ServeOptions::on_listening`.
    int port = 8080;
    bool allow_remote = false;
    /// The config file, when the host came from its `serve.bind` rather
    /// than `--bind` or the default (62c): a refusal then names the key and
    /// the file.
    std::string bind_from_config{};
};

/// Why `bind` is refused, or empty when it is permitted. **Fail-closed**: an
/// unrecognisable host is not loopback, and so needs `allow_remote`.
[[nodiscard]] std::string bind_refusal(const BindOptions& bind);

/// Whether the mux's request gate checks `Host` under `bind` (57n): on a
/// loopback bind, unless `allow_remote` says the operator's reverse proxy
/// and access control own the name the server is reached by. A same-host
/// proxy forwards the client's `Host` (`api.example.com`), which only that
/// switch lets through; a non-loopback bind needs the switch anyway. Without the
/// check there is no rebinding protection -- a rebinding page's `Origin` is
/// its own `Host` -- and the `Origin` check alone refuses a page from
/// another site.
[[nodiscard]] bool host_check_applies(const BindOptions& bind);

/// The largest request body accepted: images arrive as data URIs.
inline constexpr std::size_t kMaxPayloadBytes = std::size_t{64} * 1024 * 1024;

/// What the listener speaks TLS with (59a): the identity's certificate and
/// private key, PEM. The key is handed to the TLS library and nowhere else.
struct TlsMaterial {
    std::string certificate_pem{};
    std::string private_key_pem{};
};

struct ServeOptions {
    BindOptions bind;
    std::chrono::minutes session_ttl{60};
    std::chrono::seconds sweep_interval{60};
    /// Set, the listener is httplib's TLS server over mbedTLS; unset, plain
    /// HTTP (a loopback bind under `--tls auto`, or `--tls off`).
    std::optional<TlsMaterial> tls;
    /// Called once the port is bound, with the scheme (`http` or `https`)
    /// and the actual port.
    std::function<void(std::string_view scheme, const std::string& host, int port)> on_listening;
    /// One line per request, when set.
    std::function<void(std::string_view line)> on_log;
    /// Set, the listener counts into it (62a): a connection from its accept
    /// to its close, a request while its handler or its streamed body runs.
    /// Non-owning; it outlives the run.
    ServeCounters* counters = nullptr;
    /// Set, SIGHUP asks for it (62b) -- a server whose stderr is not a
    /// terminal, the daemon convention: the signal's handler only raises a
    /// flag, and a watcher thread calls this. Unset, SIGHUP stops the server
    /// as Ctrl-C does (its terminal closed). Either way a SIGHUP ignored when
    /// the server started (`nohup`) stays ignored. POSIX only.
    std::function<void()> on_hangup;
};

/// Serves until SIGINT/SIGTERM or `stop_serving()`.
///
/// Refuses the bind (throws std::runtime_error) when the policy says no or
/// the address cannot be bound; returns normally on a clean stop. Idle
/// sessions are swept on a background thread for as long as it runs. The
/// bind reaches the mux as one fact, `host_check_applies`, which turns its
/// request gate's `Host` check on (57n).
void run_server(Mux& mux, Handler& handler, const ServeOptions& options);

/// Stops the running server, from any thread. Safe when none is running.
void stop_serving() noexcept;

/// Ctrl-C and SIGTERM (and SIGHUP, unless it reloads) stop the server
/// while one of these lives --
/// `run_server` holds one for as long as it serves -- and what was there
/// before is put back when it goes.
///
/// Every signal is a stop, however many arrive: a second Ctrl-C is a second
/// (harmless) stop, and an in-flight turn still finishes before the pool
/// joins. On Windows, whose C runtime puts a signal back to its default
/// action before calling the handler, the handler stands itself again
/// (`platform::rearm_signal`), so the second Ctrl-C no longer kills the
/// server mid-turn (57j).
class StopOnSignals {
public:
    /// `hangup_reloads`: SIGHUP raises the reload flag `take_hangup` reads
    /// (62b); otherwise it stops like the others.
    explicit StopOnSignals(bool hangup_reloads = false);
    ~StopOnSignals();

    StopOnSignals(const StopOnSignals&) = delete;
    StopOnSignals& operator=(const StopOnSignals&) = delete;
    StopOnSignals(StopOnSignals&&) = delete;
    StopOnSignals& operator=(StopOnSignals&&) = delete;

private:
    void (*previous_int_)(int) = nullptr;
    void (*previous_term_)(int) = nullptr;
    void (*previous_hup_)(int) = nullptr;
    bool hup_installed_ = false;
};

/// Whether a SIGHUP asked for a reload since the last call (62b), clearing
/// the flag.
[[nodiscard]] bool take_hangup() noexcept;

/// Whether this platform has SIGHUP at all (62b): POSIX does, Windows not.
[[nodiscard]] bool hangup_supported() noexcept;

}  // namespace apogee::httpserver
