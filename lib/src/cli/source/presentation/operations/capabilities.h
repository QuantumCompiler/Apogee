#pragma once

#include <nlohmann/json.hpp>

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "contracts/config.h"
#include "harness/harness.h"
#include "secrets/app_scope.h"

/// The capability document (59g): what a caller may use -- the backends and
/// what each can do, the collections, graphs, tools, task recipes, agents and
/// command families -- built by one core for both doors, so `apogee
/// __capabilities` and `GET /v1/harness/capabilities` cannot drift.
///
/// **Filtered, never redacted.** With a scope (59f's `AppScope`), the config
/// is narrowed by the one narrowing (`scope::narrow_config`) and every list
/// filtered before any entry is built: what the scope does not name is
/// absent, never listed as denied, so one app never learns the names of
/// another's collections.
///
/// **Names, kinds, counts and booleans.** No entry has a slot for a key, a
/// model or projector path, a system prompt, an MCP server's command or
/// environment, a collection's database path or source files, a recipe's
/// path, or an agent's prompts and save folder; a problem names its entry
/// and never says the reason, which may carry a path.
///
/// Building it loads no weights, starts no child and calls no vendor: the
/// capabilities come from the Harness's own probes (`can_embed`,
/// `accepts_images`), a model's role from the entry's kind as the role doors
/// read it (`role_refusal`).
namespace apogee::operations {

/// A tool Apogee runs, as the document lists it: handed in as a value, so
/// this layer needs no tool registry.
struct CapabilityTool {
    std::string name{};
    std::string description{};
    /// The arguments' JSON Schema.
    nlohmann::json input_schema = nlohmann::json::object();
    /// Neither writes nor reaches a website: no gate is asked.
    bool read_only = true;
};

/// Who asks: `local` (the stdio verb, no name), `device` or `app`.
struct CapabilityCaller {
    std::string kind = "local";
    std::string name{};
};

struct CapabilityInputs {
    /// The config the document describes. Required.
    const harness::Config* config = nullptr;
    /// The Harness whose providers were built from it, probed for each
    /// backend. Null lists no backend.
    const harness::Harness* harness = nullptr;
    /// The backends the OpenAI door serves (`openai: true`); empty on the
    /// stdio form, where no door is serving.
    std::vector<std::string> served{};
    /// Where a request naming no backend lands on that door; empty means the
    /// config's `models.default`.
    std::string default_backend{};
    /// The tools on offer, already narrowed to the caller.
    std::vector<CapabilityTool> tools{};
    /// The command leaves the caller may run (`models list`), already
    /// classified for it; grouped by family here.
    std::vector<std::string> commands{};
    /// The caller's scope; none means unscoped (a local caller, a device).
    std::optional<secrets::AppScope> scope{};
    CapabilityCaller caller{};
    /// This binary's version.
    std::string version{};
    /// Where the recipes live; empty means the data directory's `recipes/`.
    std::filesystem::path recipes_dir{};
};

/// The document: `{"object": "capabilities", "protocol_version", "schema",
/// "version", "caller", "backends", "collections", "graphs", "tools",
/// "mcp_servers", "recipes", "agents", "commands", "problems"}`, every list
/// present (`[]` when empty). Held to `$defs/capability_document`.
[[nodiscard]] nlohmann::json capability_document(const CapabilityInputs& inputs);

}  // namespace apogee::operations
