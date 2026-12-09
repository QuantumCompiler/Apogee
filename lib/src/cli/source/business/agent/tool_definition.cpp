#include "agent/tool_definition.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>

#include "contracts/utf8.h"

namespace apogee::agent {
namespace {

constexpr std::array<std::string_view, 10> kKinds{"read",        "edit",    "delete", "move",
                                                  "search",      "execute", "think",  "fetch",
                                                  "switch_mode", "other"};

/// The longest name every provider takes (OpenAI's function names: 64).
constexpr std::size_t kMaxNameBytes = 64;

[[nodiscard]] bool name_char(char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
           c == '-';
}

/// A string field, or nullopt -- absent and wrong-typed alike.
[[nodiscard]] std::optional<std::string> text_of(const nlohmann::json& object,
                                                 std::string_view key) {
    const auto found = object.find(std::string{key});
    if (found == object.end() || !found->is_string()) {
        return std::nullopt;
    }
    return harness::valid_utf8(found->get<std::string>());
}

[[nodiscard]] std::optional<bool> flag_of(const nlohmann::json& object, std::string_view key) {
    const auto found = object.find(std::string{key});
    if (found == object.end() || !found->is_boolean()) {
        return std::nullopt;
    }
    return found->get<bool>();
}

}  // namespace

std::span<const std::string_view> tool_kinds() noexcept {
    return kKinds;
}

std::string_view to_string(ToolPermission permission) noexcept {
    switch (permission) {
        case ToolPermission::Edit:
            return "edit";
        case ToolPermission::Write:
            return "write";
        case ToolPermission::Outbound:
            return "outbound";
        case ToolPermission::Listed:
            return "listed";
        case ToolPermission::Client:
            return "client";
        case ToolPermission::Read:
            break;
    }
    return "read";
}

std::string_view to_string(ToolRuns runs) noexcept {
    switch (runs) {
        case ToolRuns::Device:
            return "device";
        case ToolRuns::Client:
            return "client";
        case ToolRuns::Harness:
            break;
    }
    return "harness";
}

std::string_view to_string(ToolOriginKind origin) noexcept {
    switch (origin) {
        case ToolOriginKind::Mcp:
            return "mcp";
        case ToolOriginKind::Served:
            return "served";
        case ToolOriginKind::Symphony:
            return "symphony";
        case ToolOriginKind::Device:
            return "device";
        case ToolOriginKind::Client:
            return "client";
        case ToolOriginKind::Native:
            break;
    }
    return "native";
}

std::optional<ToolPermission> parse_tool_permission(std::string_view word) noexcept {
    for (const ToolPermission permission :
         {ToolPermission::Read, ToolPermission::Edit, ToolPermission::Write,
          ToolPermission::Outbound, ToolPermission::Listed, ToolPermission::Client}) {
        if (to_string(permission) == word) {
            return permission;
        }
    }
    return std::nullopt;
}

std::optional<ToolRuns> parse_tool_runs(std::string_view word) noexcept {
    for (const ToolRuns runs : {ToolRuns::Harness, ToolRuns::Device, ToolRuns::Client}) {
        if (to_string(runs) == word) {
            return runs;
        }
    }
    return std::nullopt;
}

std::optional<ToolOriginKind> parse_tool_origin(std::string_view word) noexcept {
    for (const ToolOriginKind origin :
         {ToolOriginKind::Native, ToolOriginKind::Mcp, ToolOriginKind::Served,
          ToolOriginKind::Symphony, ToolOriginKind::Device, ToolOriginKind::Client}) {
        if (to_string(origin) == word) {
            return origin;
        }
    }
    return std::nullopt;
}

nlohmann::json to_json(const ToolDefinition& definition) {
    nlohmann::json out = nlohmann::json::object();
    out["name"] = harness::valid_utf8(definition.name);
    if (!definition.title.empty()) {
        out["title"] = harness::valid_utf8(definition.title);
    }
    out["description"] = harness::valid_utf8(definition.description);
    const nlohmann::json schema =
        nlohmann::json::parse(definition.parameters_schema, nullptr, false);
    // A schema that does not parse is kept as the text it is, so `validate`
    // on the far side says why rather than this side guessing one.
    out["input_schema"] = schema.is_discarded()
                              ? nlohmann::json(harness::valid_utf8(definition.parameters_schema))
                              : schema;
    out["hints"] = {{"read_only", definition.hints.read_only},
                    {"destructive", definition.hints.destructive},
                    {"open_world", definition.hints.open_world}};
    out["permission"] = std::string{to_string(definition.permission)};
    out["kind"] = definition.kind;
    out["target_is_path"] = definition.target_is_path;
    out["runs"] = std::string{to_string(definition.runs)};
    nlohmann::json origin{{"kind", std::string{to_string(definition.origin.kind)}}};
    if (!definition.origin.server.empty()) {
        origin["server"] = harness::valid_utf8(definition.origin.server);
    }
    out["origin"] = std::move(origin);
    return out;
}

std::optional<ToolDefinition> from_json(const nlohmann::json& document, std::string& error) {
    if (!document.is_object()) {
        error = "a tool definition is a JSON object";
        return std::nullopt;
    }
    ToolDefinition out;
    const std::optional<std::string> name = text_of(document, "name");
    if (!name.has_value()) {
        error = "a tool definition needs a string name";
        return std::nullopt;
    }
    out.name = *name;
    out.title = text_of(document, "title").value_or(std::string{});
    out.description = text_of(document, "description").value_or(std::string{});
    if (const auto schema = document.find("input_schema"); schema != document.end()) {
        out.parameters_schema =
            schema->is_string()
                ? harness::valid_utf8(schema->get<std::string>())
                : schema->dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
    } else {
        error = "tool '" + out.name + "' has no input_schema";
        return std::nullopt;
    }
    if (const auto hints = document.find("hints"); hints != document.end() && hints->is_object()) {
        out.hints.read_only = flag_of(*hints, "read_only").value_or(out.hints.read_only);
        out.hints.destructive = flag_of(*hints, "destructive").value_or(out.hints.destructive);
        out.hints.open_world = flag_of(*hints, "open_world").value_or(out.hints.open_world);
    }
    const std::string permission =
        text_of(document, "permission").value_or(std::string{to_string(out.permission)});
    const std::optional<ToolPermission> parsed_permission = parse_tool_permission(permission);
    if (!parsed_permission.has_value()) {
        error = "tool '" + out.name + "' has an unknown permission '" + permission + "'";
        return std::nullopt;
    }
    out.permission = *parsed_permission;
    out.kind = text_of(document, "kind").value_or(std::string{});
    out.target_is_path = flag_of(document, "target_is_path").value_or(false);
    const std::string runs = text_of(document, "runs").value_or(std::string{to_string(out.runs)});
    const std::optional<ToolRuns> parsed_runs = parse_tool_runs(runs);
    if (!parsed_runs.has_value()) {
        error = "tool '" + out.name + "' runs somewhere unknown: '" + runs + "'";
        return std::nullopt;
    }
    out.runs = *parsed_runs;
    if (const auto origin = document.find("origin");
        origin != document.end() && origin->is_object()) {
        const std::string kind = text_of(*origin, "kind").value_or(std::string{"native"});
        const std::optional<ToolOriginKind> parsed_origin = parse_tool_origin(kind);
        if (!parsed_origin.has_value()) {
            error = "tool '" + out.name + "' has an unknown origin '" + kind + "'";
            return std::nullopt;
        }
        out.origin.kind = *parsed_origin;
        out.origin.server = text_of(*origin, "server").value_or(std::string{});
    }
    return out;
}

std::string validate(const ToolDefinition& definition) {
    if (definition.name.empty()) {
        return "a tool needs a name";
    }
    if (definition.name.size() > kMaxNameBytes) {
        return "tool name '" + definition.name + "' is longer than " +
               std::to_string(kMaxNameBytes) + " characters";
    }
    if (!std::ranges::all_of(definition.name, name_char)) {
        return "tool name '" + harness::valid_utf8(definition.name) +
               "' may hold only letters, digits, '_' and '-'";
    }
    const nlohmann::json schema =
        nlohmann::json::parse(definition.parameters_schema, nullptr, false);
    if (schema.is_discarded() || !schema.is_object()) {
        return "tool '" + definition.name + "' has an input schema that is not a JSON object";
    }
    if (definition.runs == ToolRuns::Client) {
        if (std::string refused = client_name_refusal(definition.name); !refused.empty()) {
            return refused;
        }
    }
    if (std::ranges::find(kKinds, std::string_view{definition.kind}) == kKinds.end()) {
        return definition.kind.empty()
                   ? "tool '" + definition.name + "' has no ACP kind"
                   : "tool '" + definition.name + "' has an unknown ACP kind '" +
                         harness::valid_utf8(definition.kind) + "'";
    }
    return {};
}

std::string client_name_refusal(std::string_view name) {
    for (const std::string_view reserved :
         {std::string_view{"ask_user"}, std::string_view{"find_tools"}}) {
        if (name == reserved) {
            return "tool name '" + std::string{name} + "' is reserved: the loop answers it itself";
        }
    }
    for (const std::string_view prefix :
         {std::string_view{"mcp__"}, std::string_view{"device__"}, std::string_view{"app__"}}) {
        if (name.starts_with(prefix)) {
            return "tool name '" + harness::valid_utf8(name) + "' starts with the reserved '" +
                   std::string{prefix} + "', which names another origin's tools";
        }
    }
    return {};
}

}  // namespace apogee::agent
