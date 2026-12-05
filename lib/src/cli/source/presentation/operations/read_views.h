#pragma once

#include <nlohmann/json_fwd.hpp>

#include <string_view>

#include "contracts/assets.h"
#include "contracts/config.h"
#include "harness/roles.h"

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

}  // namespace apogee::operations
