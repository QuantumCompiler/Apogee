#pragma once

#include <nlohmann/json_fwd.hpp>

#include <filesystem>
#include <initializer_list>
#include <string_view>

#include "contracts/config.h"
#include "httpserver/http_types.h"
#include "operations/suites.h"

/// The config-editing slice of the control plane: backends and the three role
/// pointers, each the twin of an `apogee config` subcommand.
///
/// **Every write is the CLI's transform.** `append_backend`, `delete_backend`
/// and `set_models_role` from `harness/config_edit.h`, under `edit_config_file`
/// -- the handler formats no YAML of its own, so an HTTP edit is byte-identical
/// to the CLI's on the same starting file, comments and key order intact. The
/// byte-identity test is the proof, and the reason these are free functions
/// over a config path rather than methods: the test calls exactly what the
/// route calls.
///
/// **The config is read from disk on every request.** The server's own
/// providers were built from the file at startup; the plane reports the file
/// as it is now, and says when the two have drifted apart.
///
/// **No `api_key` ever leaves.** The view type these routes serialize carries
/// `api_key_set` and nothing else about the key -- the secrets rule made
/// structural, the same way the credential store's metadata will be.
namespace apogee::httpserver {

class SnapshotHolder;

struct AdminConfigContext {
    std::filesystem::path config_path;
    /// The config this server started from, for `restart_required` where no
    /// holder is given (a plane made without one never reloads).
    const harness::Config* startup = nullptr;
    /// The running server's set (62b): a write reloads it in-process before
    /// it answers, and `restart_required` and each read's `drift` are
    /// measured against what it serves. Null: no reload, and the startup
    /// config is the measure.
    SnapshotHolder* served = nullptr;
    /// Asks a backend's provider whether it bills per call, for a suite's
    /// consultable members (27f) -- the CLI's own probe, handed down by the
    /// composition root, which can build providers. Null tells nothing, and
    /// unknown is metered.
    commands::MeteredProbe metered{};
};

/// A backend entry as the plane serializes it: every field but the key.
[[nodiscard]] nlohmann::json backend_view(std::string_view name,
                                          const harness::BackendConfig& backend);

/// Whether the file now differs from what a server that never reloads
/// started with, in what it serves: backend membership, the role pointers,
/// or the suites and the default suite (27d) -- `restart_required` for a
/// plane made without a holder. A server's plane has one (62b), and there
/// `restart_owed` asks the per-field diff instead.
[[nodiscard]] bool config_drifted(const harness::Config& startup, const harness::Config& now);

/// `restart_required` (62b): with a holder, whether the file differs from
/// what is served in something only a restart applies; without one, the
/// startup comparison above.
[[nodiscard]] bool restart_owed(const AdminConfigContext& context, const harness::Config& now);

/// A write has landed (62b): with a holder that reloads, the server reloads
/// its own set in-process, and `out` gains `applied` (each field the reload
/// applied, `{field, from, to}`), `refused` (`{why}`, when the file would not
/// start the server) and `restart_required` as `restart_owed` says it after
/// the reload. Without one, `out.restart_required` is `legacy`. Returns
/// `out`.
[[nodiscard]] nlohmann::json settle_write(const AdminConfigContext& context, nlohmann::json out,
                                          bool legacy);

/// The read's own `drift` (62b): each field whose dotted path starts with
/// one of `prefixes` that the file holds and the server does not serve, as
/// `GET /v1/admin/served` says it. Empty without a holder or a startup
/// config.
[[nodiscard]] nlohmann::json drift_for(const AdminConfigContext& context,
                                       const harness::Config& now,
                                       std::initializer_list<std::string_view> prefixes);

/// Whether `api_key` is a literal secret rather than a `${ENV}` reference.
[[nodiscard]] bool is_literal_api_key(std::string_view api_key) noexcept;

/// `GET /v1/admin/backends`.
[[nodiscard]] HttpResponse admin_list_backends(const AdminConfigContext& context);

/// `GET /v1/admin/mcp-servers`: every entry as a view -- `command`, `args`,
/// `enabled`, and whether `env` is set, never its values.
[[nodiscard]] HttpResponse admin_list_mcp_servers(const AdminConfigContext& context);

/// `POST /v1/admin/mcp-servers` -- the `mcp create` twin: `{name, command?,
/// args?, force?}`; without `command` a Python server is scaffolded under the
/// data directory, exactly as the CLI would.
[[nodiscard]] HttpResponse admin_create_mcp_server(const AdminConfigContext& context,
                                                   const HttpRequest& request);

[[nodiscard]] HttpResponse admin_get_mcp_server(const AdminConfigContext& context,
                                                std::string_view name);

/// `DELETE /v1/admin/mcp-servers/{id}` -- the `config delete-mcp-server` twin.
[[nodiscard]] HttpResponse admin_delete_mcp_server(const AdminConfigContext& context,
                                                   std::string_view name);

/// `PUT /v1/admin/mcp-servers/{id}` -- the `mcp enable`/`disable` twin:
/// `{"enabled": true|false}`.
[[nodiscard]] HttpResponse admin_set_mcp_server_enabled(const AdminConfigContext& context,
                                                        std::string_view name,
                                                        const HttpRequest& request);

/// `GET /v1/admin/permissions`: every destructive tool with its effective
/// level, plus any other key the config carries.
[[nodiscard]] HttpResponse admin_list_permissions(const AdminConfigContext& context);

/// `PUT /v1/admin/config/{id}` -- the `config set` twin (52e): `{id}` a key
/// from `harness::settable_scalars()`, the body `{"value": …}` -- a string,
/// or a boolean or a whole number written as one -- through the same
/// `set_scalar` the CLI runs, so the two edits are byte-identical. A key
/// outside the table, or a value it does not take, is a 400 naming why.
[[nodiscard]] HttpResponse admin_put_config_value(const AdminConfigContext& context,
                                                  std::string_view key, const HttpRequest& request);

/// `PUT /v1/admin/permissions/{id}` -- the `config set-permission` twin.
/// Body: `{"level": "ask" | "allow" | "deny"}`.
[[nodiscard]] HttpResponse admin_put_permission(const AdminConfigContext& context,
                                                std::string_view tool, const HttpRequest& request);

/// `GET /v1/admin/allowed-hosts`: `tools.allowed_hosts` as written, each
/// with whether it is a host at all (`valid`) -- the websites `fetch_url`
/// reaches without asking.
[[nodiscard]] HttpResponse admin_list_allowed_hosts(const AdminConfigContext& context);

/// `PUT /v1/admin/allowed-hosts/{id}` -- the `config add-allowed-host` twin,
/// and the edit the prompt's `[a]lways` makes: the same transform, so the
/// same bytes. Idempotent; no body.
[[nodiscard]] HttpResponse admin_put_allowed_host(const AdminConfigContext& context,
                                                  std::string_view host);

/// `DELETE /v1/admin/allowed-hosts/{id}` -- the `config delete-allowed-host`
/// twin: the same transform, so the same bytes. `{id}` names an entry as
/// written, or every spelling of a host (`allowed_host_matches`, CLI-M40);
/// `404` when no entry answers to it, `400` for the editor's other refusals.
[[nodiscard]] HttpResponse admin_delete_allowed_host(const AdminConfigContext& context,
                                                     std::string_view host);

/// `POST /v1/admin/backends` -- the `config add-backend` twin. `force` in the
/// body is `--force`. A literal `api_key` is accepted from a loopback peer
/// only (`403` otherwise): the `${ENV}` reference the CLI recommends is not a
/// secret and passes from anywhere.
[[nodiscard]] HttpResponse admin_create_backend(const AdminConfigContext& context,
                                                const HttpRequest& request);

/// `GET /v1/admin/backends/{name}`.
[[nodiscard]] HttpResponse admin_get_backend(const AdminConfigContext& context,
                                             std::string_view name);

/// `DELETE /v1/admin/backends/{name}` -- the `config delete-backend` twin.
[[nodiscard]] HttpResponse admin_delete_backend(const AdminConfigContext& context,
                                                std::string_view name);

/// `POST /v1/admin/backends/{name}/rename` -- the `config rename-backend`
/// twin (46a): `{"name": "<new>"}`, through the one core -- the key and every
/// reference in one edit, the saved chats swept, the store moved where the
/// coupling holds -- byte-identical to the CLI's. What it did, a line each.
[[nodiscard]] HttpResponse admin_rename_backend(const AdminConfigContext& context,
                                                std::string_view name, const HttpRequest& request);

/// `PATCH /v1/admin/backends/{name}` -- the `config set-backend` twin (46b):
/// a JSON object of fields to their values, a string or a number, `""`
/// clearing one -- through the one core, byte-identical to the CLI's. Never
/// `api_key`: a key is stored through the credential routes alone.
[[nodiscard]] HttpResponse admin_set_backend_fields(const AdminConfigContext& context,
                                                    std::string_view name,
                                                    const HttpRequest& request);

/// `POST /v1/admin/config/format` -- the `config format` twin: whitespace
/// tidied, content untouched.
[[nodiscard]] HttpResponse admin_format_config(const AdminConfigContext& context);

/// `POST /v1/admin/backends/{default|default-embedding|default-extraction}` --
/// the `config set-default*` twins. `field` is the `models:` key.
[[nodiscard]] HttpResponse admin_set_role(const AdminConfigContext& context, std::string_view field,
                                          const HttpRequest& request);

}  // namespace apogee::httpserver
