#pragma once

#include <nlohmann/json_fwd.hpp>

#include <functional>
#include <span>
#include <string_view>
#include <vector>

#include "contracts/assets.h"
#include "contracts/config.h"
#include "harness/roles.h"
#include "secrets/devices.h"
#include "secrets/people.h"

/// The read views the command line and the control plane share (28h): how an
/// agent and an MCP server are serialized, and the list documents built from
/// them -- one definition, so `agents list --output-format json` prints the
/// very body `GET /v1/admin/agents` serves, and `mcp list`'s JSON starts
/// from the very entry `GET /v1/admin/mcp-servers` serves. Here rather than
/// in either surface, so neither includes the other.
///
/// Secrets have no slot: an MCP server's `env` is said as `env_set`, never
/// its values; an agent carries none.
namespace apogee::operations {

/// An agent as both surfaces serialize it: every field of the entry, plus
/// whether it is bundled (no entry) or an entry overriding a bundled one.
[[nodiscard]] nlohmann::json agent_view(const harness::NamedAgent& agent);

/// `{"object": "list", "data": [agent_view...]}` -- every agent, bundled and
/// configured, in `all_agents` order.
[[nodiscard]] nlohmann::json agents_document(const harness::Config& config);

/// An MCP server's entry: name, command, args, enabled, and `env_set` --
/// whether it sets any environment, never what.
[[nodiscard]] nlohmann::json mcp_server_view(std::string_view name,
                                             const harness::McpServerConfig& server);

/// `{"object": "list", "data": [mcp_server_view...]}`.
[[nodiscard]] nlohmann::json mcp_servers_document(const harness::Config& config);

/// The machine word for the rung a role resolved from (65b): `nothing`,
/// `override`, `entry`, `suite`, `role_pointer`, `conversation`, `default` --
/// the words `GET /v1/admin/backends` has served since it was written. Stable:
/// a new rung adds a word, never renames one.
[[nodiscard]] std::string_view resolved_from_word(harness::ResolvedFrom from) noexcept;

/// A resolution as the admin plane serves a role: `{"backend": key, "from":
/// word}`, an unresolved key said as `""`. The one builder both doors read
/// (65b), so the route and `models status` cannot disagree on a rung's word.
[[nodiscard]] nlohmann::json role_view(const harness::Resolution& resolution);

/// `role_view` of what `harness::resolve_backend` answers for `role` alone --
/// no override, entry or conversation: each entry of `GET /v1/admin/backends`'
/// `roles`.
[[nodiscard]] nlohmann::json role_view(const harness::Config& config, harness::ModelRole role);

/// One entry of `models status --output-format json`'s `roles` (65b), built
/// on `role_view` of the very `resolution` the text was written from:
/// `{"role": <suite_role name>, "backend": key or null, "from": word,
/// "configured": the key names a config entry}`, and `"helper": true` on
/// vision, transcription and utility, which run on the chat's own backend
/// when nothing names theirs. No probe: only what the resolver and the config
/// already hold.
[[nodiscard]] nlohmann::json role_entry(const harness::Config& config, harness::ModelRole role,
                                        const harness::Resolution& resolution);

// ---- The paired devices and apps (59a, 59f; 62h) ---------------------------
//
// The documents `devices list|pending` and `apps list` print with
// `--output-format json`, and the very bodies `GET /v1/admin/devices`,
// `/pairings` and `/apps` serve. Views only: `secrets::DeviceView` and
// `secrets::PendingView` have no field for a token, a code, a QR secret or a
// hash, so none of these can carry one.

/// A paired row as both surfaces serialize it (59a): `object: "device"`,
/// name, kind, times; a device's admin mark (62g); an app's device, scope and
/// `requested_scope` (59f).
[[nodiscard]] nlohmann::json device_json(const secrets::DeviceView& device);

/// An app's view (59f): `device_json` with `object: "app"`, and since 62h
/// `requested` (what it asked for at its exchange, or null) and `asks_for`
/// (`scope::asks_for`: the part of `requested` not yet approved).
[[nodiscard]] nlohmann::json app_json(const secrets::DeviceView& app);

/// A pending pairing (62h): `{object: "pairing", id, kind, name|null,
/// on|null, scope|null, created, expires, attempts_left, state,
/// paired_as|null}` -- no code, secret or hash.
[[nodiscard]] nlohmann::json pending_json(const secrets::PendingView& pending);

/// `{object: "list", data: [device_json...], pending: [pending_json...]}`:
/// 59a's list with every pending row kept beside `data`, never mixed into it
/// (62h); `warning` when the registry could not be read. A read: an absent
/// registry is two empty arrays, and no file is made.
///
/// Since 63a every row carries `person` (`{id, name, owner}`), named from
/// `people` when given, and an app of a member's `beyond`: what its stored
/// scope holds that the person's access no longer allows (`scope::beyond`).
[[nodiscard]] nlohmann::json devices_document(const secrets::DeviceRegistry& registry,
                                              const secrets::PeopleRegistry* people = nullptr);

/// `rows` with each row's person's name and `keeps` filled from `people`
/// (63a): the owner's name for a row with none, `(unknown person)` for a row
/// naming one `people` does not hold.
[[nodiscard]] std::vector<secrets::DeviceView> named_people(std::vector<secrets::DeviceView> rows,
                                                            const secrets::PeopleRegistry& people);

/// The marker a listing shows for a row whose person is unknown (63a).
inline constexpr std::string_view kUnknownPerson = "(unknown person)";

/// A member as both surfaces serialize them (63a): `{object: "person", id,
/// name, owner: false, preset, edited, access, keeps, added_at, devices,
/// apps}`, `devices` and `apps` their rows' names -- views, never a token.
/// `preset_now`, when given, is the preset's expansion today: a row not
/// edited since gains `preset_adds`, what that expansion holds beyond it.
[[nodiscard]] nlohmann::json person_json(const secrets::Person& person,
                                         const std::vector<secrets::DeviceView>& rows,
                                         const secrets::AppScope* preset_now = nullptr);

/// `{object: "list", data: [owner, person_json...]}`: the owner first
/// (`owner: true`, id `owner`, their devices and apps -- the rows naming no
/// person), then each member; `warning` when the registry could not be read.
/// `expand` gives a preset's expansion today, for `preset_adds`.
[[nodiscard]] nlohmann::json people_document(
    const secrets::PeopleRegistry& people, const secrets::DeviceRegistry& registry,
    const std::function<secrets::AppScope(std::string_view preset)>& expand = {});

/// The apps' list (59f): `data` the apps' `app_json`, `pending` the app-kind
/// pending rows (62h).
[[nodiscard]] nlohmann::json apps_document(const secrets::DeviceRegistry& registry,
                                           const secrets::PeopleRegistry* people = nullptr);

/// `{object: "list", data: [pending_json...]}`: every pending row kept, of
/// both kinds (62h) -- `devices pending` and `GET /v1/admin/pairings`.
[[nodiscard]] nlohmann::json pairings_document(const secrets::DeviceRegistry& registry);

// ---- The policy reads (62h) -------------------------------------------------

/// `{object: "list", data: [{tool, level}...], drift}`: every tool of
/// `destructive` (the tool registry's own list, `tools::destructive_tool_names`)
/// at its effective level first, in that order, then every other key the
/// file lists -- the body `GET /v1/admin/permissions` serves and `config get
/// permissions --output-format json` prints. `drift` is the running server's
/// served-against-file entries (62b); the CLI reads the file and has none.
[[nodiscard]] nlohmann::json permissions_document(const harness::Config& config,
                                                  std::span<const std::string_view> destructive,
                                                  const nlohmann::json& drift);

/// `{object: "list", data: [{host, valid}...], drift}`: `tools.allowed_hosts`
/// as written, each marked whether it parses as a host -- `GET
/// /v1/admin/allowed-hosts` and `config get tools.allowed_hosts
/// --output-format json`.
[[nodiscard]] nlohmann::json allowed_hosts_document(const harness::Config& config,
                                                    const nlohmann::json& drift);

}  // namespace apogee::operations
