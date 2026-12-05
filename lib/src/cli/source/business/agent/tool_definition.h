#pragma once

#include <nlohmann/json_fwd.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

/// One description of a tool (60a): what it is, what it may do, what the gate
/// does with it, and where it runs -- the one shape the native registry, MCP
/// import and serve, ACP and the machine schema all read.
///
/// **Plain data.** A definition describes a tool and has no field for how to
/// start one: an MCP server's command, arguments and environment, a backend
/// and its key, all stay in the config. Building one reads no network, no
/// pairing and no account, and opens nothing.
namespace apogee::agent {

/// What a tool says of itself, MCP's hints by Apogee's names. Hints, never
/// trusted for safety: the gate reads the permission class.
struct ToolHints {
    /// It changes nothing.
    bool read_only = true;
    /// It may change or delete what is there (meaningful when not read-only).
    bool destructive = false;
    /// It reaches beyond the machine: a website, a service.
    bool open_world = false;
};

/// What the permission gate does with a call.
enum class ToolPermission : std::uint8_t {
    /// Never asks.
    Read,
    /// Edits a file or a note: what accept-edits lets run (39b).
    Edit,
    /// Any other writer -- a command, an imported tool not marked read-only.
    Write,
    /// Sends data off the machine: asked per host.
    Outbound,
    /// A served call (54b): allowed only where the config lists it, never
    /// prompted.
    Listed,
};

/// Where a tool runs: in the harness -- the process whose loop calls it, the
/// CLI itself when it runs alone -- or on a connected device (60b).
enum class ToolRuns : std::uint8_t { Harness, Device };

/// Where a definition came from.
enum class ToolOriginKind : std::uint8_t { Native, Mcp, Served, Symphony, Device };

struct ToolOrigin {
    ToolOriginKind kind = ToolOriginKind::Native;
    /// The MCP server (or device) it came from; empty for any other origin.
    std::string server{};
};

/// One tool, described.
struct ToolDefinition {
    std::string name;
    /// A human title, when one was given (an MCP server's); empty for none.
    std::string title{};
    std::string description{};
    /// JSON Schema for the arguments, verbatim -- `input_schema` in the JSON
    /// form. What a model is shown is this, the name and the description.
    std::string parameters_schema = R"({"type":"object","properties":{}})";
    ToolHints hints{};
    ToolPermission permission = ToolPermission::Read;
    /// ACP's ToolKind word (`tool_kinds()`); empty only on a tool nobody
    /// classified, which `validate` refuses.
    std::string kind{};
    /// The target it names is a path, drawn as the call's location.
    bool target_is_path = false;
    ToolRuns runs = ToolRuns::Harness;
    ToolOrigin origin{};
};

/// ACP's ToolKind words, the set `kind` takes.
[[nodiscard]] std::span<const std::string_view> tool_kinds() noexcept;

/// The words of the JSON form: `read`, `edit`, `write`, `outbound`, `listed`;
/// `harness`, `device`; `native`, `mcp`, `served`, `symphony`, `device`.
[[nodiscard]] std::string_view to_string(ToolPermission permission) noexcept;
[[nodiscard]] std::string_view to_string(ToolRuns runs) noexcept;
[[nodiscard]] std::string_view to_string(ToolOriginKind origin) noexcept;
[[nodiscard]] std::optional<ToolPermission> parse_tool_permission(std::string_view word) noexcept;
[[nodiscard]] std::optional<ToolRuns> parse_tool_runs(std::string_view word) noexcept;
[[nodiscard]] std::optional<ToolOriginKind> parse_tool_origin(std::string_view word) noexcept;

/// The JSON form, snake_case as the machine protocol spells it, declared as
/// `$defs/tool_definition` in `apogee __machine-schema`: `input_schema` the
/// schema as an object (a string when it does not parse), `title` and
/// `origin.server` only when set.
[[nodiscard]] nlohmann::json to_json(const ToolDefinition& definition);

/// A definition read back from its JSON form, or nullopt with `error` saying
/// what was missing or wrong. Fields it does not know are ignored, as a later
/// peer's must be. Text is made valid UTF-8 where it enters.
[[nodiscard]] std::optional<ToolDefinition> from_json(const nlohmann::json& document,
                                                      std::string& error);

/// Why `definition` cannot be offered, or empty: a name that is empty, too
/// long or not `[A-Za-z0-9_-]`, an input schema that is not a JSON object, or
/// a kind outside `tool_kinds()`. What 60b runs on a device's offer.
[[nodiscard]] std::string validate(const ToolDefinition& definition);

}  // namespace apogee::agent
