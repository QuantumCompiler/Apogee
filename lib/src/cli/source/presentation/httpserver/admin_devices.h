#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "httpserver/http_types.h"
#include "scope/scope.h"
#include "secrets/devices.h"

/// The device slice of the control plane (59a): the `devices list` and
/// `devices revoke` twins, behind the admin bearer like every `/v1/admin/`
/// route.
///
/// Views only: a listing carries each device's name, kind and times, and no
/// token or hash -- `secrets::DeviceView` has no field for either. A name
/// travels in the body, never the path, so no request log line carries one.
/// A pairing code is never minted over HTTP: it appears only on the server's
/// own terminal (`apogee devices pair`).
namespace apogee::httpserver {

/// `GET /v1/admin/devices`.
[[nodiscard]] HttpResponse admin_list_devices(const secrets::DeviceRegistry& registry);

/// `POST /v1/admin/devices/revoke`. Body: `{"name": "…"}` (case ignored).
/// `404` for a name no device has. A device's revoke takes the apps
/// recorded on it, named in `apps` (59f).
[[nodiscard]] HttpResponse admin_revoke_device(secrets::DeviceRegistry& registry,
                                               const HttpRequest& request);

/// The app slice (59f), shaped as the device routes: views only, a name in
/// the body, never the path.
///
/// `GET /v1/admin/apps`: the paired apps' views.
[[nodiscard]] HttpResponse admin_list_apps(const secrets::DeviceRegistry& registry);

/// One change to an app's scope, as `apps scope` and its admin twin take
/// it: `--allow` and `--deny` items, and whether to grant what it asked for.
struct ScopeChange {
    std::vector<std::string> allow{};
    std::vector<std::string> deny{};
    bool grant_requested = false;
};

/// What a scope change came to: the app as stored, or the status and the
/// reason it was refused (`404` no such app, `400` an item that is
/// malformed or reaches past the config).
struct ScopeChangeResult {
    int status = 200;
    std::string error{};
    secrets::DeviceView app{};
};

/// The one scope edit: the app's scope, the asked-for scope when
/// `grant_requested`, then the allows and the denies, approved against the
/// config by `scope::scope_refusal_on_approve`, written whole.
[[nodiscard]] ScopeChangeResult change_app_scope(secrets::DeviceRegistry& registry,
                                                 std::string_view name, const ScopeChange& change,
                                                 const scope::ApproveContext& approve);

/// `POST /v1/admin/apps/scope`. Body: `{"name": "…", "allow": [...],
/// "deny": [...], "grant_requested": false}`.
[[nodiscard]] HttpResponse admin_scope_app(secrets::DeviceRegistry& registry,
                                           const scope::ApproveContext& approve,
                                           const HttpRequest& request);

/// `POST /v1/admin/apps/revoke`. Body: `{"name": "…"}`; `404` for a name no
/// app has.
[[nodiscard]] HttpResponse admin_revoke_app(secrets::DeviceRegistry& registry,
                                            const HttpRequest& request);

/// The paired app named `name` (case ignored), or nullopt.
[[nodiscard]] std::optional<secrets::DeviceView> find_app(const secrets::DeviceRegistry& registry,
                                                          std::string_view name);

}  // namespace apogee::httpserver
