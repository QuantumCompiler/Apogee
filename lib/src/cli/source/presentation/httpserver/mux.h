#pragma once

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "httpserver/activity.h"
#include "httpserver/admin.h"
#include "httpserver/caller.h"
#include "httpserver/capabilities_route.h"
#include "httpserver/command_door.h"
#include "httpserver/device_auth.h"
#include "httpserver/handler.h"
#include "httpserver/http_types.h"
#include "httpserver/machine_sessions.h"
#include "httpserver/request_audit.h"

/// The route table, and the one gate in front of part of it.
///
/// A `Mux` maps a method and a path onto one handler method. It holds no
/// socket and starts no thread: the conformance suite drives it directly with
/// `HttpRequest`s, which is how every route is tested without a port.
/// `serve.cpp` is the only thing that puts a listener in front of it.
///
/// Two planes share the table. The public inference plane is open, for
/// OpenAI-client compatibility. The `/v1/admin/` prefix is the control plane:
/// mounted only when the mux is given an `AdminHandler` and a token, and
/// gated **before routing** -- an unauthenticated request under that prefix
/// is a `401` whether or not the path exists, so a probe learns nothing about
/// which routes there are. An authenticated one gets the ordinary `404` for a
/// missing path, which is what the parity test reads.
///
/// A third plane, since 59a: the **harness plane**, for the person's paired
/// devices. Mounted only when the mux is given a `DeviceGate` (`serve`
/// mounts it where TLS or loopback carries it), and gated by it -- the
/// `/v1/harness/` prefix before routing, as the admin prefix is, and every
/// row of the plane's own table wherever its path lies. Beside it, the
/// unauthenticated exchange that admits a device, `POST /v1/pair`.
/// `--devices-only` puts the inference plane behind the same gate.
///
/// In front of all of them, on every route, the **request gate** (57n): who may
/// reach the server at all. A page the user opens can aim `fetch` at
/// `127.0.0.1` with a CORS-safelisted body, and after a DNS rebinding can
/// read the reply too; the socket's peer is loopback either way, so the gate
/// reads what the browser cannot hide -- `Host` and `Origin` -- and refuses
/// with a `403` before any route runs, telling the caller nothing about them.
namespace apogee::httpserver {

/// One row of the table, for documentation checks and tests.
struct RouteSpec {
    std::string method;
    /// A path, with `{id}` standing for one non-empty segment.
    std::string pattern;
    /// Whether the row sits behind the bearer gate.
    bool admin = false;
    /// Whether the row is on the harness plane, behind the device gate.
    bool harness = false;
};

class Mux {
public:
    /// The public plane only.
    explicit Mux(Handler& handler);

    /// Both planes. `admin_token` is what a bearer must match.
    Mux(Handler& handler, AdminHandler& admin, std::string admin_token);

    /// Dispatches `request`: the request gate (`request_refusal`, a `403`),
    /// then -- with an activity table mounted (62e) -- one entry opened
    /// against the caller the gates resolved, counted by the response's
    /// outcome when it ends (a streamed body holding it to its last byte);
    /// `GET /v1/admin/activity` and `/v1/admin/status` only touch the admin
    /// row. Then
    /// the bearer gate for the admin prefix, then the matching
    /// handler's response, a 405 with an `Allow` header when the path exists
    /// but the method does not, or a 404 -- every one of them in the OpenAI
    /// error shape.
    [[nodiscard]] HttpResponse dispatch(const HttpRequest& request) const;

    /// Every route this server can answer, both planes.
    [[nodiscard]] static std::vector<RouteSpec> routes();

    [[nodiscard]] bool admin_mounted() const noexcept {
        return admin_ != nullptr;
    }

    /// Mounts the harness plane and the exchange (59a) behind `gate`, which
    /// outlives the mux. Before the first request.
    void mount_harness(const DeviceGate& gate) noexcept {
        devices_ = &gate;
    }

    [[nodiscard]] bool harness_mounted() const noexcept {
        return devices_ != nullptr;
    }

    /// Mounts the machine mode over the network (59b) on the harness plane:
    /// `GET /v1/harness/machine` (the WebSocket `serve.cpp` upgrades) and
    /// its listing. `sessions` outlives the mux. Before the first request.
    void mount_machine(MachineSessions& sessions) noexcept {
        machine_ = &sessions;
    }

    [[nodiscard]] MachineSessions* machine_sessions() const noexcept {
        return machine_;
    }

    /// Mounts the command door (59d) on the harness plane: `POST
    /// /v1/harness/run`, the jobs and `GET /v1/harness/commands`. `door`
    /// outlives the mux. Before the first request.
    void mount_door(CommandDoor& door) noexcept {
        door_ = &door;
    }

    [[nodiscard]] CommandDoor* command_door() const noexcept {
        return door_;
    }

    /// Mounts the capability document (59g) on the harness plane: `GET
    /// /v1/harness/capabilities`. `route` outlives the mux. Before the first
    /// request.
    void mount_capabilities(const CapabilityRoute& route) noexcept {
        capabilities_ = &route;
    }

    [[nodiscard]] const DeviceGate* device_gate() const noexcept {
        return devices_;
    }

    /// Whether a WebSocket upgrade `request` may go on (59b): nullopt for a
    /// paired device's upgrade to `/v1/harness/machine` on a mux with the
    /// machine mounted, else the answer that refuses it -- the request
    /// gate's `403`, the harness gate's `401`, a `404` for any other path or
    /// a plane not mounted -- so the protocol never switches for a caller
    /// the plane would not admit. `serve.cpp` asks it before the upgrade.
    [[nodiscard]] std::optional<HttpResponse> upgrade_refusal(const HttpRequest& request) const;

    /// `--devices-only` (59a): the inference plane admits paired devices
    /// alone, through the same gate. Needs the harness plane mounted.
    void set_devices_only(bool only) noexcept {
        devices_only_ = only;
    }

    /// `serve.openai_door` false (62c): the inference plane's routes are not
    /// mounted and answer `404`, `/health` kept; the admin and harness
    /// planes are untouched. Before the first request.
    void set_openai_door(bool open) noexcept {
        openai_door_ = open;
    }

    [[nodiscard]] bool openai_door() const noexcept {
        return openai_door_;
    }

    /// Whether the gate checks `Host` (57n): a loopback bind without
    /// `--allow-remote` (`host_check_applies`). `run_server` sets it from the
    /// bind before the first request; until then it is true, the stricter
    /// answer.
    void set_host_check(bool check) noexcept {
        host_check_ = check;
    }

    [[nodiscard]] bool host_check() const noexcept {
        return host_check_;
    }

    /// Mounts the activity table (62e): every routed request is an entry of
    /// the caller it resolved to, and its handlers report to it through
    /// `HttpRequest::activity`. `table` outlives the mux. Before the first
    /// request.
    void mount_activity(ActivityTable& table) noexcept {
        activity_ = &table;
    }

private:
    /// What the gates resolved a request to, once (62e): the admin token's
    /// pass, the device or app its Apogee bearer names, and the caller view
    /// the table and the events key it by.
    struct Resolved {
        CallerView caller{};
        bool admin = false;
        std::optional<secrets::DeviceView> device{};
    };

    [[nodiscard]] Resolved resolve(const HttpRequest& request) const;
    /// The request's audit entry (62f), or null with no recorder open.
    [[nodiscard]] std::shared_ptr<RequestAudit> open_audit(const HttpRequest& request,
                                                           const Resolved& resolved,
                                                           bool refused) const;
    /// What the route answered, told to the entry: its status, its error's
    /// type, and a gate's refusal.
    void close_audit(const std::shared_ptr<RequestAudit>& audited, const HttpRequest& request,
                     const HttpResponse& response) const;
    /// The gates past the request gate, then the route.
    [[nodiscard]] HttpResponse route(const HttpRequest& request, const Resolved& resolved) const;

    Handler* handler_;
    AdminHandler* admin_ = nullptr;
    std::string admin_token_;
    const DeviceGate* devices_ = nullptr;
    MachineSessions* machine_ = nullptr;
    CommandDoor* door_ = nullptr;
    const CapabilityRoute* capabilities_ = nullptr;
    bool devices_only_ = false;
    bool openai_door_ = true;
    bool host_check_ = true;
    ActivityTable* activity_ = nullptr;
};

/// Why `request` is refused before any route runs (57n), or empty when it
/// may go on. Two rules, each about a header a browser always sets and a
/// page cannot:
///
/// - **`Host`, when `check_host`** -- a loopback bind without
///   `--allow-remote`: a request must be addressed to the server by a
///   loopback name -- `localhost`, `127.x.x.x` written as four numbers,
///   `[::1]` -- at any port. A rebinding page's requests carry the attacker's
///   own name. Under `--allow-remote`, on any bind, the operator's proxy and
///   access control own the name, which can be any: a reverse proxy on the
///   same host forwards the client's. A request with no `Host` is no
///   browser's and passes.
/// - **`Origin`, on every bind**: a present one passes when its host is a
///   loopback name or the request's own `Host` (ports aside); anything else
///   -- another site, `null` from a sandboxed frame or a file -- is refused.
///   A request with no `Origin` -- curl, the OpenAI SDKs, every non-browser
///   client -- is unaffected. A browser sends `Origin` on every POST, so a
///   cross-site `text/plain` POST is refused whatever its body's type.
///
/// Strictly names, never prefixes: `127.attacker.example` is the attacker's.
/// The message echoes the refused value, which the client set, mended to
/// UTF-8, and no other header.
[[nodiscard]] std::string request_refusal(const HttpRequest& request, bool check_host);

/// Matches `path` against `pattern`. Returns the captured `{id}` segment
/// (empty when the pattern has none), or nullopt when the path does not match.
[[nodiscard]] std::optional<std::string> match_route(std::string_view pattern,
                                                     std::string_view path);

/// The route pattern `method` and `path` match (`/v1/sessions/{id}`), or
/// `(no route)`: what an in-flight entry names, never the raw path (62e).
[[nodiscard]] std::string route_pattern(std::string_view method, std::string_view path);

/// Whether `path` is under the control plane's prefix.
[[nodiscard]] bool is_admin_path(std::string_view path) noexcept;

/// Whether `request` comes from this machine, as the admin plane asks it
/// (62g), before its token is read: the socket's own peer is loopback
/// (`is_loopback_host`), and the request carries no `Forwarded` or
/// `X-Forwarded-For` header -- a same-host proxy's mark. Under
/// `--allow-remote` (`allow_remote`, the Host check off), its `Host` must
/// also be a loopback name, since a proxy on the same Mac brings every remote
/// caller in as a loopback peer. A proxy that rewrites `Host` to `localhost`
/// and strips the forwarding headers defeats this, and the reference says
/// so.
[[nodiscard]] bool admin_peer_is_local(const HttpRequest& request, bool allow_remote);

/// The admin plane's refusal of a peer that is not this machine (62g): `403
/// forbidden`, naming where administering happens. It echoes nothing of the
/// request.
[[nodiscard]] HttpResponse admin_remote_refusal();

}  // namespace apogee::httpserver
