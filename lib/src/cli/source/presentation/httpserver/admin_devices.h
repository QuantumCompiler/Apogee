#pragma once

#include <nlohmann/json.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "httpserver/http_types.h"
#include "scope/scope.h"
#include "secrets/devices.h"
#include "secrets/people.h"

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
[[nodiscard]] HttpResponse admin_list_devices(const secrets::DeviceRegistry& registry,
                                              const secrets::PeopleRegistry* people = nullptr);

/// `POST /v1/admin/devices/revoke`. Body: `{"name": "…"}` (case ignored).
/// `404` for a name no device has. A device's revoke takes the apps
/// recorded on it, named in `apps` (59f).
[[nodiscard]] HttpResponse admin_revoke_device(secrets::DeviceRegistry& registry,
                                               const HttpRequest& request);

/// The app slice (59f), shaped as the device routes: views only, a name in
/// the body, never the path.
///
/// `GET /v1/admin/apps`: the paired apps' views.
[[nodiscard]] HttpResponse admin_list_apps(const secrets::DeviceRegistry& registry,
                                           const secrets::PeopleRegistry* people = nullptr);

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
/// config by `scope::scope_refusal_on_approve`, written whole. A member's app
/// (63a) is held to its person's access (read from `people`) for what the
/// change adds -- what it already held and the person lost stays shown as
/// beyond, never refused here; an app bound to an unknown person is refused.
[[nodiscard]] ScopeChangeResult change_app_scope(secrets::DeviceRegistry& registry,
                                                 std::string_view name, const ScopeChange& change,
                                                 const scope::ApproveContext& approve,
                                                 const secrets::PeopleRegistry* people = nullptr);

/// `POST /v1/admin/apps/scope`. Body: `{"name": "…", "allow": [...],
/// "deny": [...], "grant_requested": false}`.
[[nodiscard]] HttpResponse admin_scope_app(secrets::DeviceRegistry& registry,
                                           const scope::ApproveContext& approve,
                                           const HttpRequest& request,
                                           const secrets::PeopleRegistry* people = nullptr);

/// `POST /v1/admin/apps/revoke`. Body: `{"name": "…"}`; `404` for a name no
/// app has.
[[nodiscard]] HttpResponse admin_revoke_app(secrets::DeviceRegistry& registry,
                                            const HttpRequest& request);

// ---- What a local admin screen reads (62h) ----------------------------------
//
// The pairings collection and the renames, each the twin of a CLI verb that
// prints the very same body with `--output-format json`. No route mints a
// code: a pairing is begun only on the server's own terminal.

/// What an act on the registry came to, as both doors say it: the status,
/// the body on success, and the error's message and type on a refusal.
struct RegistryAct {
    int status = 200;
    nlohmann::json body{};
    std::string error{};
    std::string type{};
};

/// `devices pending cancel ID`: the row's view, `cancelled`; `404` for no
/// such id; `409` for a row that has ended, a redeemed one naming the revoke
/// that undoes what it paired.
[[nodiscard]] RegistryAct cancel_pairing(secrets::DeviceRegistry& registry, std::string_view id);

/// `devices pending cancel --all`: `{object: "list", data: [rows cancelled]}`.
[[nodiscard]] RegistryAct cancel_pairings(secrets::DeviceRegistry& registry);

/// `devices rename` (kind `device`) and `apps rename` (kind `app`): the row's
/// view with `renamed_from` and `changed`, a device's with the `apps` that
/// now name it; `404` no row so named, `400` a row of the other kind or a
/// name that cannot be one, `409` a name another row holds or held, naming
/// it.
[[nodiscard]] RegistryAct rename_row(secrets::DeviceRegistry& registry, std::string_view from,
                                     std::string_view to, std::string_view kind);

/// `GET /v1/admin/pairings`: `operations::pairings_document`.
[[nodiscard]] HttpResponse admin_list_pairings(const secrets::DeviceRegistry& registry);

/// `DELETE /v1/admin/pairings/{id}`: `cancel_pairing`. The id is not a
/// secret and not a name, so it may travel in the path.
[[nodiscard]] HttpResponse admin_cancel_pairing(secrets::DeviceRegistry& registry,
                                                std::string_view id);

/// `DELETE /v1/admin/pairings`: `cancel_pairings`.
[[nodiscard]] HttpResponse admin_cancel_pairings(secrets::DeviceRegistry& registry);

/// `POST /v1/admin/devices/rename` and `/v1/admin/apps/rename`. Body:
/// `{"name": "…", "new_name": "…"}` -- both names in the body, never the
/// path, as every name on these slices travels (59a).
[[nodiscard]] HttpResponse admin_rename_device(secrets::DeviceRegistry& registry,
                                               const HttpRequest& request);
[[nodiscard]] HttpResponse admin_rename_app(secrets::DeviceRegistry& registry,
                                            const HttpRequest& request);

/// The paired app named `name` (case ignored), or nullopt.
[[nodiscard]] std::optional<secrets::DeviceView> find_app(const secrets::DeviceRegistry& registry,
                                                          std::string_view name);

}  // namespace apogee::httpserver
