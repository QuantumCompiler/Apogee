#pragma once

#include <nlohmann/json.hpp>

#include <string>
#include <vector>

#include "contracts/config.h"

/// What differs between two configs, field by field (62b): the config a
/// running server was built from against the file as it is now.
///
/// Pure -- two `Config`s in, a list out -- so the admin plane, `serve
/// reload`, `serve status` and the runtime record all name a change the same
/// way. The fields are dotted paths: `backends.mock2` (an entry added or
/// removed), `backends.mock.model` (one field of an entry both hold),
/// `models.default`, `suites.<name>`, `permissions.<tool>`,
/// `tools.allowed_hosts`, `tools.fs_root`, `tools.disabled`, `tools.search`,
/// `mcp_servers.<name>`, `auto_rag`, and every `serve.*` key (62c: `serve.bind`
/// through `serve.session_ttl`, an unset key read as its default).
///
/// It covers what a server is built from. The sections a run reads afresh
/// each time it needs them -- agents, symphonies, collections, graphs,
/// training, review -- are not compared: a reload carries them in with the
/// rest, and nothing about them waits on a restart.
///
/// **No secret has a value here** (CLAUDE.md -> Secrets are unleakable by
/// construction): a backend's `api_key` and an MCP server's `env` are
/// compared and, when they differ, named with `from` and `to` null and
/// `redacted` set. Nothing in a `FieldChange` can carry one.
namespace apogee::harness {

struct FieldChange {
    /// The dotted path.
    std::string field{};
    /// What the served config held, and what the file holds; null where
    /// absent -- or where the value is a secret.
    nlohmann::json from{};
    nlohmann::json to{};
    /// The value holds a secret and is not said.
    bool redacted = false;
};

/// The fields `file` changes from `served`, in a fixed order: backends,
/// models, suites, permissions, tools, MCP servers, `auto_rag`, `serve`.
/// Empty when they agree on every field compared.
[[nodiscard]] std::vector<FieldChange> diff_configs(const Config& served, const Config& file);

/// Whether two backend entries are equal in every field a provider is built
/// from, the key included -- the carry-over test: an entry equal here keeps
/// its provider across a reload. The bookkeeping of how the file spelled it
/// (`unknown_keys`, `written_keys`) is not compared.
[[nodiscard]] bool same_backend(const BackendConfig& lhs, const BackendConfig& rhs);

/// Whether two MCP server entries are equal in every field -- the carry-over
/// test for a connection.
[[nodiscard]] bool same_mcp_server(const McpServerConfig& lhs, const McpServerConfig& rhs);

/// A change as JSON: `{field, from, to}`, plus `redacted: true` where set.
[[nodiscard]] nlohmann::json to_json(const FieldChange& change);

}  // namespace apogee::harness
